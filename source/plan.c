#include "plan.h"

#include <string.h>

// These are offsets from the start of FS's text, on 23.0.1 with exFAT.
#define VTABLES 0x2A8000
#define VTABLES_END 0x2B9000
#define SESSION_VTABLE 0x2B1E20
#define SESSION_INTERFACE_VTABLE 0x2B1EE0
#define FILE_VTABLE 0x2B2080
#define SAVE 0x2AD9E8

#define SESSION_SIZE 0x30
#define FILE_SIZE 0x28
#define CONTROL_SIZE 0x18
#define SUBDIRECTORY_SIZE 0x48
#define SAVE_SESSION_FLAGS 0x30
#define MAX_REFS 256

// Each filesystem comes right after its control block, and both have a vtable.
typedef struct {
    uint32_t object;
    uint32_t control;
} Class;

static const Class kSaveOuter = {0x2ADEA8, 0x2AAE98};
static const Class kOuter = {0x2ADDE8, 0x2AAE18};
static const Class kInner = {0x2AEB68, 0x2AADD8};
static const Class kSave = {SAVE, 0x2AA818};
static const Class kSaveBase = {0x2AD668, 0x2ABDD8};
static const Class kSubdirectory = {0x2AEC28, 0x2AA898};
static const Class kSd = {0x2ADF68, 0x2AB698};

const Span kCode[CODE_SPANS] = {
    {0x69D00, 0x6A8C0},  // joining and normalizing paths
    {0x6E1B0, 0x6E904},  // the filesystems around every session's
    {0xD3F70, 0xD44A0},  // opening the Album folder
    {0xFA4A0, 0xFA970},  // making a subdirectory filesystem
    {0x103390, 0x104E10},  // the session's methods
    {0x1ECA50, 0x1ED5C0},  // the subdirectory filesystem's methods
    {0x24A7A0, 0x24A7F4},  // releasing a control block
};

const uint8_t kCodeHash[32] = {
    0x77, 0xC5, 0x4C, 0xDB, 0x43, 0x10, 0x39, 0x29, 0x2C, 0x0B, 0x4E, 0x70, 0x34, 0x23, 0x93, 0xD9,
    0x21, 0xC3, 0x55, 0xEB, 0xAD, 0x3B, 0x38, 0x32, 0x86, 0xC6, 0x76, 0xD5, 0x12, 0x4C, 0x37, 0x86,
};

static const uint32_t kPatched[] = {0x1033C4, 0x1042E0, 0x1045B0, 0x1048C0};

void codeMask(uint8_t *code) {
    for (int s = 0; s < CODE_SPANS; s++) {
        for (size_t i = 0; i < sizeof kPatched / sizeof *kPatched; i++)
            if (kPatched[i] >= kCode[s].start && kPatched[i] < kCode[s].end)
                memset(code + (kPatched[i] - kCode[s].start), 0, 4);
        code += kCode[s].end - kCode[s].start;
    }
}

static const uint8_t *at(const Memory *m, uint64_t addr, uint64_t size) {
    for (int i = 0; i < m->count; i++) {
        const Region *g = &m->regions[i];
        if (addr >= g->addr && size <= g->size && addr - g->addr <= g->size - size) return g->data + (addr - g->addr);
    }
    return NULL;
}

static uint64_t word(const uint8_t *p) {
    uint64_t v;
    memcpy(&v, p, sizeof v);
    return v;
}

static uint32_t half(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, sizeof v);
    return v;
}

static bool live(uint32_t refs) {
    return refs && refs <= MAX_REFS;
}

