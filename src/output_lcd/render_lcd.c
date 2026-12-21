#include <stdint.h>
#include <string.h>

#include "../output_common/render_method.h"

#ifdef RENDER_METHOD_LCD

#include <esp_log.h>
#include <esp_timer.h>
#include "../papers3_timing.h"
#include "../band_scan.h"
#include "../papers3_binary.h"

#include "../epd_internals.h"
#include "../output_common/line_queue.h"
#include "../output_common/lut.h"
#include "../output_common/render_context.h"
#include "epd_board.h"
#include "epdiy.h"
#include "lcd_driver.h"
#include "render_lcd.h"

// declare vector optimized line mask application.
void epd_apply_line_mask_VE(uint8_t* line, const uint8_t* mask, int mask_len);

static uint32_t scan_started;
static volatile uint32_t scan_finished;

static bool IRAM_ATTR handle_lcd_frame_done(void* payload) {
    RenderContext_t* ctx = payload;
    scan_finished = (uint32_t)esp_timer_get_time();
    BaseType_t awoken = pdFALSE;
    xSemaphoreGiveFromISR(ctx->frame_done, &awoken);
    return awoken == pdTRUE;
}

static bool start_scan(RenderContext_t* ctx, int slot) {
    epd_lcd_frame_done_cb(handle_lcd_frame_done, ctx);
    scan_started = (uint32_t)esp_timer_get_time();
    if (epd_lcd_start_frame(slot)) {
        if (!papers3_timing.phases) papers3_timing.firstScanAtUs = scan_started;
        return true;
    }
    epd_lcd_frame_done_cb(NULL, NULL);
    epd_lcd_stop_frame();
    ctx->error = EPD_DRAW_SCAN_FAILED;
    return false;
}

static bool join_scan(RenderContext_t* ctx, int phase) {
    const uint32_t wait_start = (uint32_t)esp_timer_get_time();
    bool done = xSemaphoreTake(ctx->frame_done, pdMS_TO_TICKS(200)) == pdTRUE;
    epd_lcd_frame_done_cb(NULL, NULL);
    epd_lcd_stop_frame();
    papers3_timing.waitUs += (uint32_t)esp_timer_get_time() - wait_start;
    if (done) {
        papers3_timing.scanUs += scan_finished - scan_started;
        ++papers3_timing.phases;
    } else {
        ctx->error = EPD_DRAW_SCAN_FAILED;
        ESP_LOGE("epd_lcd", "scan transfer failed at phase %d", phase);
        xSemaphoreTake(ctx->frame_done, 0);
    }
    return done;
}

extern const uint8_t _binary_black_clean_bin_start[];

static uint8_t* binary_row_flags(RenderContext_t* ctx) {
    return ctx->binary_groups + (ctx->display_width / 4) * ctx->display_height;
}

enum { ROW_UNCLASSIFIED, ROW_BINARY, ROW_GRAYSCALE };

static bool can_encode_binary_rows(RenderContext_t* ctx, int stride, int min_y, int max_y) {
    return ctx->binary_groups && ctx->display_width == 960 && ctx->display_height == 540 &&
        stride == 960 && min_y == 0 && max_y == 540 && ctx->area.y == 0 &&
        ctx->conversion_lut_size == 1024 &&
        (ctx->mode == (MODE_GL16 | MODE_PACKING_1PPB_DIFFERENCE) ||
         ctx->mode == (MODE_GC16 | MODE_PACKING_1PPB_DIFFERENCE));
}

__attribute__((optimize("O3"))) static bool encode_binary_row(
    const uint8_t* src, uint8_t* dst, int bytes, const uint8_t* classes, uint8_t white_code) {
    if (white_code == 0xff && !((uintptr_t)src & 3)) {
        const uint32_t* words = __builtin_assume_aligned(src, 4);
        for (int j = 0; j < bytes; ++j) {
            if (!papers3_binary_encode_word(words[j], dst + j)) return false;
        }
    } else {
        for (int j = 0; j < bytes; ++j) {
            if (!papers3_binary_encode(src + 4 * j, classes, dst + j)) return false;
        }
    }
    return true;
}

