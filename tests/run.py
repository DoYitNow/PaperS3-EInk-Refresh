"""Compile production code against a simulated LCD using GCC/Clang or Emscripten."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--emscripten-root", type=Path)
sdk = parser.parse_args().emscripten_root
if sdk:
    sdk = sdk.resolve()
root = Path(__file__).resolve().parents[1]
test = root / "tests"
src = root / "src"
if not __debug__:
    raise SystemExit("Tests require Python assertions")
subprocess.run([sys.executable, str(root / "tools/waveforms.py"), "--check"], check=True)


def run(name, *sources, cpp=False):
    env = os.environ.copy()
    flags = ["-std=c++17" if cpp else "-std=c11", "-O2", "-UNDEBUG",
             "-I", str(tmp), "-I", str(src)]
    if sdk:
        env["EM_CONFIG"] = str(sdk / ".emscripten")
        compiler = [sys.executable, str(sdk / "emscripten" / ("em++.py" if cpp else "emcc.py"))]
        flags += ["-s", "SINGLE_FILE=1", "-Wno-unknown-attributes"]
        if name == "trace":
            flags += ["--embed-file", "waveforms/balanced.bin"]
        output = tmp / (name + ".js")
        execute = ["node", str(output)]
    else:
        compiler = [os.getenv("CXX", "c++") if cpp else os.getenv("CC", "cc")]
        output = tmp / (name + (".exe" if os.name == "nt" else ""))
        execute = [str(output)]
    subprocess.run(compiler + flags + list(map(str, sources)) + ["-o", str(output)],
                   check=True, env=env, cwd=root)
    subprocess.run(execute, check=True, cwd=root)


with tempfile.TemporaryDirectory() as work:
    tmp = Path(work)
    # Keep the scheduler translation unit intact; replace the physical LCD sink.
    shutil.copy(src / "band_scan.c", tmp)
    shutil.copy(src / "band_scan.h", tmp)
    (tmp / "output_lcd").mkdir()
    (tmp / "output_lcd/render_lcd.h").write_text("""
#include <stdint.h>
typedef struct { const uint8_t *luts; } EpdWaveformPhases;
typedef void (*lut_build_func_t)(uint8_t*, const EpdWaveformPhases*, int);
typedef void (*lut_func_t)(const uint32_t*, uint8_t*, const uint8_t*, uint32_t);
enum { MODE_GL16=5, MODE_PACKING_1PPB_DIFFERENCE=64 };
typedef struct {
    int mode, cycle_frames, current_frame, display_width, display_height;
    void *phase_times;
    struct {int x,y,width,height;} area;
    uint8_t *data_ptr;
    lut_build_func_t lut_build_func;
    lut_func_t lut_lookup_func;
} RenderContext_t;
""")
    (tmp / "esp_attr.h").write_text("#define IRAM_ATTR\n")
    (tmp / "esp_heap_caps.h").write_text("""
#include <stdlib.h>
#define MALLOC_CAP_8BIT 1
#define MALLOC_CAP_INTERNAL 2
#define heap_caps_aligned_alloc(a,n,c) aligned_alloc(a,n)
#define heap_caps_free free
""")
    # WASM and Xtensa use different section directives. Decode the actual
    # generated target byte directives before compiling the host copy.
    arrays = {}
    for line in (src / "embedded_waveforms.S").read_text().splitlines():
        if line.endswith(":"):
            symbol = line[:-1]
            arrays[symbol] = bytearray()
        if line.startswith(".byte "):
            arrays[symbol].extend(map(int, line[6:].split(",")))
    c_tables = tmp / "tables.c"
    typing = arrays.get("_binary_typing_bin_start")
    binary = arrays.get("_binary_typing_binary_bin_start")
    balanced = arrays["_binary_balanced_bin_start"]
    def pulse(table, phase, before, after):
        return (table[phase * 64 + after * 4 + before // 4] >> (6 - 2 * (before % 4))) & 3
    assert len(typing) == 64 * 38 and len(binary) == 64 * 23
    for phase in range(38):
        for before in range(16):
            for after in range(16):
                expected = 0 if before == after else pulse(balanced, phase, before, after)
                assert pulse(typing, phase, before, after) == expected
                if phase >= 15:
                    assert pulse(binary, phase - 15, before, after) == expected
                elif before in (0, 15) and after in (0, 15):
                    assert expected == 0
    print("PASS: typing changes preserve balanced drive; unchanged shades are neutral",
          flush=True)
    with c_tables.open("w", encoding="ascii") as out:
        for name, data in arrays.items():
            if "typing" not in name:
                assert data == (root / "waveforms" / (name[8:-10] + ".bin")).read_bytes()
            out.write(f"const unsigned char {name}[] = {{" + ",".join(map(str, data)) + "};\n")
    run("core", test / "test_core.c", c_tables)
    run("bands", tmp / "band_scan.c", test / "test_bands.c", c_tables)
    run("orientations", test / "test_best_frame.cpp", cpp=True)

    diff = (src / "render.c").read_text(encoding="utf8")
    diff = diff[diff.index("__attribute__", diff.index("Interlaces `len`")):
                diff.index("EpdRect epd_difference_image(")]
    # Host pointers may be wider than ESP32 pointers.
    diff = diff.replace("(uint32_t)", "(uintptr_t)")
    unit = tmp / "diff.c"
    unit.write_text((test / "test_diff.c").read_text().replace(
        "/* DIFFERENCE_IMPLEMENTATION */", diff), encoding="utf8")
    run("diff", unit)

    vendor = src / "output_lcd"
    render = (vendor / "render_lcd.c").read_text(encoding="utf8")
    driver = (vendor / "lcd_driver.c").read_text(encoding="utf8")
    # Use the exact production row preparation, transmit/timeout, row addressing
    # and descriptor construction. Only register I/O and FreeRTOS are simulated.
    render = render[render.index("static uint32_t scan_started"):
                    render.index("/**\n * Populate the line mask")]
    row_address = driver[driver.index("uint8_t* epd_lcd_scan_row"):driver.index("static void start_ckv_cycles")]
    nodes = driver[driver.index("static void mount_scan_nodes"):driver.index("static esp_err_t init_dma_trans_link")]
    unit = tmp / "test.c"
    harness = (test / "test_scan.c").read_text(encoding="utf8")
    unit.write_text(harness.replace("/* SCAN_IMPLEMENTATION */",
        row_address + "\n" + nodes + "\n" + render), encoding="utf8")
    run("scan", unit)
    run("trace", root / "examples/portable/trace.c")
