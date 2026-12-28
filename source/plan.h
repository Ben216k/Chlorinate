// Plans and makes the writes to FS's memory that send a session to a folder on the SD card. It finds and checks every
// object they involve. It works on copies of FS's memory, and reaches the real one through FsAccess.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ERPT_SAVE_ID 0x80000000000000D1ULL
#define ALBUM_PATH "/Nintendo/Album"
#define PATH_SIZE 16  // This is the size of FS's buffer for ALBUM_PATH, so a path has at most 15 characters.
#define ERPT_PATH "/kaihen/erpt"

#define MAX_REGIONS 64
#define MAX_SESSIONS 512
#define PLAN_WRITES 3
#define WRITE_MAX 32

typedef struct {
    uint64_t addr;
    uint64_t size;
    const uint8_t *data;
} Region;

// Holds a copy of all of FS's writable data.
typedef struct {
    uint64_t base;  // FS's text starts here.
    Region regions[MAX_REGIONS];
    int count;
} Memory;

typedef struct {
    uint64_t addr;
    uint64_t filesystem;
    uint64_t control;
    uint32_t flags;
    uint32_t refs;
    uint32_t files;
} Session;

typedef struct {
    Session list[MAX_SESSIONS];
    int count;
} Sessions;

typedef struct {
    const char *what;
    uint64_t addr;
    uint32_t size;
    uint8_t expected[WRITE_MAX];
    uint8_t replacement[WRITE_MAX];
} Write;

typedef struct {
    Session erpt;
    Session folder;
    uint64_t base;
    uint64_t sd;
    uint64_t path;
    char new_path[PATH_SIZE];
    Write writes[PLAN_WRITES];  // They have to be made in this order.
} Plan;

enum { WRITE_PATH, WRITE_OWNERS, WRITE_SESSION };

typedef struct {
    // Writes `replacement` if FS's memory has `expected` there. It can return false after writing, because RO also
    // reports an error if it can't unmap the memory afterwards.
    bool (*replace)(void *context, const Write *w);
    bool (*read)(void *context, uint64_t addr, void *out, uint32_t size);
    void *context;
} FsAccess;

// The layouts here come from these parts of FS's code. They're read from FS, masked and hashed together.
typedef struct {
    uint32_t start;
    uint32_t end;
} Span;

#define CODE_SPANS 7
extern const Span kCode[CODE_SPANS];
#define CODE_SIZE 0x4358  // This is the size of all the spans together.
extern const uint8_t kCodeHash[32];
#define TEXT_SIZE 0x24E000
// Without the exFAT driver, FS 23.0.1 has this size, and none of the addresses here are right for it.
#define TEXT_SIZE_NO_EXFAT 0x23E000

// Zeroes the instructions that kaiHEN patches. `code` has all the spans in a row.
void codeMask(uint8_t *code);

// The functions that return a string return NULL if they succeed, and otherwise the reason they refused.

const char *sessionsRead(Sessions *out, const Memory *m);

// Finds the session that has one more open file or directory in `open` than in `before`.
const char *findFollower(Session *out, const Sessions *before, const Sessions *open, bool directory);

// Finds the SD card's filesystem through the plugin's own session. Every other SD card session has to use the same one.
const char *findSd(uint64_t *out, const Memory *m, const Sessions *all, uint64_t own_session);

const char *findErpt(Session *out, const Memory *m, const Sessions *all);

// Returns true if a session already uses ERPT_PATH.
bool findSent(const Memory *m, const Sessions *all);

// Finds the SD card Album session that is in `after` and not in `before`.
const char *findFolder(Session *out, uint64_t *path, const Memory *m, const Sessions *before, const Sessions *after,
                       uint64_t sd);

// `after` was read from `m`, and `own_session` is the plugin's own SD card session.
const char *planErpt(Plan *out, const Memory *m, const Sessions *before, const Sessions *after, uint64_t own_session);

// Makes one write and always reads it back. `wrote` is only false if FS's memory still has the old bytes.
const char *planWrite(const Plan *p, int write, const FsAccess *fs, bool *wrote);

// Checks that erpt's session hasn't changed since the plan, and that nothing is using it.
const char *planErptIdle(const Plan *p, const FsAccess *fs);

// Checks FS's memory after all the writes. erpt's session has to use the folder, with the right number of owners, and
// its old filesystem has to be still there.
const char *planCheck(const Plan *p, const Memory *m, const Sessions *now, bool folder_closed);

// Makes it safe to close the plugin's sessions after something went wrong. If a filesystem has fewer owners than
// sessions, the first session to close would free it while the others still use it. So this raises the count. A count
// that's too high only keeps the filesystem in memory. `now` has to be a new scan. If this refuses, closing may not be
// safe.
const char *planMakeSafe(const Plan *p, const Sessions *now, bool folder_open, const FsAccess *fs);
