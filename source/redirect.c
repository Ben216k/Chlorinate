#include "redirect.h"

#include <switch.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "erpt.h"
#include "folder.h"
#include "fsmem.h"
#include "names.h"
#include "space.h"

_Static_assert(!__builtin_strcmp(FOLDER, "sdmc:" ERPT_PATH), "erpt has to get the folder that gets emptied");

#define OPENED PLUGIN "/probe.txt"
#define MARKER PLUGIN "/switching.txt"
#define PROBE "/probe"
#define TRIES 10
#define PAUSE 500000000  // between tries, in nanoseconds

#define RESULT_BITS 0x3FFFFF
#define EXISTS MAKERESULT(2, 2)

// Describes an item that was copied to the SD card.
typedef struct {
    Item item;
    u64 size;
    u8 hash[SHA256_HASH_SIZE];
} Copy;

static Log show;
static FsFileSystem g_folder;
static bool g_folder_open;
static bool g_switched;
static bool g_unsure;  // Closing the folder's session may not be safe.
static Plan g_plan;
static Copy g_copies[MAX_ITEMS];
static u32 g_copy_count;

// `problem` continues the sentence that `what` starts.
static bool fail(const char *what, const char *problem) {
    show("%s %s\n", what, problem);
    return false;
}

static bool failBecause(const char *what, const char *why) {
    show("%s: %s\n", what, why);
    return false;
}

static bool scan(Sessions *out, const Memory **m) {
    *m = fsmemRead();
    if (!*m) return false;
    if (fsmemUnread()) show("%lx bytes of FS's data couldn't be read\n", fsmemUnread());
    const char *why = sessionsRead(out, *m);
    if (why) show("FS's sessions can't be read: %s\n", why);
    return !why;
}

static void closeFolder(void) {
    if (g_folder_open) fsFsClose(&g_folder);
    g_folder_open = false;
}

// FS reads FS_MAX_PATH bytes from every path.
static const char *fsPath(const char *path) {
    static char full[FS_MAX_PATH];
    memset(full, 0, sizeof full);
    snprintf(full, sizeof full, "%s", path);
    return full;
}

static bool expect(const char *what, Result rc, Result want) {
    rc &= RESULT_BITS;
    if (rc == want) return true;
    show("%s returned %08X instead of %08X\n", what, rc, want);
    return false;
}

// ---- reports ----

static bool copied(const Item *item) {
    for (u32 i = 0; i < g_copy_count; i++)
        if (g_copies[i].item.attachment == item->attachment &&
            !memcmp(&g_copies[i].item.id, &item->id, sizeof item->id))
            return true;
    return false;
}

static void pathOf(char *out, size_t size, const Item *item) {
    char name[NAME_SIZE];
    erptName(name, item->id.id, item->attachment);
    snprintf(out, size, FOLDER "/%s", name);
}

// Copies the reports that aren't in the folder yet, so erpt can still open them after the switch.
static bool copyReports(void) {
    static Items items;
    if (!erptItems(&items)) return false;
    u32 added = 0;
    for (u32 i = 0; i < items.count; i++) {
        const Item *item = &items.list[i];
        if (copied(item)) continue;
        char path[128];
        pathOf(path, sizeof path, item);
        u8 *data;
        u64 size;
        Result rc = erptRead(item, &data, &size);
        if (R_FAILED(rc)) {
            // Nothing is lost, because erpt can't open it now either.
            show("%s can't be copied: %08X\n", path, rc);
            continue;
        }
        if (g_copy_count == MAX_ITEMS) {
            free(data);
            return fail(path, "is one file too many");
        }
        FILE *f = fopen(path, "wb");
        bool ok = f && fwrite(data, 1, size, f) == size;
        if (f && fclose(f)) ok = false;
        if (ok) {
            Copy *c = &g_copies[g_copy_count++];
            *c = (Copy){.item = *item, .size = size};
            sha256CalculateHash(c->hash, data, size);
            added++;
        }
        free(data);
        if (!ok) return fail(path, "can't be written");
    }
    if (added) show("copied %u files to " FOLDER "\n", added);
    return true;
}

