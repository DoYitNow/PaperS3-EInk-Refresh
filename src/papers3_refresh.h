#pragma once

#include <stdint.h>
#include "papers3_timing.h"

namespace papers3 {
using Timing = Papers3Timing;
Timing lastTiming();
// Banded modes sweep in increasing or decreasing native panel row order.
enum class Update { normal, bandsAscending, bandsDescending, clean, typing };
// Staggered starts the 12 bands one scan apart (49 scans). Paired starts
// adjacent bands together (43 scans) with the same per-pixel waveform.
enum class BandTiming { staggered, paired };

// Initialize once. Draw into the returned epdiy packed 4-bit grayscale framebuffer.
uint8_t *initDisplay();
// Call synchronously on the same task after drawing a complete target frame.
// A failed transfer schedules recovery for the next call.
// An optional complete, 16-byte aligned native target is borrowed only until
// this call returns. initDisplay's drawing buffer remains owned by the driver.
bool refresh(Update update = Update::normal, BandTiming timing = BandTiming::staggered,
             uint8_t* nativeTarget = nullptr);
// Match Yitwring's page direction for a native LGFX rotation in [0, 7].
inline Update pageTurn(bool forward, unsigned rotation) {
    const bool ascending = rotation == 0 || rotation == 3 || rotation == 6 || rotation == 7;
    return forward == ascending ? Update::bandsAscending : Update::bandsDescending;
}
// Release the display rails while idle. refresh() powers them up on demand.
void releasePower();
void endDisplay();
}
