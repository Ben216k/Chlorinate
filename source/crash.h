// Saves crash reports the way Chlorine does: as <time> <game>.txt in its folder, with the screenshot next to it.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef CHLORINE
#define CHLORINE "sdmc:/chlorine"
#endif
#ifndef PLUGIN
#define PLUGIN "sdmc:/kaihen/plugins/chlorinate"
#endif

typedef struct {
    uint8_t id[0x14];
} Id;

typedef struct {
    int64_t time;  // in seconds since 1970
    bool has_record;
    bool has_screenshot;
    Id record;
    Id screenshot;
} Crash;

typedef void (*Log)(const char *format, ...);

// Reads an attachment and puts a 0 after it. Returns NULL if that fails. The caller frees the data.
typedef char *(*ReadAttachment)(const Id *id, size_t *length);

// Notes an attachment's ID if it's the crash or the screenshot. A `name` with 0x20 characters has no 0 after it.
void crashAttachment(Crash *crash, const uint8_t *id, const char *name);

// A crash is saved only once, so one that was deleted from Chlorine's folder doesn't come back.
void crashLoadSaved(void);
bool crashIsSaved(const Crash *crash);

// Returns false if the crash can't be read or written. If only the screenshot can't be, that gets logged.
bool crashSave(const Crash *crash, ReadAttachment read, Log log);

// Writes the local time the way Chlorine does in file names. The tests have their own version.
void fileTime(int64_t time, char out[24]);