// Reads every copied item through erpt again. After the switch, erpt gets it from the SD card.
static bool readThroughErpt(void) {
    u32 bad = 0;
    for (u32 i = 0; i < g_copy_count; i++) {
        const Copy *c = &g_copies[i];
        u8 *data;
        u64 size;
        u8 hash[SHA256_HASH_SIZE];
        Result rc = erptRead(&c->item, &data, &size);
        if (R_SUCCEEDED(rc)) sha256CalculateHash(hash, data, size);
        if (R_FAILED(rc) || size != c->size || memcmp(hash, c->hash, sizeof hash)) {
            char path[128];
            pathOf(path, sizeof path, &c->item);
            if (R_FAILED(rc)) show("erpt can't read %s: %08X\n", path, rc);
            else show("erpt reads different data for %s\n", path);
            bad++;
        }
        free(data);
    }
    if (bad) return false;
    show("erpt can read all %u files\n", g_copy_count);
    return true;
}

// ---- finding sessions ----

// Finds the plugin's own SD card session by opening a file and looking for the session that gained one.
static bool findOwn(u64 *out) {
    static Sessions before, open;
    const Memory *m;
    FILE *f = fopen(OPENED, "w");
    if (!f) return fail(OPENED, "can't be written");
    fputs("chlorinate\n", f);
    fclose(f);
    for (int i = 0; i < TRIES; i++) {
        if (!scan(&before, &m)) return false;
        f = fopen(OPENED, "r");
        if (!f) return fail(OPENED, "can't be opened");
        const bool ok = scan(&open, &m);
        fclose(f);
        if (!ok) return false;
        Session s;
        const char *why = findFollower(&s, &before, &open, false);
        if (!why) {
            *out = s.addr;
            return true;
        }
        show("Chlorinate's own SD card session wasn't found (try %d of %d): %s\n", i + 1, TRIES, why);
    }
    return false;
}

typedef enum {
    ERPT_UNKNOWN,
    ERPT_NAND,
    ERPT_SENT,
} ErptPlace;

static ErptPlace findErptNow(void) {
    static Sessions now;
    const Memory *m;
    const char *why = NULL;
    for (int i = 0; i < TRIES; i++) {
        if (i) svcSleepThread(PAUSE);
        Session s;
        if (!scan(&now, &m)) continue;
        if (!(why = findErpt(&s, m, &now))) return ERPT_NAND;
        if (findSent(m, &now)) {
            show("erpt already uses " FOLDER "\n");
            return ERPT_SENT;
        }
    }
    show("erpt's session wasn't found: %s\n", why ? why : "FS's memory can't be read");
    return ERPT_UNKNOWN;
}

// ---- the switch ----

// Checks that the plan's folder is the one the plugin opened, by opening a directory in it.
static bool folderIsOurs(const Plan *p) {
    static Sessions before, open;
    const Memory *m;
    FsDir d;
    if (!scan(&before, &m)) return false;
    if (!expect("opening the folder", fsFsOpenDirectory(&g_folder, fsPath("/"), FsDirOpenMode_ReadDirs, &d), 0))
        return false;
    const bool ok = scan(&open, &m);
    fsDirClose(&d);
    if (!ok) return false;
    Session s;
    const char *why = findFollower(&s, &before, &open, true);
    if (why) return failBecause("the folder's session wasn't found", why);
    return s.addr == p->folder.addr ? true : fail("the folder", "has another session than the one that was checked");
}

