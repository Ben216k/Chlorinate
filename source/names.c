#include "names.h"

#include <stdio.h>
#include <string.h>

void erptName(char out[NAME_SIZE], const uint8_t id[16], bool attachment) {
    if (attachment) {  // erpt does this at 0x15a28
        snprintf(out, NAME_SIZE,
                 "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x.att", id[0], id[1], id[2],
                 id[3], id[4], id[5], id[6], id[7], id[8], id[9], id[10], id[11], id[12], id[13], id[14], id[15]);
        return;
    }
    // erpt does this at 0x42ff0. The ID is little-endian numbers, and the last one has 48 bits.
    uint32_t low, node_low;
    uint16_t mid, high, node_high;
    memcpy(&low, id, 4);
    memcpy(&mid, id + 4, 2);
    memcpy(&high, id + 6, 2);
    memcpy(&node_low, id + 10, 4);
    memcpy(&node_high, id + 14, 2);
    snprintf(out, NAME_SIZE, "%08x-%04x-%04x-%02x%02x-%04x%08x", low, mid, high, id[8], id[9], node_high, node_low);
}
