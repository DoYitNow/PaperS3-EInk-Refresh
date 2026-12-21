#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "band_scan.h"
#include "output_lcd/render_lcd.h"

extern const uint8_t _binary_balanced_bin_start[];
extern const uint8_t _binary_history_bin_start[];
extern const uint8_t _binary_black_clean_bin_start[];
extern void papers3_lcd_do_update(RenderContext_t *ctx);

static const uint8_t *table;
static int phases, bands, descending, group;
static uint32_t rows[540][240];
static uint32_t scratch[256];

static uint8_t pulse(int phase, int transition) {
    int bit = 6 - 2 * (transition % 4);
    return (table[phase * 64 + transition / 4] >> bit) & 3;
}

static void build(uint8_t *out, const EpdWaveformPhases *wf, int phase) {
    assert(wf->luts == table);
    for (int i = 0; i < 256; ++i) out[i] = pulse(phase, i);
}

static void lookup(const uint32_t *line, uint8_t *out, const uint8_t *lut, uint32_t width) {
    assert(width && width <= 960 && width % 16 == 0);
    for (unsigned i = 0; i < width / 4; ++i) out[i] = lut[((const uint8_t *)line)[i]];
}

void lcd_do_update(RenderContext_t *ctx) {
    const EpdWaveformPhases wf = {table};
    const int scans = bands ? phases + 12 / group - 1 : phases;
    assert(ctx->cycle_frames == scans);
    for (int scan = 0; scan < scans; ++scan) {
        ctx->lut_build_func((uint8_t *)scratch, &wf, scan);
        for (int y = 0; y < 540; ++y) {
            int order = descending ? 11 - y / 45 : y / 45;
            int phase = bands ? scan - order / group : scan;
            if (bands && phase >= phases - 1) phase = -1;
            if (scan == scans - 1) phase = phases - 1;
            uint8_t out[240];
            ctx->lut_lookup_func(rows[y], out, (const uint8_t *)scratch, 960);
            const uint8_t *actual = papers3_scan_lut(y / 45, (const uint8_t *)scratch);
            if (phase < 0) assert(actual == NULL);
            else for (int t = 0; t < 256; ++t) assert(actual[t] == pulse(phase, t));
            for (int x = 0; x < 240; ++x) {
                int transition = (x + y) & 255;
                assert(out[x] == (phase < 0 ? 0 : pulse(phase, transition)));
            }
        }
    }
}

int main(void) {
    for (int y = 0; y < 540; ++y)
        for (int x = 0; x < 240; ++x) ((uint8_t *)rows[y])[x] = (x + y) & 255;
    assert(papers3_init_band_luts());
    for (int scenario = 0; scenario < 7; ++scenario) {
        bands = scenario < 4;
        descending = scenario & 1;
        group = (scenario & 2) ? 2 : 1;
        phases = scenario == 6 ? 44 : 38;
        table = scenario == 6 ? _binary_history_bin_start :
                scenario == 5 ? _binary_black_clean_bin_start : _binary_balanced_bin_start;
        papers3_set_band_scan(bands ? (descending ? PAPERS3_BAND_ORIENTATION_4 : PAPERS3_BAND_ORIENTATION_0)
                                    : PAPERS3_BAND_NONE, group == 2);
        RenderContext_t ctx = {.mode=MODE_GL16 | MODE_PACKING_1PPB_DIFFERENCE, .cycle_frames=phases,
            .area={0,0,960,540}, .display_width=960, .display_height=540, .data_ptr=(uint8_t *)rows,
            .lut_build_func=build, .lut_lookup_func=lookup};
        papers3_lcd_do_update(&ctx);
        assert(ctx.cycle_frames == phases && ctx.lut_build_func == build && ctx.lut_lookup_func == lookup);
    }
    papers3_free_band_luts();
    puts("PASS: embedded 38/44-phase tables and both directions of 43/49-scan band scheduling");
}
