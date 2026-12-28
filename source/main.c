// Chlorinate is a kaiHEN plugin that saves crash reports to Chlorine's folder as they happen. It also keeps the
// console's error log on the SD card instead of the NAND.
#include <switch.h>
#include <kaihen/plugin.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "erpt.h"
#include "redirect.h"
#include "space.h"

#define LOG PLUGIN "/log.txt"
#define OLD_LOG PLUGIN "/log-old.txt"
#define MAX_LOG 0x20000
#define SETTLE 10000000000ULL  // The rest of kaiHEN can still be starting when the plugin does.
#define TRIES 3
#define STACK 0x20000

u32 __nx_applet_type = AppletType_None;
size_t __nx_heap_size = 0x200000;

void __appInit(void) {}
void __appExit(void) {}

// Opens the log for each line, because nothing else can read a file that's open for writing.
__attribute__((format(printf, 1, 2))) static void say(const char *format, ...) {
    static bool started;
    char line[256], now[24];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    u64 time = 0;
    if (R_SUCCEEDED(timeGetCurrentTime(TimeType_Default, &time))) fileTime(time, now);
    else snprintf(now, sizeof now, "?");
    FILE *f = fopen(LOG, "a");
    if (!f) return;
    if (!started) fputs("\n", f);
    started = true;
    fprintf(f, "%s  %s", now, line);
    fflush(f);
    fsync(fileno(f));  // The next step could take the console down.
    fclose(f);
}

static void trimLog(void) {
    struct stat st;
    mkdir(PLUGIN, 0777);
    if (stat(LOG, &st) || st.st_size <= MAX_LOG) return;
    remove(OLD_LOG);
    rename(LOG, OLD_LOG);
}

static void saveReport(const Report *report) {
    Crash c = {.time = report->time};
    for (int i = 0; i < TRIES; i++) {
        if (i) svcSleepThread(1000000000);
        if (!erptAttachments(&report->id, &c)) continue;
        if (!c.has_record || crashIsSaved(&c)) return;
        if (crashSave(&c, erptReadAttachment, say)) return;
    }
    // The next start tries again if erpt still has it.
    say("a report couldn't be checked or saved\n");
}

// Saves the crashes among the reports that are new since the last call.
static void saveNew(void) {
    static Reports before, now;
    if (!erptReports(&now)) return;
    for (u32 i = now.count; i--;) {
        bool known = false;
        for (u32 k = 0; k < before.count && !known; k++)
            known = !memcmp(&before.list[k].id, &now.list[i].id, sizeof(Id));
        if (!known) saveReport(&now.list[i]);
    }
    before = now;
}

static Result handle(u32 command, const void *in, size_t in_size, void *out, size_t *out_size, void *context) {
    (void)command, (void)in, (void)in_size, (void)out, (void)out_size, (void)context;
    return MAKERESULT(Module_Libnx, LibnxError_BadInput);
}

// Returns when HEN asks the plugin to exit.
static void run(Event *exit) {
    if (!erptOpen(say)) return;
    crashLoadSaved();
    saveNew();
    if (R_SUCCEEDED(eventWait(exit, SETTLE))) return;
    const Redirect redirect = redirectErpt(say);
    say(redirect == REDIRECT_ON    ? "the error log is on the SD card until the console restarts\n"
        : redirect == REDIRECT_OFF ? "the error log is staying on the NAND, but crashes still get saved\n"
                                   : "the redirect failed halfway, so Chlorinate runs until the console restarts\n");
    for (;;) {
        saveNew();
        if (redirect != REDIRECT_OFF) spaceCheck(say);
        s32 index = -1;
        const Result rc = waitMulti(&index, redirect == REDIRECT_OFF ? UINT64_MAX : SPACE_CHECK,
                                    waiterForEvent(erptEvent()), waiterForEvent(exit));
        if (R_VALUE(rc) == KERNELRESULT(TimedOut)) continue;
        if (R_FAILED(rc)) {
            say("waiting for erpt failed: %08X\n", rc);
            svcSleepThread(1000000000);
        } else if (index == 1 && redirect != REDIRECT_UNSAFE) {
            return;
        } else if (index == 1) {
            svcSleepThread(1000000000);
        }
    }
}

static int plugin(void *context) {
    (void)context;
    Handle ready = INVALID_HANDLE, control = INVALID_HANDLE, exit_handle = INVALID_HANDLE;
    Result rc = pluginRuntimeInitializeWithService(&ready, &control);
    if (R_FAILED(rc)) return rc;
    PluginService service = {0};
    rc = pluginServiceStart(&service, control, handle, NULL);
    if (R_SUCCEEDED(rc)) rc = pluginServiceAcceptExit(&service, &exit_handle);
    svcSignalEvent(ready);

    // Without the exit request, HEN could end the plugin in the middle of the switch.
    if (R_SUCCEEDED(rc) && R_SUCCEEDED(fsInitialize())) {
        if (R_SUCCEEDED(fsdevMountSdmc())) {
            timeInitialize();
            trimLog();
            say("Chlorinate " VERSION "\n");
            if (R_FAILED(rc = ncmInitialize())) say("ncm can't be opened, so games are named by ID: %08X\n", rc);
            Event exit;
            eventLoadRemote(&exit, exit_handle, false);  // The service closes the handle.
            run(&exit);
            say("stopped\n");
            erptClose();
            ncmExit();
            timeExit();
            fsdevUnmountAll();
        }
        fsExit();
    }
    if (service.started) pluginServiceStop(&service);
    pluginRuntimeExit();
    return 0;
}

// Reading a crash takes more than the 8 KB stack that a plugin starts with.
int main(void) {
    return pluginRunWithStack(plugin, NULL, STACK);
}
