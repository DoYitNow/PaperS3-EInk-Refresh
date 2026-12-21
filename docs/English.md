# PaperS3-EInk-Refresh

A portable C99/C++11 e-paper waveform engine and a native Arduino driver extracted from Yitwring’s Best refresh mode. [中文](../README.md) · [Release downloads](https://github.com/DoYitNow/PaperS3-EInk-Refresh/releases/latest)

## Try it without hardware

```sh
git clone https://github.com/DoYitNow/PaperS3-EInk-Refresh.git
cd PaperS3-EInk-Refresh
cc -std=c99 -Isrc examples/portable/trace.c -o trace
./trace
```

[trace.c](../examples/portable/trace.c) sends a tiny test image to an in-memory row callback. Open [trace.html](trace.html) locally for the interactive Chinese viewer. The diagram shows actual packed waveform codes. It makes no prediction of brightness, latency or ghosting.

## How it works

1. Pack two pixels per byte, even x in the low nibble, 0 black and 15 white. Compare the target with the last successful frame. Mark changed rows and columns.
2. Every optical phase holds 256 two-bit drive codes, indexed by `(target << 4) | previous`. Decode the most significant pair first. Pack four output pixels per byte with the leftmost pixel in bits 0–1. Inactive lines and columns float.
3. Divide rows into bands. For a band in position `b` in the chosen order, use `scan - floor(b/group)` as its phase. Float outside the active range. Reserve the final phase for one simultaneous scan. This gives `phases + ceil(bands/group) - 1` scans. The PaperS3 profile uses 38 phases, 12 bands of 45 rows and 43 paired or 49 staggered scans.
4. Typing forces unchanged shades to neutral. When all changed pixels are black-to-white or white-to-black the PaperS3 table allows skipping 15 leading neutral phases. Gray transitions keep all 38. This is independent of the native binary-row encoding optimization.
5. PaperS3 renders the next complete scan into a separate PSRAM buffer while GDMA transmits the current one. A VSYNC timeout invalidates history. A 44-phase recovery runs before the next ordinary update.

## Integrate another controller

Copy [YitBestEPD.h](../src/YitBestEPD.h) alone. It has no SDK, heap or global state. Use a verified waveform for your panel. The bundled tables, power and clock configuration target PaperS3 only.

```c
YitFrame frame = {before, after, table, tableBytes, width, height,
                  1, 1, false, false, false};
YitResult result = yit_stream(&frame, scratch, capacity, writeRow, context);
```

* Inputs are tightly packed, each `height * ceil(width/2)` bytes. Keep unused nibbles identical. Each phase occupies 64 bytes. The non-overlapping scratch buffer needs `height + 2 * ceil(width/4)` bytes.
* The last five fields are band count, group size, reverse order, typing and permission to trim a neutral prefix. Height must be divisible by band count. Start with a uniform scan. Only opt into trimming if the panel allows the omitted intervals.
* Supply `bool writeRow(void *ctx, int scan, int row, const uint8_t *data, size_t bytes)`. Rows arrive in ascending order within each scan, including neutral rows. Copy or consume the data before returning. Handle timing, bus packing, physical completion and power in the adapter.
* Commit the reference only after `YIT_SENT` and confirmed physical completion. `YIT_SKIPPED` means identical frames. `YIT_INVALID` means invalid parameters. Returning false aborts with `YIT_FAILED`. After failure or an unknown initial state use the panel's own recovery procedure. The portable engine assumes valid history.
* For controllers with built-in waveform handling, reuse `yit_damage` and `yit_clean_due` with the controller’s own update commands. Raw two-bit drive codes require direct panel access.

## M5Stack PaperS3

Install the [Arduino ZIP](https://github.com/DoYitNow/PaperS3-EInk-Refresh/releases/latest/download/YitBestEPD.zip). Use Arduino ESP32 3.3.10, ESP32S3 Dev Module, 16 MB flash and OPI PSRAM. Run [PaperS3.ino](../examples/PaperS3/PaperS3.ino). The library owns the LCD peripheral. Keep M5.Display disabled and serialize calls on one pinned task.

`papers3::initDisplay()` returns a 960 × 540 landscape buffer or null. Draw a complete frame and call `papers3::refresh()`. For a page turn use `papers3::refresh(papers3::pageTurn(true, 0), papers3::BandTiming::paired)`. Use `Update::typing` for edits and `Update::clean` for maintenance. An optional 16-byte-aligned complete target can be borrowed until the synchronous call returns. Use `releasePower()` when idle and `endDisplay()` on the initialization core when finished.

Run `python3 tests/run.py` with C11 and C++17 compilers. Tests include waveform integrity, scheduling, packing, rotation, DMA ownership and simulated failures. [Attribution and licenses](../NOTICE.md) cover the MIT header and the LGPL v3 driver.