const char *sessionsRead(Sessions *out, const Memory *m) {
    memset(out, 0, sizeof *out);
    for (int r = 0; r < m->count; r++) {
        const Region *g = &m->regions[r];
        for (uint64_t i = 0; i + SESSION_SIZE <= g->size; i += 8) {
            const uint8_t *p = g->data + i;
            if (word(p) != m->base + SESSION_VTABLE || word(p + 8) != m->base + SESSION_INTERFACE_VTABLE) continue;
            if (!live(half(p + 0x28))) continue;
            if (out->count == MAX_SESSIONS) return "FS has too many sessions";
            out->list[out->count++] = (Session){.addr = g->addr + i,
                                                .filesystem = word(p + 0x10),
                                                .control = word(p + 0x18),
                                                .flags = half(p + 0x20),
                                                .refs = half(p + 0x28)};
        }
    }
    if (!out->count) return "FS has no sessions that Chlorinate recognizes";
    for (int r = 0; r < m->count; r++) {
        const Region *g = &m->regions[r];
        for (uint64_t i = 0; i + FILE_SIZE <= g->size; i += 8) {
            const uint8_t *p = g->data + i;
            if (word(p) != m->base + FILE_VTABLE || !live(half(p + 0x20))) continue;
            for (int s = 0; s < out->count; s++)
                if (out->list[s].addr + 8 == word(p + 8)) out->list[s].files++;
        }
    }
    return NULL;
}

static const Session *same(const Sessions *all, const Session *s) {
    for (int i = 0; i < all->count; i++)
        if (all->list[i].addr == s->addr && all->list[i].filesystem == s->filesystem &&
            all->list[i].control == s->control)
            return &all->list[i];
    return NULL;
}

const char *findFollower(Session *out, const Sessions *before, const Sessions *open, bool directory) {
    int found = 0;
    for (int i = 0; i < open->count; i++) {
        const Session *o = &open->list[i], *b = same(before, o);
        if (!b || o->files != b->files + !directory || o->refs != b->refs + 1) continue;
        *out = *o;
        found++;
    }
    return found == 1 ? NULL : found ? "more than one session opened something" : "no session opened anything";
}

// Returns a filesystem's control block. The filesystem itself is CONTROL_SIZE after it.
static const uint8_t *filesystem(const Memory *m, uint64_t addr, const Class *class) {
    const uint8_t *p = addr & 7 ? NULL : at(m, addr - CONTROL_SIZE, CONTROL_SIZE + SUBDIRECTORY_SIZE);
    return p && word(p) == m->base + class->control && word(p + CONTROL_SIZE) == m->base + class->object ? p : NULL;
}

// Follows a filesystem to the ones inside it and checks each one's class. `inner` gets the last one.
static bool chain(const Memory *m, uint64_t addr, const Class *const *classes, int count, uint64_t *inner) {
    for (int i = 0; i < count; i++) {
        const uint8_t *p = filesystem(m, addr, classes[i]);
        if (!p) return false;
        if (i == count - 1) break;
        // A subdirectory has the control block's pointer one word further on.
        const uint64_t next = word(p + CONTROL_SIZE + 8);
        const uint64_t control = word(p + CONTROL_SIZE + (classes[i] == &kSubdirectory ? 0x18 : 0x10));
        if (control != next - CONTROL_SIZE) return false;
        addr = next;
    }
    *inner = addr;
    return true;
}

// Checks that the session is the only owner of its filesystem.
static const char *checkOwner(const Memory *m, const Sessions *all, const Session *s) {
    const uint8_t *c = s->control & 7 ? NULL : at(m, s->control, CONTROL_SIZE);
    if (!c || s->control != s->filesystem - CONTROL_SIZE)
        return "the filesystem's control block isn't where it should be";
    if (word(c + 8) || word(c + 16)) return "something else holds the filesystem";
    for (int i = 0; i < all->count; i++)
        if (all->list[i].addr != s->addr && all->list[i].filesystem == s->filesystem)
            return "another session has the same filesystem";
    return NULL;
}

const char *findSd(uint64_t *out, const Memory *m, const Sessions *all, uint64_t own_session) {
    static const Class *const classes[] = {&kOuter, &kInner, &kSd};
    uint64_t sd = 0;
    for (int i = 0; i < all->count; i++)
        if (all->list[i].addr == own_session && !chain(m, all->list[i].filesystem, classes, 3, &sd))
            return "the plugin's own SD card session has unexpected classes";
    if (!sd) return "the plugin's own SD card session is gone";
    for (int i = 0; i < all->count; i++) {
        uint64_t other;
        if (chain(m, all->list[i].filesystem, classes, 3, &other) && other != sd)
            return "two SD card sessions have different filesystems";
    }
    *out = sd;
    return NULL;
}

