// Sends erpt's files to a folder on the SD card until the console restarts, so the error log stays off the NAND.
//
// erpt keeps its reports in a system save on the NAND. This points erpt's session in FS at a folder on the SD card, so
// erpt's own reads, writes and commits go there. Nothing in erpt or in FS's code changes. There is no way back except a
// restart: erpt's list of reports would no longer match the files on the NAND.
#pragma once

#include "crash.h"

typedef enum {
    REDIRECT_OFF,
    REDIRECT_ON,      // This is also the result if erpt already used the SD card.
    REDIRECT_UNSAFE,  // Ending this process could free memory that FS still uses.
} Redirect;

// If erpt is on the NAND, this first saves the crashes that the last session left in the folder, and empties it. Call
// erptOpen before this. The process can end at any step of this without harm.
Redirect redirectErpt(Log log);
