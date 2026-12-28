// Tests the saving and the emptying on made-up erpt files.
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../source/folder.h"
#include "../source/names.h"
#include "game.h"

#define RECORD "chlorine-creport 1.3.0\n\ncrash: data abort at m0+0x10\n"
#define KAIHEN_RECORD "kaihen-creport 1\n\ncrash: user break at m0+0x460\n"
#define ALL 4  // Three of the crashes are in the journal.

static int g_failed;

static void check(bool ok, const char *what) {
    if (!ok) printf("FAILED: %s\n", what);
    g_failed += !ok;
}

// ---- stand-ins for the console ----

static int g_named;

void programName(uint64_t program, const char *process, char *out, size_t size) {
    (void)program, (void)process;
    snprintf(out, size, "Game: %d", ++g_named);  // File names can't have the colon.
}

void fileTime(int64_t time, char out[24]) {
    const time_t t = time;
    strftime(out, 24, "%Y-%m-%d %H-%M-%S", gmtime(&t));
}

static void say(const char *format, ...) {
    va_list args;
    va_start(args, format);
    if (getenv("VERBOSE")) vprintf(format, args);
    va_end(args);
}

// ---- files ----

static bool endsWith(const char *name, const char *ending) {
    const size_t length = strlen(name), end = strlen(ending);
    return name[0] != '.' && length >= end && !strcmp(name + length - end, ending);
}

static int count(const char *folder, const char *ending) {
    int n = 0;
    DIR *d = opendir(folder);
    for (struct dirent *e; d && (e = readdir(d));) n += endsWith(e->d_name, ending);
    if (d) closedir(d);
    return n;
}

static void deleteFiles(const char *folder, const char *ending) {
    DIR *d = opendir(folder);
    for (struct dirent *e; d && (e = readdir(d));) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", folder, e->d_name);
        if (endsWith(e->d_name, ending)) remove(path);
    }
    if (d) closedir(d);
}

static void writeFile(const char *path, const void *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(data, 1, size, f) != size || fclose(f)) {
        perror(path);
        exit(1);
    }
}

// ---- erpt's files ----

#define REPORTS 5
#define ATTACHMENTS 9

static uint8_t g_journal[4 + REPORTS * 0x70 + 0x34 + 4 + ATTACHMENTS * 0x58 + 0x40];

static void makeId(uint8_t id[0x14], int kind, int number) {
    for (int i = 0; i < 0x14; i++) id[i] = (uint8_t)(kind * 0x31 + number * 0x17 + i * 0x0B);
}

static void writeObject(const uint8_t *id, bool attachment, const char *data) {
    char name[NAME_SIZE], path[1024];
    erptName(name, id, attachment);
    snprintf(path, sizeof path, FOLDER "/%s", name);
    writeFile(path, data, strlen(data));
}

static void makeFiles(void) {
    static const struct {
        int report;  // -1 if it belongs to no report
        const char *name, *data;
    } attachments[ATTACHMENTS] = {
        {0, "syslog.bin.lz4", "log"},
        {0, "chlorine-creport.txt", RECORD},
        {0, "screenshot", "jpeg"},
        {1, "syslog.bin.lz4", "log"},
        {2, "crash-report.txt", KAIHEN_RECORD},
        {3, "nxdmp.gz", "dump"},
        {4, "screenshot", "jpeg"},
        {4, "lastlight-creport.txt", RECORD},
        {-1, "gpu.dmp", "dump"},
    };
    const uint32_t reports = REPORTS, count = ATTACHMENTS;
    memset(g_journal, 0, sizeof g_journal);
    uint8_t *at = g_journal;
    memcpy(at, &reports, 4);
    at += 4;
    for (int i = 0; i < REPORTS; i++, at += 0x70) {
        const int64_t written = 1800000000 + i * 60;
        makeId(at + 4, 1, i);
        memcpy(at + 0x40, &written, 8);
        writeObject(at + 4, false, "body");
    }
    at += 0x34;
    memcpy(at, &count, 4);
    at += 4;
    for (int i = 0; i < ATTACHMENTS; i++, at += 0x58) {
        const uint32_t size = (uint32_t)strlen(attachments[i].data);
        if (attachments[i].report >= 0) makeId(at, 1, attachments[i].report);
        makeId(at + 0x14, 2, i);
        memcpy(at + 0x30, &size, 4);
        strcpy((char *)at + 0x38, attachments[i].name);
        writeObject(at + 0x14, true, attachments[i].data);
    }
    writeFile(FOLDER "/journal", g_journal, sizeof g_journal);
    writeFile(FOLDER "/forced-shutdown", "x", 1);

    // The console went down before this one got into the journal.
    uint8_t id[0x14];
    makeId(id, 3, 0);
    writeObject(id, true, RECORD);
}

static void start(void) {
    folderEmpty(say);
    deleteFiles(CHLORINE, ".txt");
    deleteFiles(CHLORINE, ".jpg");
    remove(PLUGIN "/saved.bin");
    crashLoadSaved();
    makeFiles();
}

static int saved(void) {
    return count(CHLORINE, ".txt");
}

// ---- tests ----

int main(void) {
    mkdir(CHLORINE, 0777);
    mkdir(PLUGIN, 0777);
    mkdir(FOLDER, 0777);

    start();
    check(folderSaveCrashes(say) && saved() == ALL, "every crash is saved");
    check(count(CHLORINE, ".jpg") == 2, "the screenshots are saved");
    check(!count(CHLORINE, ".tmp"), "no temporary file stays");
    deleteFiles(CHLORINE, ".txt");
    check(folderSaveCrashes(say) && !saved(), "a deleted crash isn't saved again");
    crashLoadSaved();
    check(folderSaveCrashes(say) && !saved(), "a deleted crash isn't saved again after a restart");

    writeFile(FOLDER "/notes.txt", "mine", 4);
    check(folderEmpty(say) && count(FOLDER, "") == 1 && !remove(FOLDER "/notes.txt"), "only erpt's files are deleted");
    check(folderSaveCrashes(say) && folderEmpty(say), "an empty folder is fine");

    start();
    remove(FOLDER "/journal");
    check(folderSaveCrashes(say) && saved() == ALL, "every crash is saved without a journal");

    // This is what's left if the console goes down while erpt is writing the journal.
    start();
    folderSaveCrashes(say);
    writeFile(FOLDER "/journal", g_journal, 100);
    check(folderSaveCrashes(say) && saved() == ALL, "a broken journal saves nothing twice");

    start();
    deleteFiles(FOLDER, ".att");
    check(folderSaveCrashes(say) && !saved(), "crashes whose files are gone don't hold anything up");

    start();
    srand(1);
    for (int i = 0; i < 2000; i++) {
        uint8_t damaged[sizeof g_journal];
        memcpy(damaged, g_journal, sizeof damaged);
        for (int k = 0; k < 4; k++) damaged[(size_t)rand() % (k ? sizeof damaged : 4)] = (uint8_t)rand();
        writeFile(FOLDER "/journal", damaged, rand() % 3 ? sizeof damaged : (size_t)rand() % sizeof damaged);
        folderSaveCrashes(say);
    }
    check(saved() == ALL, "damaged journals save every crash once");

    // If a crash can't be saved, it has to stay in the folder for the next time.
    start();
    chmod(CHLORINE, 0555);
    check(!folderSaveCrashes(say), "a crash that can't be saved is reported");
    chmod(CHLORINE, 0755);
    check(folderSaveCrashes(say) && saved() == ALL, "a crash that couldn't be saved is saved the next time");

    puts(g_failed ? "FAILED" : "passed");
    return g_failed != 0;
}