const char *findErpt(Session *out, const Memory *m, const Sessions *all) {
    static const Class *const classes[] = {&kSaveOuter, &kOuter, &kInner, &kSave, &kSaveBase};
    int found = 0;
    for (int i = 0; i < all->count; i++) {
        // This counts every session that leads to erpt's save, whatever its classes are.
        uint64_t fs = all->list[i].filesystem;
        for (int depth = 0; depth < 8; depth++) {
            const uint8_t *p = fs & 7 ? NULL : at(m, fs, 0x30);
            if (!p || word(p) < m->base + VTABLES || word(p) >= m->base + VTABLES_END) break;
            if (word(p) == m->base + SAVE) {
                if (word(p + 0x28) != ERPT_SAVE_ID) break;
                *out = all->list[i];
                found++;
                break;
            }
            fs = word(p + 8);
        }
    }
    if (!found) return "no session has erpt's save data";
    if (found > 1) return "more than one session has erpt's save data";

    uint64_t inner;
    if (!chain(m, out->filesystem, classes, 5, &inner)) return "erpt's session has unexpected classes";
    if (out->flags != SAVE_SESSION_FLAGS) return "erpt's session has unexpected flags";
    if (out->files) return "erpt has a file open";
    if (out->refs != 1) return "something else holds erpt's session";
    return checkOwner(m, all, out);
}

bool findSent(const Memory *m, const Sessions *all) {
    static const Class *const classes[] = {&kOuter, &kInner, &kSubdirectory, &kSd};
    for (int i = 0; i < all->count; i++) {
        uint64_t subdirectory, sd;
        if (!chain(m, all->list[i].filesystem, classes, 3, &subdirectory) ||
            !chain(m, all->list[i].filesystem, classes, 4, &sd))
            continue;
        const uint8_t *p = at(m, subdirectory, SUBDIRECTORY_SIZE);
        const uint8_t *text = p ? at(m, word(p + 0x20), PATH_SIZE) : NULL;
        if (text && !memcmp(text, ERPT_PATH, sizeof ERPT_PATH)) return true;
    }
    return false;
}

const char *findFolder(Session *out, uint64_t *path, const Memory *m, const Sessions *before, const Sessions *after,
                       uint64_t sd) {
    static const Class *const classes[] = {&kOuter, &kInner, &kSubdirectory, &kSd};
    static const char album[PATH_SIZE] = ALBUM_PATH;
    int found = 0;
    for (int i = 0; i < after->count; i++) {
        uint64_t inner;
        if (same(before, &after->list[i]) || !chain(m, after->list[i].filesystem, classes, 3, &inner)) continue;
        *out = after->list[i];
        found++;
    }
    if (!found) return "no new session has a folder on the SD card";
    if (found > 1) return "more than one new session has a folder";

    uint64_t subdirectory = 0, inner;
    if (!chain(m, out->filesystem, classes, 3, &subdirectory) || !chain(m, out->filesystem, classes, 4, &inner))
        return "the folder's session has unexpected classes";
    if (inner != sd) return "the folder isn't on the SD card's filesystem";
    if (out->flags) return "the folder's session has unexpected flags";
    if (out->files || out->refs != 1) return "something else holds the folder's session";

    // The path is about to change, so nothing else may own any part of the folder.
    uint64_t level = out->filesystem;
    for (int i = 0; i < 3; i++) {
        const uint8_t *p = filesystem(m, level, classes[i]);
        if (!p || word(p + 8) || word(p + 16)) return "something else holds part of the folder";
        level = word(p + CONTROL_SIZE + 8);
    }

    const uint8_t *p = at(m, subdirectory, SUBDIRECTORY_SIZE);
    if (!p || word(p + 0x10) != sd || word(p + 0x18) != sd - CONTROL_SIZE)
        return "the folder's base isn't the SD card's filesystem";
    *path = word(p + 0x20);
    if (word(p + 0x28) != *path || word(p + 0x30) != PATH_SIZE || word(p + 0x38) != PATH_SIZE || p[0x40] != 1)
        return "the folder's path has an unexpected layout";
    const uint8_t *text = at(m, *path, PATH_SIZE);
    if (!text || memcmp(text, album, PATH_SIZE)) return "the folder's path isn't " ALBUM_PATH;
    return checkOwner(m, after, out);
}

