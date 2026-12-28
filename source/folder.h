// Handles the files that erpt left in its folder on the SD card. erpt can't be using the folder: if it can't open a
// file because it's open here, it drops the report.
//
// The folder has the same files as erpt's save data. This is the journal's layout on 23.0.1:
//   u32 report count
//   0x70 bytes for each report, as in erpt:r's list
//   0x34 bytes
//   u32 attachment count
//   0x58 bytes for each attachment: its report's ID at 0, its own ID at 0x14, u32 flags at 0x28, u32 size at 0x30, and
//     its name at 0x38
//   0x40 bytes
#pragma once

#include "crash.h"

#ifndef FOLDER
#define FOLDER "sdmc:/kaihen/erpt"
#endif

// Saves the crashes that aren't saved yet, and returns false if one can't be. If the console went down before erpt
// wrote the journal, a crash isn't in it. It then gets its file's time, and no screenshot.
bool folderSaveCrashes(Log log);

// Deletes only erpt's files.
bool folderEmpty(Log log);
