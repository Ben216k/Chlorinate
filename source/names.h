// Names files the way erpt does.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define NAME_SIZE 41  // 36 characters, ".att" and a 0

// `id` is the first 16 bytes of the ID that erpt:r gives.
void erptName(char out[NAME_SIZE], const uint8_t id[16], bool attachment);