static bool addWrite(Write *w, const Memory *m, const char *what, uint64_t addr, uint32_t size) {
    const uint8_t *p = at(m, addr, size);
    if (!p || (addr & 7) || size > WRITE_MAX) return false;
    *w = (Write){.what = what, .addr = addr, .size = size};
    memcpy(w->expected, p, size);
    memcpy(w->replacement, p, size);
    return true;
}

static bool overlaps(const Write *w, uint64_t addr, uint64_t size) {
    return w->addr < addr + size && addr < w->addr + w->size;
}

// Checks if a write would touch another session, its filesystem or its control block.
static bool touchesOthers(const Plan *p, const Sessions *all) {
    for (int i = 0; i < PLAN_WRITES; i++)
        for (int s = 0; s < all->count; s++) {
            const Session *o = &all->list[s];
            if (o->addr != p->erpt.addr && overlaps(&p->writes[i], o->addr, SESSION_SIZE)) return true;
            if (o->addr != p->folder.addr &&
                overlaps(&p->writes[i], o->filesystem - CONTROL_SIZE, CONTROL_SIZE + SUBDIRECTORY_SIZE))
                return true;
        }
    return false;
}

const char *planErpt(Plan *out, const Memory *m, const Sessions *before, const Sessions *after, uint64_t own_session) {
    memset(out, 0, sizeof *out);
    out->base = m->base;
    const char *why;
    if ((why = findSd(&out->sd, m, after, own_session))) return why;
    if ((why = findErpt(&out->erpt, m, after))) return why;
    if ((why = findFolder(&out->folder, &out->path, m, before, after, out->sd))) return why;
    if (out->erpt.addr == out->folder.addr || out->erpt.addr == own_session || out->folder.addr == own_session)
        return "two of the sessions are the same";

    _Static_assert(sizeof ERPT_PATH <= PATH_SIZE, "the path has to fit in the Album path's buffer");
    strcpy(out->new_path, ERPT_PATH);

    // The folder needs the right path and its extra owner before erpt's session points to it. In this order, nothing
    // can be freed too early, even if only some of the writes happen.
    Write *w = &out->writes[WRITE_PATH];
    if (!addWrite(w, m, "the folder's path", out->path, PATH_SIZE)) return "the folder's path can't be written";
    memcpy(w->replacement, out->new_path, PATH_SIZE);

    // 0 means one owner, so this makes it two. The write covers the whole block, which is fine because nothing else
    // uses it.
    w = &out->writes[WRITE_OWNERS];
    if (!addWrite(w, m, "the folder's owners", out->folder.control, CONTROL_SIZE))
        return "the folder's owners can't be written";
    w->replacement[8] = 1;

    w = &out->writes[WRITE_SESSION];
    if (!addWrite(w, m, "erpt's session", out->erpt.addr, 0x20)) return "erpt's session can't be written";
    memcpy(w->replacement + 0x10, &out->folder.filesystem, 8);
    memcpy(w->replacement + 0x18, &out->folder.control, 8);

    return touchesOthers(out, after) ? "a write would touch something else" : NULL;
}

const char *planWrite(const Plan *p, int write, const FsAccess *fs, bool *wrote) {
    const Write *w = &p->writes[write];
    const bool replaced = fs->replace(fs->context, w);
    uint8_t now[WRITE_MAX];
    *wrote = true;
    if (!fs->read(fs->context, w->addr, now, w->size)) return "the write couldn't be read back";
    if (!memcmp(now, w->expected, w->size)) {
        *wrote = false;
        return "the write was refused";
    }
    if (memcmp(now, w->replacement, w->size)) return "the write read back differently";
    return replaced ? NULL : "the write reported an error, but it was made";
}

const char *planErptIdle(const Plan *p, const FsAccess *fs) {
    uint8_t now[SESSION_SIZE];
    if (!fs->read(fs->context, p->erpt.addr, now, sizeof now)) return "erpt's session can't be read";
    if (memcmp(now, p->writes[WRITE_SESSION].expected, p->writes[WRITE_SESSION].size))
        return "erpt's session changed";
    return half(now + 0x28) == 1 ? NULL : "erpt's session is in use";
}

static const Session *find(const Sessions *all, uint64_t addr) {
    for (int i = 0; i < all->count; i++)
        if (all->list[i].addr == addr) return &all->list[i];
    return NULL;
}