__attribute__((optimize("O3"))) static void render_binary_row(
    const uint8_t* src, uint8_t* scratch, const uint8_t* table, int bytes) {
    // One aligned word load and store per four panel bytes.
    const uint32_t* packed = (const uint32_t*)src;
    uint32_t* dst = (uint32_t*)scratch;
    for (int j = 0; j < bytes / 4; ++j) {
        uint32_t groups = packed[j];
        dst[j] = table[groups & 255] | ((uint32_t)table[(groups >> 8) & 255] << 8)
               | ((uint32_t)table[(groups >> 16) & 255] << 16) | ((uint32_t)table[groups >> 24] << 24);
    }
}

void lcd_do_update(RenderContext_t* ctx) {
    int min_y, max_y, stride, packing;
    const uint8_t* first;
    get_buffer_params(ctx, &stride, &first, &min_y, &max_y, &packing);
    if (ctx->error) return;
    const int bytes = ctx->display_width / 4;
    uint32_t plan_start = (uint32_t)esp_timer_get_time();
    uint8_t white_code = 0xff;
    bool binary = can_encode_binary_rows(ctx, stride, min_y, max_y);
    uint8_t* binary_flags = binary ? binary_row_flags(ctx) : NULL;
    uint8_t classes[256];
    if (binary) {
        const EpdWaveformPhases* wf = ctx->waveform->mode_data[ctx->waveform_index]->range_data[ctx->waveform_range];
        white_code = wf->luts == _binary_black_clean_bin_start ? 0xfe : 0xff;
        papers3_binary_classes(classes, white_code);
        memset(binary_flags, ROW_UNCLASSIFIED, ctx->display_height);
        papers3_timing.totalRows += ctx->display_height;
    }
    // Each slot's previous key is valid only within this target frame: the
    // source pixels, dirty lines and column mask are identical across phases.
    uint16_t previous_keys[2][12];
    memset(previous_keys, 0xff, sizeof(previous_keys));
    uint8_t table[256];
    int table_key = -1;
    papers3_timing.prepareUs += (uint32_t)esp_timer_get_time() - plan_start;
    bool in_flight = false;
    epd_set_mode(1);
    for (int phase = 0; phase < ctx->cycle_frames; ++phase) {
        const uint32_t prepare_start = (uint32_t)esp_timer_get_time();
        const int slot = phase & 1;
        prepare_context_for_next_frame(ctx);
        // Render first, then scan at the original panel clock. No row is
        // published to GDMA while its waveform or column mask is incomplete.
        int key = 0;
        bool reuse = false;
        bool inactive_band = false;
        for (int row = 0; row < ctx->lines_total; ++row) {
            if (binary && row < ctx->display_height && row % 45 == 0) {
                int band = row / 45;
                const uint8_t* lut = papers3_scan_lut(band, ctx->conversion_lut);
                inactive_band = lut == NULL;
                key = papers3_binary_drive_key(lut, white_code);
                // Inactive bands are neutral for gray pixels too. Distinguish
                // them from active LUTs with a zero *binary* drive key.
                uint16_t slot_key = inactive_band ? 256 : key;
                reuse = previous_keys[slot][band] == slot_key;
                previous_keys[slot][band] = slot_key;
                if (!reuse && key && key != table_key) {
                    papers3_binary_build_lut(table, key);
                    table_key = key;
                }
            }
            uint8_t* out = epd_lcd_scan_row(slot, row);
            if (row < min_y || row >= max_y || (ctx->drawn_lines && !ctx->drawn_lines[row - ctx->area.y])) {
                if (phase < 2) memset(out, 0, bytes);
                continue;
            }
            // Paired bands become active over the first six scans. Until a
            // band has a waveform every transition, including gray, is neutral.
            if (inactive_band) {
                if (!reuse) memset(out, 0, bytes);
                continue;
            }
            const uint8_t* line = first + (row - min_y) * stride;
            if (binary && binary_flags[row] == ROW_UNCLASSIFIED) {
                bool packed = encode_binary_row(line, ctx->binary_groups + row * bytes,
                                                bytes, classes, white_code);
                binary_flags[row] = packed ? ROW_BINARY : ROW_GRAYSCALE;
                papers3_timing.binaryRows += packed;
            }
            if (binary && binary_flags[row] == ROW_BINARY) {
                // Same key in the same slot means the exact physical bytes,
                // including column masking, are already resident there.
                if (reuse) continue;
                if (!key) { memset(out, 0, bytes); continue; }
                render_binary_row(ctx->binary_groups + row * bytes, ctx->scan_line, table, bytes);
                epd_apply_line_mask_VE(ctx->scan_line, ctx->line_mask, bytes);
                memcpy(out, ctx->scan_line, bytes);
            } else {
                // The vector path requires aligned output; physical rows
                // include one LCD dummy byte and therefore are unaligned.
                ctx->lut_lookup_func((const uint32_t*)line, ctx->scan_line, ctx->conversion_lut,
                                     ctx->display_width);
                epd_apply_line_mask_VE(ctx->scan_line, ctx->line_mask, bytes);
                memcpy(out, ctx->scan_line, bytes);
            }
        }
        const bool prepared = epd_lcd_flush_frame(slot);
        papers3_timing.prepareUs += (uint32_t)esp_timer_get_time() - prepare_start;
        // The current slot is CPU-owned. Only the previous slot can be in
        // flight; drain it even if preparing the next slot failed.
        if (in_flight) {
            in_flight = false;
            if (!join_scan(ctx, phase - 1)) break;
        }
        if (!prepared) { ctx->error = EPD_DRAW_SCAN_FAILED; break; }
        if (!start_scan(ctx, slot)) break;
        in_flight = true;
        ++ctx->current_frame;
    }
    if (in_flight) join_scan(ctx, ctx->current_frame - 1);
    epd_set_mode(0);
}

