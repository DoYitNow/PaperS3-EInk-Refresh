// Run from the repository root. No device, SDK or GPIO access.
#include <stdio.h>
#include "YitBestEPD.h"

static bool collect(void *user, int scan, int row, const uint8_t *drive, size_t bytes) {
    uint8_t (*trace)[43] = user;
    if (bytes != 1 || scan >= 43 || row >= 12) return false;
    trace[row][scan] = drive[0]; // copy before the reusable row buffer changes
    return true;
}

int main(void) {
    enum { phases = 38, bands = 12, group = 2 };
    uint8_t lut[phases * 64];
    FILE *file = fopen("waveforms/balanced.bin", "rb");
    if (!file || fread(lut, 1, sizeof lut, file) != sizeof lut) {
        fputs("Run from the repository root with waveforms/balanced.bin\n", stderr);
        return 1;
    }
    fclose(file);
    // Four pixels: white->black, white->white, black->white, black->black.
    uint8_t old[2*bands], next[2*bands], scratch[2+bands], trace[12][43];
    for (int y=0; y<bands; ++y) {
        old[2*y] = 0xff; old[2*y+1] = 0x00;
        next[2*y] = 0xf0; next[2*y+1] = 0x0f;
    }
    const YitFrame frame = {old, next, lut, sizeof lut, 4, bands, bands, group,
                            false, false, false};
    if (yit_stream(&frame, scratch, sizeof scratch, collect, trace) != YIT_SENT) return 1;
    const int scans = yit_scan_count(phases, bands, group);
    const YitDamage d = yit_damage(next, old, 2, bands);
    const int prefix = d.binary ? (int)yit_binary_prefix(lut, phases) : 0;
    printf("Page: %d phases, %d scans. Typing: %d scans.\n", phases, scans, phases - prefix);
    puts("White to black by band. Space = waiting, 0 = neutral, 1/2/3 = drive code.");
    for (int b = 0; b < bands; ++b) {
        printf("%2d |", b);
        for (int s = 0; s < scans; ++s) {
            int p = yit_band_phase(phases, bands, group, false, s, b);
            putchar(p < 0 ? ' ' : '0' + (trace[b][s] & 3));
        }
        puts("|");
    }
    return 0;
}
