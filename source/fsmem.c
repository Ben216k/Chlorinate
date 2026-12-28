#include <switch.h>
#include <kaihen.h>
#include <kaihen/patch.h>

#include <string.h>

#include "fsmem.h"

#define CHUNK 0x10000
#define SEARCH_SIZE 0x2000000  // FS's writable data is within this distance of its text.

static FsmemLog say;
static Service g_patch;
static Handle g_fs = INVALID_HANDLE;
static Memory g_memory;
static u8 *g_data;
static u64 g_capacity;
static u64 g_unread;
static bool g_other;

extern size_t __nx_heap_size;

// The copy is about 16 MB and is only needed during the switch. So it gets memory past the end of the heap, which
// malloc can't give back but this can.
static bool reserve(u64 size) {
    void *heap;
    size = (size + 0x1FFFFF) & ~0x1FFFFFULL;
    if (size == g_capacity) return true;
    Result rc = svcSetHeapSize(&heap, __nx_heap_size + size);
    if (R_FAILED(rc)) {
        say("there's no memory for a copy of FS's data: %08X\n", rc);
        return false;
    }
    g_data = size ? (u8 *)heap + __nx_heap_size : NULL;
    g_capacity = size;
    return true;
}

static bool query(u64 address, MemoryInfo *info) {
    *info = (MemoryInfo){0};
    Result rc = ouncehenQueryFsMemory(&g_patch, g_fs, address, info);
    if (R_SUCCEEDED(rc) && info->size && info->addr + info->size > address) return true;
    say("FS's memory at %016lx can't be queried: %08X\n", address, rc);
    return false;
}

static bool connect(void) {
    Service ro = {0}, hen = {0};
    HenStatus status = {0};
    Result rc = smGetService(&ro, "ldr:ro");
    if (R_SUCCEEDED(rc)) rc = kaihenAttachProcess(&ro);
    if (R_SUCCEEDED(rc)) rc = kaihenOpenHomebrewSession(&ro, &hen);
    serviceClose(&ro);
    if (R_FAILED(rc)) {
        say("HEN can't be reached: %08X\n", rc);
        return false;
    }
    bool ok = false;
    rc = henGetStatus(&hen, &status);
    if (R_FAILED(rc) || status.protocol_version < 14)
        say("HEN returned %08X and has protocol %u, but 14 or newer is needed\n", rc, status.protocol_version);
    else if (R_FAILED(rc = henGetFilesystemProcess(&hen, &g_fs)))
        say("HEN didn't give access to FS: %08X\n", rc);
    else if (R_FAILED(rc = ouncehenOpenCodePatchService(&g_patch)))
        say("ro:dmnt can't be opened: %08X\n", rc);
    else
        ok = true;
    serviceClose(&hen);
    return ok;
}

static bool findText(void) {
    u64 base = 0;
    for (u64 address = 0; address < 1ULL << 39;) {
        MemoryInfo info;
        if (!query(address, &info)) return false;
        if (info.type == MemType_CodeStatic) {
            // LayeredFS makes the last page of the text readable, so the text can be two regions.
            if (info.perm & Perm_X) {
                if (!base) base = info.addr;
            } else if (base) {
                g_memory.base = base;
                if (info.addr - base == TEXT_SIZE) return true;
                g_other = true;
                if (info.addr - base == TEXT_SIZE_NO_EXFAT)
                    say("this firmware has no exFAT driver, so the error log can't be redirected\n");
                else
                    say("FS's code is %lx bytes instead of %x, so this firmware isn't supported\n",
                        info.addr - base, TEXT_SIZE);
                return false;
            }
        }
        address = info.addr + info.size;
    }
    say("FS's code wasn't found\n");
    return false;
}

static bool checkCode(void) {
    static u8 code[CODE_SIZE];
    u32 used = 0;
    for (int i = 0; i < CODE_SPANS; i++) {
        const u32 size = kCode[i].end - kCode[i].start;
        if (used + size > sizeof code) return false;
        Result rc = ouncehenReadFsCode(&g_patch, g_fs, g_memory.base + kCode[i].start, code + used, size);
        if (R_FAILED(rc)) {
            say("FS's code at %x can't be read: %08X\n", kCode[i].start, rc);
            return false;
        }
        used += size;
    }
    codeMask(code);
    u8 hash[SHA256_HASH_SIZE];
    sha256CalculateHash(hash, code, used);
    if (used == sizeof code && !memcmp(hash, kCodeHash, sizeof hash)) return true;
    say("FS's code isn't the code that Chlorinate knows\n");
    return false;
}

bool fsmemOpen(FsmemLog log) {
    say = log;
    return connect() && findText() && checkCode();
}

void fsmemClose(void) {
    reserve(0);
    if (serviceIsActive(&g_patch)) serviceClose(&g_patch);
    if (g_fs != INVALID_HANDLE) svcCloseHandle(g_fs);
    g_fs = INVALID_HANDLE;
}

const Memory *fsmemRead(void) {
    u64 used = 0;
    g_memory.count = 0;
    g_unread = 0;
    for (u64 address = g_memory.base; address < g_memory.base + SEARCH_SIZE;) {
        MemoryInfo info;
        if (!query(address, &info)) return NULL;
        address = info.addr + info.size;
        if (info.type != MemType_CodeMutable || info.perm != Perm_Rw) continue;
        if (info.attr) {  // Another process is using it through IPC, and RO refuses to read it.
            g_unread += info.size;
            continue;
        }
        if (g_memory.count == MAX_REGIONS) {
            say("FS's data has more than %d regions\n", MAX_REGIONS);
            return NULL;
        }
        g_memory.regions[g_memory.count++] = (Region){.addr = info.addr, .size = info.size};
        used += info.size;
    }
    if (!g_memory.count || !reserve(used)) return NULL;
    u8 *data = g_data;
    for (int i = 0; i < g_memory.count; i++) {
        Region *r = &g_memory.regions[i];
        r->data = data;
        for (u64 at = 0; at < r->size; at += CHUNK) {
            const u64 left = r->size - at, want = left < CHUNK ? left : CHUNK;
            // Data that can't be read stays zero, and none of the checks accept that.
            if (R_FAILED(ouncehenReadFsCode(&g_patch, g_fs, r->addr + at, data + at, want))) {
                memset(data + at, 0, want);
                g_unread += want;
            }
        }
        data += r->size;
    }
    return &g_memory;
}

static bool replace(void *context, const Write *w) {
    (void)context;
    Result rc = ouncehenReplaceFsMutable(&g_patch, g_fs, w->addr, w->expected, w->replacement, w->size);
    if (R_FAILED(rc)) say("FS's memory at %016lx can't be written: %08X\n", w->addr, rc);
    return R_SUCCEEDED(rc);
}

static bool readAt(void *context, u64 addr, void *out, u32 size) {
    (void)context;
    Result rc = ouncehenReadFsCode(&g_patch, g_fs, addr, out, size);
    if (R_FAILED(rc)) say("FS's memory at %016lx can't be read: %08X\n", addr, rc);
    return R_SUCCEEDED(rc);
}

const FsAccess *fsmemAccess(void) {
    static const FsAccess access = {replace, readAt, NULL};
    return &access;
}

bool fsmemIsOther(void) {
    return g_other;
}

u64 fsmemUnread(void) {
    return g_unread;
}
