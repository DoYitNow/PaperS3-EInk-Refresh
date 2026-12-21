#pragma once
#include <stdint.h>

typedef struct {
    uint32_t totalUs, diffUs, prepareUs, waitUs, scanUs, phases;
    uint32_t binaryRows, totalRows;
    uint32_t firstScanAtUs;
} Papers3Timing;

#ifdef __cplusplus
extern "C" {
#endif
// Written by the synchronous refresh task. ISR timestamps are published
// separately through the VSYNC semaphore.
extern Papers3Timing papers3_timing;
#ifdef __cplusplus
}
#endif