/**
 * Populate the line mask for use in epd_push_pixels.
 */
static void push_pixels_populate_line(RenderContext_t* ctx, int color) {
    // Select fill pattern by draw color
    int fill_byte = 0;
    switch (color) {
        case 0:
            fill_byte = DARK_BYTE;
            break;
        case 1:
            fill_byte = CLEAR_BYTE;
            break;
        default:
            fill_byte = 0x00;
    }

    // Compute a line mask based on the drawn area
    uint8_t* dirtyness = malloc(ctx->display_width / 2);
    assert(dirtyness != NULL);

    memset(dirtyness, 0, ctx->display_width / 2);

    for (int i = 0; i < ctx->display_width; i++) {
        if ((i >= ctx->area.x) && (i < ctx->area.x + ctx->area.width)) {
            dirtyness[i / 2] |= i % 2 ? 0xF0 : 0x0F;
        }
    }
    epd_populate_line_mask(ctx->line_mask, dirtyness, ctx->display_width / 4);

    // mask the line pattern with the populated mask
    memset(ctx->static_line_buffer, fill_byte, ctx->display_width / 4);
    epd_apply_line_mask(ctx->static_line_buffer, ctx->line_mask, ctx->display_width / 4);

    free(dirtyness);
}

void epd_push_pixels_lcd(RenderContext_t* ctx, short time, int color) {
    ctx->current_frame = 0;
    ctx->lines_total = ctx->display_height;
    ctx->lines_consumed = 0;
    ctx->static_line_buffer = malloc(ctx->display_width / 4);
    assert(ctx->static_line_buffer != NULL);

    push_pixels_populate_line(ctx, color);
    for (int row = 0; row < ((ctx->display_height + 7) & ~7); ++row) {
        uint8_t* out = epd_lcd_scan_row(0, row);
        if (row >= ctx->area.y && row < ctx->area.y + ctx->area.height) {
            memcpy(out, ctx->static_line_buffer, ctx->display_width / 4);
        } else {
            memset(out, 0, ctx->display_width / 4);
        }
    }
    epd_set_mode(1);
    if (epd_lcd_flush_frame(0) && start_scan(ctx, 0)) join_scan(ctx, 0);
    epd_set_mode(0);

    free(ctx->static_line_buffer);
    ctx->static_line_buffer = NULL;
}

#endif