static bool openFolder(Plan *p, u64 own) {
    static Sessions before, after;
    const Memory *m;
    _Static_assert(FsImageDirectoryId_Sd == 1, "0 is the NAND");
    for (int i = 0; i < TRIES; i++) {
        if (!scan(&before, &m)) return false;
        if (!expect("opening the Album folder", fsOpenImageDirectoryFileSystem(&g_folder, FsImageDirectoryId_Sd), 0))
            return false;
        g_folder_open = true;
        const char *why = scan(&after, &m) ? planErpt(p, m, &before, &after, own) : "FS's memory can't be read";
        if (!why && folderIsOurs(p)) return true;
        if (why) show("it isn't safe to switch yet (try %d of %d): %s\n", i + 1, TRIES, why);
        closeFolder();
        svcSleepThread(PAUSE);
    }
    return false;
}

static void announce(const Plan *p, int write) {
    const Write *w = &p->writes[write];
    show("write %d of %d changes %s at %016lx, %u bytes\n", write + 1, PLAN_WRITES, w->what, w->addr, w->size);
}

static bool makeWrite(const Plan *p, int write) {
    bool wrote;
    const char *why = planWrite(p, write, fsmemAccess(), &wrote);
    if (!why) return true;
    // A wrong path does no harm, because nothing uses the folder after a failure. The other two writes decide what
    // closing the sessions frees.
    if (wrote && write != WRITE_PATH) g_unsure = true;
    return failBecause(p->writes[write].what, why);
}

// FS can be changing an object during a scan, so this only fails if every try does.
static bool checkState(const Plan *p) {
    static Sessions now;
    const Memory *m;
    for (int i = 0; i < TRIES; i++) {
        if (i) svcSleepThread(PAUSE);
        const char *why = scan(&now, &m) ? planCheck(p, m, &now, !g_folder_open) : "FS's memory can't be read";
        if (!why) return true;
        show("the switch doesn't look right (try %d of %d): %s\n", i + 1, TRIES, why);
    }
    g_unsure = true;
    return false;
}

static bool makeSafe(void) {
    static Sessions now;
    const Memory *m;
    show("making sure that the sessions can be closed safely\n");
    for (int i = 0; i < TRIES; i++) {
        if (i) svcSleepThread(PAUSE);
        const char *why = scan(&now, &m)
                              ? planMakeSafe(&g_plan, &now, g_folder_open, fsmemAccess())
                              : "FS's memory can't be read";
        if (!why) return true;
        show("they can't be closed yet (try %d of %d): %s\n", i + 1, TRIES, why);
    }
    return false;
}

// Checks that the folder's session writes to FOLDER and not to the Album folder.
static bool checkFolder(void) {
    u8 token[32], back[33];
    randomGet(token, sizeof token);
    FsFile f;
    Result rc = fsFsCreateFile(&g_folder, fsPath(PROBE), 0, 0) & RESULT_BITS;
    if (rc != EXISTS && !expect("creating the test file", rc, 0)) return false;
    rc = fsFsOpenFile(&g_folder, fsPath(PROBE), FsOpenMode_Write | FsOpenMode_Append, &f);
    if (!expect("opening the test file", rc, 0)) return false;
    const bool ok = expect("writing the test file", fsFileWrite(&f, 0, token, sizeof token, FsWriteOption_Flush), 0);
    fsFileClose(&f);
    if (!ok || !expect("committing the test file", fsFsCommit(&g_folder), 0)) return false;

    FILE *on_card = fopen(FOLDER PROBE, "rb");
    if (!on_card) return fail(FOLDER PROBE, "isn't on the SD card");
    const bool same = fread(back, 1, sizeof back, on_card) == sizeof token && !memcmp(back, token, sizeof token);
    fclose(on_card);
    if (!same) return fail(FOLDER PROBE, "is different on the SD card");
    struct stat st;
    if (!stat("sdmc:" ALBUM_PATH PROBE, &st) || !stat("sdmc:" PROBE, &st)) return fail(PROBE, "is in the wrong place");
    return expect("deleting the test file", fsFsDeleteFile(&g_folder, fsPath(PROBE)), 0);
}

