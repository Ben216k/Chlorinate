#include "folder.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "names.h"
#include "record.h"

#define JOURNAL FOLDER "/journal"
#define REPORT_SIZE 0x70
#define ATTACHMENT_SIZE 0x58
#define MAX_FILE (4l << 20)
#define PATH 256

static char *readFile(const char *path, long most, size_t *length) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *data = NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size > most) size = most;
    if (size > 0 && !fseek(f, 0, SEEK_SET) && (data = malloc(size + 1))) {
        *length = fread(data, 1, size, f);
        data[*length] = 0;
        if (*length != (size_t)size) {
            free(data);
            data = NULL;
        }
    }
    fclose(f);
    return data;
}

static void attachmentPath(char out[PATH], const Id *id) {
    char name[NAME_SIZE];
    erptName(name, id->id, true);
    snprintf(out, PATH, FOLDER "/%s", name);
}

static char *readAttachment(const Id *id, size_t *length) {
    char path[PATH];
    attachmentPath(path, id);
    return readFile(path, MAX_FILE, length);
}

static bool saveFromJournal(const uint8_t *data, size_t length, Log log) {
    uint32_t reports, attachments;
    if (length < 4) return true;
    memcpy(&reports, data, 4);
    if (reports > length / REPORT_SIZE) return true;
    const size_t second = 4 + reports * REPORT_SIZE + 0x34;
    if (second + 4 > length) return true;
    memcpy(&attachments, data + second, 4);
    if (attachments > (length - second - 4) / ATTACHMENT_SIZE) return true;

    bool ok = true;
    for (uint32_t i = 0; i < reports; i++) {
        const uint8_t *report = data + 4 + i * REPORT_SIZE;
        Crash c = {0};
        memcpy(&c.time, report + 0x40, sizeof c.time);
        for (uint32_t k = 0; k < attachments; k++) {
            const uint8_t *a = data + second + 4 + k * ATTACHMENT_SIZE;
            if (!memcmp(a, report + 4, sizeof(Id))) crashAttachment(&c, a + 0x14, (const char *)a + 0x38);
        }
        if (!c.has_record || crashIsSaved(&c)) continue;
        char path[PATH];
        struct stat st;
        attachmentPath(path, &c.record);
        if (stat(path, &st)) log("%s is missing\n", path);
        else if (!crashSave(&c, readAttachment, log)) ok = false;
    }
    return ok;
}

// Checks if erpt could have given a report or an attachment this name. `id` is only right for an attachment.
static bool isErptName(const char *name, Id *id, bool *attachment) {
    const size_t length = strlen(name);
    *attachment = length == 40 && !strcmp(name + 36, ".att");
    if (length != 36 && !*attachment) return false;
    memset(id, 0, sizeof *id);
    for (int i = 0, digits = 0; i < 36; i++) {
        const char c = name[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
            continue;
        }
        const int value = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (value < 0) return false;
        id->id[digits / 2] = id->id[digits / 2] << 4 | value;
        digits++;
    }
    return true;
}

static bool saveWithoutJournal(Log log) {
    DIR *folder = opendir(FOLDER);
    if (!folder) return true;
    bool ok = true;
    for (struct dirent *e; (e = readdir(folder));) {
        Crash c = {.has_record = true};
        bool attachment;
        if (!isErptName(e->d_name, &c.record, &attachment) || !attachment || crashIsSaved(&c)) continue;
        char path[PATH];
        snprintf(path, sizeof path, FOLDER "/%.40s", e->d_name);
        size_t length = 0;
        char *start = readFile(path, 0x200, &length);
        const bool record = start && recordIs(start);
        free(start);
        if (!record) continue;
        struct stat st;
        if (!stat(path, &st)) c.time = st.st_mtime;
        log("%.40s isn't in erpt's journal\n", e->d_name);
        if (!crashSave(&c, readAttachment, log)) ok = false;
    }
    closedir(folder);
    return ok;
}

bool folderSaveCrashes(Log log) {
    size_t length = 0;
    char *journal = readFile(JOURNAL, MAX_FILE, &length);
    bool ok = !journal || saveFromJournal((const uint8_t *)journal, length, log);
    free(journal);
    // This has to come second. The crashes in the journal are saved by then, so it only finds the others.
    return saveWithoutJournal(log) && ok;
}

bool folderEmpty(Log log) {
    int deleted = 0, before;
    // Deleting files while reading their folder can skip some, so this repeats until it finds none.
    do {
        before = deleted;
        DIR *folder = opendir(FOLDER);
        if (!folder) return true;
        for (struct dirent *e; (e = readdir(folder));) {
            Id id;
            bool attachment;
            if (!isErptName(e->d_name, &id, &attachment) && strcmp(e->d_name, "journal") &&
                strcmp(e->d_name, "forced-shutdown"))
                continue;
            char path[PATH];
            snprintf(path, sizeof path, FOLDER "/%.40s", e->d_name);
            if (remove(path)) {
                closedir(folder);
                log("%s can't be deleted\n", path);
                return false;
            }
            deleted++;
        }
        closedir(folder);
    } while (deleted != before);
    if (deleted) log("deleted %d files from the last session in " FOLDER "\n", deleted);
    return true;
}
