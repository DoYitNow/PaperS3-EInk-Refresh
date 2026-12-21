#include "papers3_refresh.h"
#include "papers3_typing.h"
#include "band_scan.h"
#include "epdiy.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "driver/gpio.h"

Papers3Timing papers3_timing{};

namespace papers3 {
namespace {
constexpr int framebufferBytes = 960 * 540 / 2;
extern const uint8_t balanced[] asm("_binary_balanced_bin_start");
extern const uint8_t typingLut[] asm("_binary_typing_bin_start");
extern const uint8_t typingBinaryLut[] asm("_binary_typing_binary_bin_start");
extern const uint8_t blackClean[] asm("_binary_black_clean_bin_start");
extern const uint8_t history[] asm("_binary_history_bin_start");

struct TextWaveform {
    EpdWaveformPhases phases;
    const EpdWaveformPhases *range;
    EpdWaveformMode mode;
    const EpdWaveformMode *entry;
    EpdWaveformTempInterval temperatures{0, 9999};
    EpdWaveform waveform;

    TextWaveform(EpdDrawMode type, int count, const uint8_t *data)
        : phases{count, data, nullptr}, range(&phases),
          mode{static_cast<uint8_t>(type), 1, &range}, entry(&mode),
          waveform{1, 1, &entry, &temperatures} {}
};

TextWaveform text(MODE_GL16, 38, balanced);
TextWaveform typing(MODE_GL16, 38, typingLut);
TextWaveform typingBinary(MODE_GL16, 23, typingBinaryLut);
TextWaveform clean(MODE_GL16, 38, blackClean);
TextWaveform recovery(MODE_GC16, 44, history);
EpdiyHighlevelState state;
bool needsRecovery;
bool powered;

void enablePaperRails(epd_ctrl_state_t *) {
    gpio_set_level(GPIO_NUM_45, 1);
    esp_rom_delay_us(100);
    gpio_set_level(GPIO_NUM_46, 1);
    esp_rom_delay_us(100);
    gpio_set_level(GPIO_NUM_17, 1);
    gpio_set_level(GPIO_NUM_13, 1);
}

void powerOnIfNeeded() {
    if (!powered) {
        epd_poweron();
        powered = true;
    }
}

uint8_t cleanReference(uint8_t target, uint8_t previous) {
    if (target == previous) {
        if (target == 15) return 14;
        if (target == 0) return 15;
    }
    return previous;
}

void prepareCleanReference() {
    for (int i = 0; i < framebufferBytes; ++i) {
        uint8_t target = state.front_fb[i];
        uint8_t old = state.back_fb[i];
        state.back_fb[i] = cleanReference(target & 15, old & 15)
                         | (cleanReference(target >> 4, old >> 4) << 4);
    }
}

bool driveFrame(TextWaveform &selected, int temperature, papers3_band_direction_t direction,
                BandTiming timing = BandTiming::staggered, int firstRow = 0, int endRow = 540) {
    epd_hl_waveform(&state, &selected.waveform);
    papers3_set_band_scan(direction, timing == BandTiming::paired);
    powerOnIfNeeded();
    epd_set_lcd_pixel_clock_MHz(direction == PAPERS3_BAND_NONE ? 24 : 18);
    const auto mode = static_cast<EpdDrawMode>(selected.mode.type);
    const auto result = firstRow == 0 && endRow == 540
        ? epd_hl_update_screen(&state, mode, temperature)
        : epd_hl_update_area(&state, mode, temperature, {0, firstRow, 960, endRow - firstRow});
    papers3_set_band_scan(PAPERS3_BAND_NONE, false);
    needsRecovery = result != EPD_DRAW_SUCCESS;
    if (needsRecovery) ESP_LOGE("papers3_refresh", "EPD update failed: 0x%x", static_cast<unsigned>(result));
    return !needsRecovery;
}
}

uint8_t *initDisplay() {
    if (state.front_fb) return state.front_fb;
    needsRecovery = true;
    // The board power hold is active-low.
    gpio_set_level(GPIO_NUM_44, 0);
    gpio_set_direction(GPIO_NUM_44, GPIO_MODE_OUTPUT);
    static EpdBoardDefinition board = epd_board_m5papers3;
    board.poweron = enablePaperRails;
    static EpdDisplay_t panel{};
    panel.width = 960;
    panel.height = 540;
    panel.bus_width = 8;
    panel.display_type = DISPLAY_TYPE_GENERIC;
    panel.default_waveform = &text.waveform;
    panel.bus_speed = 24;
    if (!papers3_init_band_luts()) return nullptr;
    if (!epd_init(&board, &panel, EPD_LUT_1K)) {
        papers3_free_band_luts();
        return nullptr;
    }
    state = epd_hl_init(&text.waveform);
    if (!state.front_fb) {
        epd_deinit();
        papers3_free_band_luts();
        return nullptr;
    }
    epd_set_rotation(EPD_ROT_LANDSCAPE);
    esp_register_shutdown_handler(releasePower);
    return state.front_fb;
}

void releasePower() {
    if (powered) {
        epd_poweroff();
        powered = false;
    }
}

void endDisplay() {
    if (!state.front_fb) return;
    esp_unregister_shutdown_handler(releasePower);
    releasePower();
    epd_deinit();
    epd_hl_deinit(&state);
    papers3_free_band_luts();
}

static bool driveUpdate(Update update, BandTiming timing) {
    if (!state.front_fb) return false;
    if (needsRecovery) {
        for (int i = 0; i < framebufferBytes; ++i) state.back_fb[i] = ~state.front_fb[i];
        // Rebase displays the target frame. A requested clean still runs after a successful rebase.
        const bool restored = driveFrame(recovery, 17, PAPERS3_BAND_NONE);
        if (!restored || update != Update::clean) return restored;
    }
    if (update == Update::clean) {
        prepareCleanReference();
        return driveFrame(clean, 14, PAPERS3_BAND_NONE);
    }
    if (update == Update::typing) {
        const auto damage = typingDamage(state.front_fb, state.back_fb, 960 / 2, 540);
        if (damage.firstRow == damage.endRow) return true;
        return driveFrame(damage.binary ? typingBinary : typing, 7, PAPERS3_BAND_NONE,
                          timing, damage.firstRow, damage.endRow);
    }
    papers3_band_direction_t direction = PAPERS3_BAND_NONE;
    if (update == Update::bandsAscending) direction = PAPERS3_BAND_ORIENTATION_0;
    if (update == Update::bandsDescending) direction = PAPERS3_BAND_ORIENTATION_4;
    return driveFrame(text, 7, direction, timing);
}
bool refresh(Update update, BandTiming timing, uint8_t* nativeTarget) {
    const uint32_t start = esp_timer_get_time();
    papers3_timing = {};
    auto* drawingBuffer = state.front_fb;
    if (!drawingBuffer || (nativeTarget && (reinterpret_cast<uintptr_t>(nativeTarget) & 15))) return false;
    if (nativeTarget) state.front_fb = nativeTarget;
    const bool ok = driveUpdate(update, timing);
    state.front_fb = drawingBuffer;
    papers3_timing.totalUs = (uint32_t)esp_timer_get_time() - start;
    return ok;
}

Timing lastTiming() { return papers3_timing; }
} // namespace papers3
