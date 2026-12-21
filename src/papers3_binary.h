#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

static inline void papers3_binary_classes(uint8_t classes[256], uint8_t white_code) {
    memset(classes, 0xff, 256);
    classes[0x00] = 0;
    classes[0x0f] = 1;
    classes[0xf0] = 2;
    classes[white_code] = 3;
}

static inline bool papers3_binary_encode(const uint8_t src[4], const uint8_t classes[256], uint8_t *group) {
    const uint8_t a = classes[src[0]], b = classes[src[1]];
    const uint8_t c = classes[src[2]], d = classes[src[3]];
    if ((a | b | c | d) > 3) return false;
    *group = a | (b << 2) | (c << 4) | (d << 6);
    return true;
}

// A normal black/white transition has four identical bits in each nibble.
// Gather the low bit of each nibble into two bits per pixel. The panel and
// its difference words are both little-endian.
static inline bool papers3_binary_encode_word(uint32_t pixels, uint8_t *group) {
    if ((pixels ^ (pixels >> 1)) & 0x77777777u) return false;
    uint32_t pairs = (pixels & 0x01010101u) | ((pixels >> 3) & 0x02020202u);
    *group = (uint8_t)((pairs * 0x01041040u) >> 24);
    return true;
}

// Four native 2-bit drive values uniquely determine the output for any
// group of four binary transitions. A null band LUT drives all pins neutral.
static inline uint8_t papers3_binary_drive_key(const uint8_t* lut, uint8_t white_code) {
    if (!lut) return 0;
    const uint32_t* drives = (const uint32_t*)lut;
    return drives[0x00] | (drives[0x0f] << 2) | (drives[0xf0] << 4) | (drives[white_code] << 6);
}

static inline void papers3_binary_build_lut(uint8_t* table, uint8_t key) {
    uint8_t pair[16];
    for (int i = 0; i < 16; ++i) {
        uint8_t left = (key >> (2 * (i & 3))) & 3;
        uint8_t right = (key >> (2 * (i >> 2))) & 3;
        pair[i] = left | (right << 2);
    }
    for (int high = 0; high < 16; ++high)
        for (int low = 0; low < 16; ++low)
            table[(high << 4) | low] = (pair[high] << 4) | pair[low];
}
