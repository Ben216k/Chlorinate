// Reads erpt's reports. Only erptForgetShutdown changes anything.
#pragma once

#include <switch.h>

#include "crash.h"

#define MAX_REPORTS 50
#define MAX_ITEMS 600  // erpt keeps at most 50 reports and 500 attachments

typedef struct {
    Id id;
    s64 time;
} Report;

typedef struct {
    Report list[MAX_REPORTS];
    u32 count;
} Reports;

typedef struct {
    Id id;
    bool attachment;
} Item;

typedef struct {
    Item list[MAX_ITEMS];
    u32 count;
} Items;

bool erptOpen(Log log);
void erptClose(void);

// erpt signals this after it has written a report, its attachments and the journal.
Event *erptEvent(void);

// Lists the reports from newest to oldest.
bool erptReports(Reports *out);

// Passes each of the report's attachments to crashAttachment.
bool erptAttachments(const Id *report, Crash *crash);

// Lists every report and its attachments. Attachments that belong to no report aren't in erpt:r's lists.
bool erptItems(Items *out);

// Reads a whole report or attachment. The caller frees `data`, which is NULL if this fails.
Result erptRead(const Item *item, u8 **data, u64 *size);

// Does the same for an attachment, in the form that crashSave takes.
char *erptReadAttachment(const Id *id, size_t *length);

// Makes erpt delete its forced-shutdown file and commit, as it does when the console shuts down. If the file is still
// there at the next boot, erpt reports a forced shutdown. erpt returns 0 even if it couldn't delete the file.
Result erptForgetShutdown(void);
