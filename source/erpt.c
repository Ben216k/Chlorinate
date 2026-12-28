#include "erpt.h"

#include <stdlib.h>
#include <string.h>

// erpt on 23.0.1. In erpt:r, 0 makes a report object, 1 the manager and 2 an attachment object. The manager's command 2
// deletes every report, and nothing here sends it.
#define OPEN_REPORT 0
#define OPEN_MANAGER 1
#define OPEN_ATTACHMENT 2
#define MANAGER_LIST 0
#define MANAGER_EVENT 1
#define MANAGER_ATTACHMENTS 6
#define OBJECT_OPEN 0
#define OBJECT_READ 1
#define OBJECT_CLOSE 4
#define OBJECT_SIZE 5
// This one is in erpt:c and has no parameters. erpt handles it at 0x39170.
#define FORGET_SHUTDOWN 30

#define LIST_SIZE 0x15E8
#define INFO_SIZE 0x70
#define ENTRY_SIZE 0x3C
#define KIND_ANY 2
#define MAX_SIZE (4u << 20)

static Log say;
static Service g_manager;
static Event g_event;

static Result openService(Service *out, u32 command, Service *object) {
    Result rc = smGetService(out, "erpt:r");
    if (R_SUCCEEDED(rc)) rc = serviceDispatch(out, command, .out_num_objects = 1, .out_objects = object);
    return rc;
}

bool erptOpen(Log log) {
    say = log;
    Service erpt = {0};
    Result rc = openService(&erpt, OPEN_MANAGER, &g_manager);
    serviceClose(&erpt);
    Handle event = INVALID_HANDLE;
    if (R_SUCCEEDED(rc))
        rc = serviceDispatch(&g_manager, MANAGER_EVENT, .out_handle_attrs = {SfOutHandleAttr_HipcCopy},
                             .out_handles = &event);
    if (R_FAILED(rc)) {
        say("erpt:r can't be opened: %08X\n", rc);
        return false;
    }
    eventLoadRemote(&g_event, event, true);
    return true;
}

void erptClose(void) {
    if (eventActive(&g_event)) eventClose(&g_event);
    if (serviceIsActive(&g_manager)) serviceClose(&g_manager);
}

Event *erptEvent(void) {
    return &g_event;
}

bool erptReports(Reports *out) {
    static u8 list[LIST_SIZE];
    out->count = 0;
    const u32 kind = KIND_ANY;
    Result rc = serviceDispatchIn(&g_manager, MANAGER_LIST, kind,
                                  .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                  .buffers = {{list, sizeof list}});
    if (R_FAILED(rc)) {
        say("erpt's reports can't be listed: %08X\n", rc);
        return false;
    }
    u32 count;
    memcpy(&count, list, 4);
    if (count > MAX_REPORTS) {
        say("erpt lists %u reports, which is too many\n", count);
        return false;
    }
    for (u32 i = 0; i < count; i++) {
        const u8 *info = list + 8 + i * INFO_SIZE;
        memcpy(out->list[i].id.id, info + 4, sizeof(Id));
        memcpy(&out->list[i].time, info + 0x40, sizeof(s64));
    }
    out->count = count;
    return true;
}

// Points `entries` at a report's attachment list. The next call overwrites it.
static bool listAttachments(const Id *report, const u8 **entries, u32 *count) {
    static u8 list[0x1000];
    // Which of these buffer sizes erpt accepts depends on its version.
    static const u32 sizes[] = {0x58 * 8, sizeof list};
    Result rc = 0;
    for (size_t k = 0; k < sizeof sizes / sizeof *sizes; k++) {
        *count = 0;
        rc = serviceDispatchInOut(&g_manager, MANAGER_ATTACHMENTS, *report, *count,
                                  .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                  .buffers = {{list, sizes[k]}});
        if (R_FAILED(rc)) continue;
        *entries = list;
        if (*count <= sizes[k] / ENTRY_SIZE) return true;
        say("a report has %u attachments, which is too many\n", *count);
        return false;
    }
    say("a report's attachments can't be listed: %08X\n", rc);
    return false;
}

bool erptAttachments(const Id *report, Crash *crash) {
    const u8 *entries;
    u32 count;
    if (!listAttachments(report, &entries, &count)) return false;
    for (u32 i = 0; i < count; i++)
        crashAttachment(crash, entries + i * ENTRY_SIZE, (const char *)entries + i * ENTRY_SIZE + 0x1C);
    return true;
}

static bool add(Items *out, const u8 *id, bool attachment) {
    if (out->count == MAX_ITEMS) {
        say("erpt has more than %d reports and attachments\n", MAX_ITEMS);
        return false;
    }
    Item *item = &out->list[out->count++];
    memcpy(item->id.id, id, sizeof item->id.id);
    item->attachment = attachment;
    return true;
}

bool erptItems(Items *out) {
    static Reports reports;
    memset(out, 0, sizeof *out);
    if (!erptReports(&reports)) return false;
    for (u32 i = 0; i < reports.count; i++)
        if (!add(out, reports.list[i].id.id, false)) return false;
    for (u32 i = 0; i < reports.count; i++) {
        const u8 *entries;
        u32 count;
        if (!listAttachments(&reports.list[i].id, &entries, &count)) return false;
        for (u32 k = 0; k < count; k++)
            if (!add(out, entries + k * ENTRY_SIZE, true)) return false;
    }
    return true;
}

Result erptRead(const Item *item, u8 **data, u64 *size) {
    *data = NULL;
    *size = 0;
    Service erpt = {0}, object = {0};
    Result rc = openService(&erpt, item->attachment ? OPEN_ATTACHMENT : OPEN_REPORT, &object);
    serviceClose(&erpt);
    if (R_FAILED(rc)) return rc;
    rc = serviceDispatchIn(&object, OBJECT_OPEN, item->id);
    if (R_SUCCEEDED(rc)) {
        s64 total = 0;
        u64 have = 0;
        u8 *out = NULL;
        rc = serviceDispatchOut(&object, OBJECT_SIZE, total);
        if (R_SUCCEEDED(rc) && (total < 0 || total > MAX_SIZE || !(out = malloc(total + 1))))
            rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        while (R_SUCCEEDED(rc) && have < (u64)total) {
            u32 got = 0;
            rc = serviceDispatchOut(&object, OBJECT_READ, got,
                                    .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                    .buffers = {{out + have, (u64)total - have}});
            if (R_SUCCEEDED(rc) && !got) rc = MAKERESULT(Module_Libnx, LibnxError_IoError);
            have += got;
        }
        serviceDispatch(&object, OBJECT_CLOSE);
        if (R_SUCCEEDED(rc)) {
            out[have] = 0;
            *data = out;
            *size = have;
        } else {
            free(out);
        }
    }
    serviceClose(&object);
    return rc;
}

char *erptReadAttachment(const Id *id, size_t *length) {
    const Item item = {*id, true};
    u8 *data;
    u64 size;
    const Result rc = erptRead(&item, &data, &size);
    if (R_FAILED(rc)) say("an attachment can't be read: %08X\n", rc);
    *length = size;
    return (char *)data;
}

Result erptForgetShutdown(void) {
    Service context;
    Result rc = smGetService(&context, "erpt:c");
    if (R_FAILED(rc)) return rc;
    rc = serviceDispatch(&context, FORGET_SHUTDOWN);
    serviceClose(&context);
    return rc;
}
