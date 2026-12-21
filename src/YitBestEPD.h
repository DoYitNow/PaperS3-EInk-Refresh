/*
MIT License

Copyright (c) 2026 e7h4n
Copyright (c) 2026 DoYitNow and YitBestEPD contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// YitBestEPD portable core. SPDX-License-Identifier: MIT
// Standalone C99 / C++11. Drive code zero must mean neutral.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <limits.h>
#include <stdbool.h>
#include <string.h>

// Bands start in groups. Every band uses the final phase on the same scan.
// Return 0 for invalid geometry and -1 for a neutral (or invalid) phase.
static inline int yit_scan_count(int phases, int bands, int group) {
    if (phases < 1 || phases > 65535 || bands < 1 || bands > 65535 ||
        group < 1 || group > bands) return 0;
    const int delay = (bands - 1) / group;
    return phases > INT_MAX - delay ? 0 : phases + delay;
}

static inline int yit_band_phase(int phases, int bands, int group, bool reverse,
                                 int scan, int band) {
    const int count = yit_scan_count(phases, bands, group);
    if (scan < 0 || scan >= count || band < 0 || band >= bands) return -1;
    if (scan == count - 1) return phases - 1;
    const int order = reverse ? bands - 1 - band : band;
    const int phase = scan - order / group;
    return phase >= 0 && phase < phases - 1 ? phase : -1;
}

// One 64-byte phase. The target selects a row, source selects a column.
// Both arguments are 4-bit gray values. Four codes per byte, MSB first.
static inline uint8_t yit_pulse(const uint8_t *phase, uint8_t from, uint8_t to) {
    return (phase[4u * to + from / 4] >> (6 - 2 * (from % 4))) & 3;
}

static inline uint8_t yit_gray(const uint8_t *row, size_t x) {
    return (row[x / 2] >> (4 * (x & 1))) & 15;
}

// Portable reference renderer. Rows are packed low-nibble first.
// Supply ceil(width/4) output bytes, disjoint from inputs. A null phase
// floats a whole row. Optional mask has two bits per pixel (3 = enable).
static inline void yit_render_row(uint8_t *out, const uint8_t *before,
                                  const uint8_t *after, size_t width,
                                  const uint8_t *phase, const uint8_t *mask,
                                  bool typing) {
    const size_t bytes = width / 4 + (width % 4 != 0);
    memset(out, 0, bytes);
    if (!phase) return;
    for (size_t x = 0; x < width; ++x) {
        const uint8_t a = yit_gray(before, x), b = yit_gray(after, x);
        if (typing && a == b) continue;
        out[x / 4] |= (uint8_t)(yit_pulse(phase, a, b) << (2 * (x % 4)));
    }
    if (mask) for (size_t i = 0; i < bytes; ++i) out[i] &= mask[i];
}

// Only suitable for a panel profile that permits neutral leading scans
// to be omitted. Unchanged shades are always floated in typing mode.
static inline size_t yit_binary_prefix(const uint8_t *table, size_t phases) {
    size_t n = 0;
    while (n < phases && !yit_pulse(table + n * 64, 0, 15) &&
           !yit_pulse(table + n * 64, 15, 0)) ++n;
    return n;
}

typedef struct {
    int firstRow; // inclusive, height if unchanged
    int endRow;   // exclusive
    bool binary;  // only changed pixels must be black/white transitions
} YitDamage;

// Tightly packed rows, even pixel width. For odd widths, keep the unused
// high nibble identical in both frames. Do not include changing padding.
static inline YitDamage yit_damage(const uint8_t *next, const uint8_t *previous,
                                   int rowBytes, int height) {
    YitDamage damage = {height, height, true};
    for (int row = 0; row < height; ++row, next += rowBytes, previous += rowBytes) {
        if (memcmp(next, previous, rowBytes) == 0) continue;
        if (damage.firstRow == height) damage.firstRow = row;
        damage.endRow = row + 1;
        if (!damage.binary) continue;
        for (int col = 0; col < rowBytes; ++col) {
            const unsigned a = next[col], b = previous[col], changes = a ^ b;
            const unsigned nonEndpoint = ((a ^ (a >> 1)) | (b ^ (b >> 1))) & 0x77;
            if (((changes & 0x0f) && (nonEndpoint & 0x07)) ||
                ((changes & 0xf0) && (nonEndpoint & 0x70))) {
                damage.binary = false;
                break;
            }
        }
    }
    return damage;
}

// Optional frame adapter for direct-drive panels with compatible packing.
// Frames have height * ceil(width/2) bytes. No allocation, no global state.
typedef struct {
    const uint8_t *before, *after, *table;
    size_t tableBytes;
    int width, height, bands, group;
    bool reverse, typing, allowPrefixTrim;
} YitFrame;

// Consume or copy the bytes before returning. The last row must complete
// the scan (or transfer ownership to a separate buffer) before reuse.
typedef bool (*YitWriteRow)(void *user, int scan, int row,
                            const uint8_t *drive, size_t bytes);
typedef enum { YIT_INVALID = -2, YIT_FAILED = -1, YIT_SKIPPED = 0, YIT_SENT = 1 } YitResult;

static inline YitResult yit_stream(const YitFrame *f, uint8_t *scratch, size_t capacity,
                                   YitWriteRow writeRow, void *user) {
    if (!f || !f->before || !f->after || !f->table || !writeRow || !scratch ||
        f->width <= 0 || f->height <= 0 || f->bands <= 0 || f->bands > f->height ||
        f->height % f->bands || f->tableBytes % 64 || f->tableBytes / 64 > INT_MAX)
        return YIT_INVALID;
    const int stride = f->width / 2 + f->width % 2;
    const size_t bytes = f->width / 4 + (f->width % 4 != 0);
    int phases = (int)(f->tableBytes / 64);
    if (!yit_scan_count(phases, f->bands, f->group) ||
        (size_t)f->height > SIZE_MAX / stride ||
        capacity < 2 * bytes || capacity - 2 * bytes < (size_t)f->height)
        return YIT_INVALID;

    const YitDamage d = yit_damage(f->after, f->before, stride, f->height);
    if (d.firstRow == d.endRow) return YIT_SKIPPED;
    const uint8_t *lut = f->table;
    if (f->typing && d.binary && f->allowPrefixTrim) {
        const size_t skip = yit_binary_prefix(lut, phases);
        if (skip == (size_t)phases) return YIT_INVALID;
        lut += 64 * skip;
        phases -= (int)skip;
    }

    // A pixel is enabled at the intersection of a dirty row and column.
    uint8_t *mask = scratch + bytes, *dirty = mask + bytes;
    memset(mask, 0, bytes + f->height);
    for (int y = d.firstRow; y < d.endRow; ++y) {
        const size_t offset = (size_t)y * stride;
        for (int x = 0; x < f->width; ++x) {
            if (yit_gray(f->before + offset, x) == yit_gray(f->after + offset, x)) continue;
            dirty[y] = 1;
            mask[x / 4] |= (uint8_t)(3 << (2 * (x % 4)));
        }
    }
    const int count = yit_scan_count(phases, f->bands, f->group);
    for (int s = 0; s < count; ++s) {
        for (int y = 0; y < f->height; ++y) {
            const int band = y / (f->height / f->bands);
            const int p = yit_band_phase(phases, f->bands, f->group, f->reverse, s, band);
            const size_t offset = (size_t)y * stride;
            const uint8_t *phase = dirty[y] && p >= 0 ? lut + (size_t)p * 64 : NULL;
            yit_render_row(scratch, f->before + offset, f->after + offset, f->width,
                           phase, mask, f->typing);
            if (!writeRow(user, s, y, scratch, bytes)) return YIT_FAILED;
        }
    }
    return YIT_SENT;
}

// Pass elapsed milliseconds since both input and rendering/editing stopped.
// The caller gates menus, composition, pending frames and display ownership.
static inline bool yit_clean_due(bool typing, uint32_t frames, uint32_t edits,
                                uint32_t editLimit, uint32_t idleMs,
                                uint32_t sinceCleanMs, uint32_t sinceRequestMs) {
    if (sinceRequestMs < 8000) return false;
    if (typing) return edits >= editLimit && idleMs >= 2500 && sinceCleanMs >= 60000;
    return frames >= 10 && idleMs >= 1800;
}
