#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PAPERS3_BAND_NONE = -1,
    PAPERS3_BAND_ORIENTATION_0 = 0,
    PAPERS3_BAND_ORIENTATION_4 = 4,
} papers3_band_direction_t;

// Set on the rendering task before the synchronous epdiy screen update.
// Paired scans start adjacent bands together.
bool papers3_init_band_luts(void);
void papers3_free_band_luts(void);
const uint8_t* papers3_scan_lut(int band, const uint8_t* uniform_lut);
void papers3_set_band_scan(papers3_band_direction_t direction, bool paired);

#ifdef __cplusplus
}
#endif
