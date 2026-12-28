// Keeps room for erpt on the SD card. erpt crashes when it can't write, and only a restart puts it back on the NAND. So
// a placeholder file takes up some space, and gets deleted when the card is almost full.
#pragma once

#include "crash.h"

#define SPACE_CHECK 30000000000ULL  // between checks, in nanoseconds

// Checks if there's enough free space to send erpt to the SD card.
bool spaceIsEnough(Log log);

// Makes the placeholder if there's enough space.
void spaceHold(Log log);

// Deletes the placeholder if the card is almost full.
void spaceCheck(Log log);