const char *planCheck(const Plan *p, const Memory *m, const Sessions *now, bool folder_closed) {
    static const Class *const classes[] = {&kOuter, &kInner, &kSubdirectory, &kSd};
    const Session *erpt = find(now, p->erpt.addr), *folder = find(now, p->folder.addr);
    if (!erpt) return "erpt's session is gone";
    if (erpt->filesystem != p->folder.filesystem || erpt->control != p->folder.control)
        return "erpt doesn't use the folder";
    uint64_t inner;
    if (!chain(m, erpt->filesystem, classes, 4, &inner) || inner != p->sd)
        return "erpt's session has unexpected classes";
    const uint8_t *path = at(m, p->path, PATH_SIZE);
    if (!path || memcmp(path, p->new_path, PATH_SIZE)) return "the folder's path changed";

    const bool open = folder && folder->filesystem == p->folder.filesystem;
    if (open == folder_closed) return open ? "the folder's session is still open" : "the folder's session is gone";
    const uint8_t *owners = at(m, p->folder.control, CONTROL_SIZE);
    if (!owners || word(owners + 8) != (folder_closed ? 0 : 1) || word(owners + 16))
        return "the folder has the wrong number of owners";
    int users = 0;
    for (int i = 0; i < now->count; i++) users += now->list[i].filesystem == p->folder.filesystem;
    if (users != (folder_closed ? 1 : 2)) return "another session uses the folder";

    const uint8_t *old = filesystem(m, p->erpt.filesystem, &kSaveOuter);
    if (!old || word(old + 8) || word(old + 16)) return "erpt's old filesystem was released";
    for (int i = 0; i < now->count; i++)
        if (now->list[i].filesystem == p->erpt.filesystem) return "a session still uses erpt's old filesystem";
    return NULL;
}

// Reads a session again and gets the control block it uses.
static const char *controlOf(uint64_t *control, const Plan *p, const Session *s, const FsAccess *fs) {
    uint8_t now[SESSION_SIZE];
    if (!fs->read(fs->context, s->addr, now, sizeof now)) return "a session can't be read";
    if (word(now) != p->base + SESSION_VTABLE || word(now + 8) != p->base + SESSION_INTERFACE_VTABLE ||
        !live(half(now + 0x28)))
        return "a session was closed or replaced";
    *control = word(now + 0x18);
    if (word(now + 0x10) != *control + CONTROL_SIZE) return "a session's pointers don't match";
    return *control == p->folder.control || *control == p->erpt.control ? NULL : "a session uses an unknown filesystem";
}

const char *planMakeSafe(const Plan *p, const Sessions *now, bool folder_open, const FsAccess *fs) {
    const Session *open[2] = {&p->erpt, &p->folder};
    const int count = folder_open ? 2 : 1;
    uint64_t used[2];
    const char *why;
    for (int i = 0; i < count; i++)
        if ((why = controlOf(&used[i], p, open[i], fs))) return why;

    for (int i = 0; i < count; i++) {
        if (i && used[i] == used[0]) continue;
        uint64_t users = 0;
        for (int s = 0; s < count; s++) users += used[s] == used[i];
        for (int s = 0; s < now->count; s++)
            users += now->list[s].control == used[i] && now->list[s].addr != p->folder.addr &&
                     now->list[s].addr != p->erpt.addr;

        const Class *class = used[i] == p->erpt.control ? &kSaveOuter : &kOuter;
        uint8_t block[CONTROL_SIZE + 8];
        if (!fs->read(fs->context, used[i], block, sizeof block)) return "a filesystem's owners can't be read";
        if (word(block) != p->base + class->control || word(block + CONTROL_SIZE) != p->base + class->object)
            return "a filesystem in use was freed";
        const uint64_t owners = word(block + 8);
        if (owners > INT64_MAX) return "a filesystem in use was freed";
        if (owners + 1 >= users) continue;

        Write w = {.what = "more owners", .addr = used[i] + 8, .size = 8};
        const uint64_t needed = users - 1;
        uint64_t after;
        memcpy(w.expected, &owners, 8);
        memcpy(w.replacement, &needed, 8);
        fs->replace(fs->context, &w);
        if (!fs->read(fs->context, w.addr, &after, 8) || after != needed)
            return "a filesystem's owners can't be raised";
    }
    return NULL;
}
