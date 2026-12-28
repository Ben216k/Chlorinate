#include "crash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// These are Chlorine's.
#include "game.h"
#include "plugins.h"
#include "record.h"

#define SAVED PLUGIN "/saved.bin"
#define TEMPORARY CHLORINE "/chlorinate.tmp"
// Crashes are remembered by the first 16 bytes of their ID. Without a journal, only the file's name gives the ID, and
// it doesn't have the last 4 bytes.
#define KEY_SIZE 16
#define MAX_SAVED 4096

static uint8_t g_saved[MAX_SAVED][KEY_SIZE];
static size_t g_saved_count;

void crashAttachment(Crash *c, const uint8_t *id, const char *name) {
    // Chlorine used the second name before 1.1.1. The third is kaiHEN's.
    static const char *const records[] = {"chlorine-creport.txt", "lastlight-creport.txt", "crash-report.txt"};
    for (size_t i = 0; i < sizeof records / sizeof *records; i++) {
        if (strncmp(name, records[i], 0x20)) continue;
        memcpy(c->record.id, id, sizeof c->record.id);
        c->has_record = true;
    }
    if (strncmp(name, "screenshot", 0x20)) return;
    memcpy(c->screenshot.id, id, sizeof c->screenshot.id);
    c->has_screenshot = true;
}

void crashLoadSaved(void) {
    g_saved_count = 0;
    FILE *f = fopen(SAVED, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    const long count = ftell(f) / KEY_SIZE;
    // The newest half is enough, and leaves room for new ones.
    fseek(f, count > MAX_SAVED / 2 ? (count - MAX_SAVED / 2) * KEY_SIZE : 0, SEEK_SET);
    g_saved_count = fread(g_saved, KEY_SIZE, MAX_SAVED / 2, f);
    fclose(f);
}

bool crashIsSaved(const Crash *c) {
    for (size_t i = 0; i < g_saved_count; i++)
        if (!memcmp(g_saved[i], c->record.id, KEY_SIZE)) return true;
    return false;
}

static void noteSaved(const Crash *c) {
    if (g_saved_count == MAX_SAVED) {
        g_saved_count /= 2;
        memmove(g_saved, g_saved + g_saved_count, g_saved_count * KEY_SIZE);
    }
    memcpy(g_saved[g_saved_count++], c->record.id, KEY_SIZE);
    FILE *f = fopen(SAVED, "ab");
    if (!f) return;
    fwrite(c->record.id, KEY_SIZE, 1, f);
    fclose(f);
}

static bool exists(const char *path) {
    struct stat st;
    return !stat(path, &st);
}

// The file gets its name once it's complete, so a console that goes down can't leave half a report.
static bool writeFile(const char *path, const char *data, size_t length, bool record) {
    FILE *f = fopen(TEMPORARY, "wb");
    if (!f) return false;
    bool ok = record ? recordWrite(f, data, length) : fwrite(data, 1, length, f) == length;
    if (fclose(f)) ok = false;
    if (ok && !rename(TEMPORARY, path)) return true;
    remove(TEMPORARY);
    return false;
}

bool crashSave(const Crash *c, ReadAttachment read, Log log) {
    size_t length = 0;
    char *text = read(&c->record, &length);
    if (!text) {
        log("the crash can't be read\n");
        return false;
    }
    char game[64], time[24], path[256];
    const RecordInfo info = recordInfo(text, length);
    if (!pluginName(&info, game, sizeof game)) programName(info.program, info.process, game, sizeof game);
    for (char *p = game; *p; p++)
        if (strchr("\\/:*?\"<>|", *p)) *p = '-';
    fileTime(c->time, time);
    mkdir(CHLORINE, 0777);

    // If the file is already there, Chlorine saved it.
    snprintf(path, sizeof path, CHLORINE "/%s %s.txt", time, game);
    const bool ok = exists(path) || writeFile(path, text, length, true);
    free(text);
    log(ok ? "saved %s\n" : "%s can't be written\n", path);
    if (!ok) return false;

    if (c->has_screenshot) {
        char *jpeg = read(&c->screenshot, &length);
        strcpy(path + strlen(path) - 4, ".jpg");
        if (!jpeg || (!exists(path) && !writeFile(path, jpeg, length, false))) log("the screenshot can't be saved\n");
        free(jpeg);
    }
    noteSaved(c);
    return true;
}
