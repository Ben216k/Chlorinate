#include "space.h"

#include <switch.h>

#include <string.h>

#define PLACEHOLDER "/kaihen/erpt-space.bin"
#define HELD (32LL << 20)
#define NEEDED (128LL << 20)
#define ALMOST_FULL (16LL << 20)

static bool g_held;

// FS reads FS_MAX_PATH bytes from every path.
static const char kPlaceholder[FS_MAX_PATH] = PLACEHOLDER;
static const char kRoot[FS_MAX_PATH] = "/";

static bool freeSpace(s64 *out, Log log) {
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    const Result rc = sd ? fsFsGetFreeSpace(sd, kRoot, out) : MAKERESULT(Module_Libnx, LibnxError_NotFound);
    if (R_FAILED(rc)) log("the SD card's free space can't be read: %08X\n", rc);
    return R_SUCCEEDED(rc);
}

static s64 placeholderSize(void) {
    FsFile f;
    s64 size = 0;
    if (R_FAILED(fsFsOpenFile(fsdevGetDeviceFileSystem("sdmc"), kPlaceholder, FsOpenMode_Read, &f))) return 0;
    if (R_FAILED(fsFileGetSize(&f, &size))) size = 0;
    fsFileClose(&f);
    return size;
}

bool spaceIsEnough(Log log) {
    s64 space;
    if (!freeSpace(&space, log)) return false;
    space += placeholderSize();
    log("%ld MB free on the SD card\n", space >> 20);
    if (space >= NEEDED) return true;
    log("the redirect needs %lld MB, because erpt crashes when the card is full\n", NEEDED >> 20);
    return false;
}

void spaceHold(Log log) {
    g_held = placeholderSize() == HELD;
    s64 space;
    if (g_held || !freeSpace(&space, log) || space < NEEDED) return;
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    fsFsDeleteFile(sd, kPlaceholder);  // It can be there with another size.
    const Result rc = fsFsCreateFile(sd, kPlaceholder, HELD, 0);
    g_held = R_SUCCEEDED(rc);
    if (g_held) log("reserved %lld MB for erpt\n", HELD >> 20);
    else log("space for erpt can't be reserved: %08X\n", rc);
}

void spaceCheck(Log log) {
    s64 space;
    if (!g_held || !freeSpace(&space, log) || space >= ALMOST_FULL) return;
    const Result rc = fsFsDeleteFile(fsdevGetDeviceFileSystem("sdmc"), kPlaceholder);
    if (R_FAILED(rc)) {
        log("the SD card is almost full, but the space reserved for erpt can't be freed: %08X\n", rc);
        return;
    }
    g_held = false;
    log("the SD card is almost full, so the %lld MB reserved for erpt was freed\n", HELD >> 20);
}
