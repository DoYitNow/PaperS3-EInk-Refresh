"""Verify the pinned tables and reproduce the Arduino assembly."""
import argparse
import hashlib
from base64 import b64encode
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VENDOR = ROOT / "waveforms"
TABLES = {
    "balanced": (38, "3ff261feb46726015c6a1c7e4685ae0b33077350fd26a71305e446a631647488"),
    "black_clean": (38, "184e6ad9a2c5ed28f715bdd1b64ce276fbce2b15b5d532269eea8907784c1122"),
    "history": (44, "e886a33253f611cb9c8aa9b5e91bdead29169c78048e56731ce8b2d050c48ece"),
}


def generate():
    assembly = ['.section .rodata.papers3_waveforms,"a",@progbits']
    def embed(name, data):
        symbol = f"_binary_{name}_bin_start"
        assembly.extend([".balign 16", f".global {symbol}", f"{symbol}:"])
        for offset in range(0, len(data), 32):
            row = data[offset:offset + 32]
            assembly.append(".byte " + ",".join(map(str, row)))

    for name, (phases, expected) in TABLES.items():
        data = (VENDOR / f"{name}.bin").read_bytes()
        if len(data) != 64 * phases or hashlib.sha256(data).hexdigest() != expected:
            raise ValueError(f"invalid upstream waveform: {name}")
        embed(name, data)
        if name == "balanced":
            typing = bytearray(data)
            for phase in range(phases):
                for gray in range(16):
                    at = phase * 64 + gray * 4 + gray // 4
                    typing[at] &= ~(3 << (6 - 2 * (gray % 4)))
            # Neither binary transition drives the first 15 scans. Keep all
            # subsequent timings, including the relative onset and final settle.
            for phase in range(15):
                offset = phase * 64
                if typing[offset + 3] & 3 or typing[offset + 60] & 0xc0:
                    raise ValueError("binary typing prefix must be neutral")
            embed("typing", typing)
            embed("typing_binary", typing[15 * 64:])
    return "\n".join(assembly) + "\n"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    path = ROOT / "src" / "embedded_waveforms.S"
    data = generate()
    if parser.parse_args().check:
        if path.read_text(encoding="ascii") != data:
            raise SystemExit("Stale embedded waveforms. Run python tools/waveforms.py")
        table = b64encode((VENDOR / "balanced.bin").read_bytes()).decode()
        if f'atob("{table}")' not in (ROOT / "docs/trace.html").read_text(encoding="utf8"):
            raise SystemExit("The viewer has a stale balanced waveform")
        print("PASS: three pinned waveforms and both derived typing tables")
    else:
        path.write_bytes(data.encode("ascii"))