// Makes erpt delete its shutdown file. erpt returns 0 even if it couldn't, which can happen while it has the file open.
// So its session has to be idle both before and after.
static bool forgetShutdown(const Plan *p) {
    const char *why = NULL;
    for (int i = 0; i < 100; i++) {
        if (i) svcSleepThread(50000000);
        if ((why = planErptIdle(p, fsmemAccess()))) continue;
        if (!expect("deleting forced-shutdown", erptForgetShutdown(), 0)) return false;
        if (!(why = planErptIdle(p, fsmemAccess()))) return true;
    }
    return failBecause("forced-shutdown can't be deleted safely", why);
}

static bool switchErpt(u64 own) {
    const Plan *p = &g_plan;
    if (!copyReports() || !openFolder(&g_plan, own)) return false;
    show("the folder's session is at %016lx\n", p->folder.addr);
    announce(p, WRITE_PATH);
    if (!makeWrite(p, WRITE_PATH) || !checkFolder()) return false;
    show("the folder now leads to " FOLDER "\n");
    announce(p, WRITE_OWNERS);
    if (!makeWrite(p, WRITE_OWNERS)) return false;

    if (!copyReports()) return false;  // erpt can have new ones by now.

    // erpt can write to the NAND until the last write, so nothing slow can come between here and there. That includes
    // logging.
    show("deleting forced-shutdown on the NAND\n");
    announce(p, WRITE_SESSION);
    if (!forgetShutdown(p)) return false;
    const bool made = makeWrite(p, WRITE_SESSION);
    g_switched = made || g_unsure;
    if (!made || !checkState(p)) return false;
    show("erpt now uses " FOLDER "\n");
    const bool reads = readThroughErpt();
    show("closing the folder's session\n");
    closeFolder();
    return checkState(p) && reads && readThroughErpt();
}

// This can fail while LayeredFS is still patching FS, right after HEN starts.
static bool connect(void) {
    for (int i = 0; i < TRIES; i++) {
        if (i) svcSleepThread(PAUSE);
        if (fsmemOpen(show)) return true;
        fsmemClose();
        if (fsmemIsOther()) break;
    }
    return false;
}

static bool mark(void) {
    FILE *f = fopen(MARKER, "w");
    if (!f) return fail(MARKER, "can't be written");
    fputs("Chlorinate was sending erpt to the SD card. If this file is still here later, that never finished, and\n"
          "Chlorinate doesn't try again until the file is deleted.\n", f);
    return !fclose(f);
}

static Redirect redirect(void) {
    u64 own = 0;
    if (!connect() || !findOwn(&own)) return REDIRECT_OFF;
    const ErptPlace place = findErptNow();
    if (place == ERPT_SENT) return spaceHold(show), REDIRECT_ON;
    if (place != ERPT_NAND) return REDIRECT_OFF;

    // erpt is on the NAND, so nothing uses the folder.
    struct stat st;
    mkdir(FOLDER, 0777);
    if (stat(FOLDER, &st) || !S_ISDIR(st.st_mode)) return fail(FOLDER, "can't be made"), REDIRECT_OFF;
    if (!folderSaveCrashes(show) || !folderEmpty(show) || !spaceIsEnough(show)) return REDIRECT_OFF;
    if (!stat(MARKER, &st)) {
        fail(MARKER, "exists, so the last switch never finished. Delete it to try again");
        return REDIRECT_OFF;
    }
    if (!mark()) return REDIRECT_OFF;
    spaceHold(show);

    const bool ok = switchErpt(own);
    if (g_unsure) g_unsure = !makeSafe();
    if (g_unsure) return REDIRECT_UNSAFE;
    closeFolder();
    remove(MARKER);
    if (!ok && g_switched) show("erpt was switched, but a check failed afterwards\n");
    return g_switched ? REDIRECT_ON : REDIRECT_OFF;
}

Redirect redirectErpt(Log log) {
    show = log;
    const Redirect result = redirect();
    if (result != REDIRECT_UNSAFE) fsmemClose();
    remove(OPENED);
    return result;
}
