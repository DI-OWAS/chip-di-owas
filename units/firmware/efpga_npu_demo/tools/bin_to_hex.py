#!/usr/bin/env python3
"""
units/firmware/efpga_npu_demo/tools/bin_to_hex.py
Exact-length OWAS_Fabric .bin -> byte-per-line .hex converter (zero trailing-zero padding).
"""

import argparse
from pathlib import Path

FABRIC_COLS = 11
FABRIC_ROWS = 18
FRAMES_PER_COL = 47
FRAME_WORD_BYTES = 4
FRAME_WORDS = 1 + FABRIC_ROWS
BITSTREAM_HDR_BYTES = 20
BITSTREAM_FTR_BYTES = 4
EXPECTED_BITSTREAM_BYTES = (
    BITSTREAM_HDR_BYTES
    + (FABRIC_COLS * FRAMES_PER_COL * FRAME_WORDS * FRAME_WORD_BYTES)
    + BITSTREAM_FTR_BYTES
)


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Convert a raw OWAS .bin bitstream to exact-length byte-per-line .hex (no zero padding)."
    )
    parser.add_argument("input_bin", type=Path, help="Input .bin bitstream (e.g. flex.bin or transformer.bin)")
    parser.add_argument("-o", "--output", type=Path, required=True, help="Output .hex path")
    args = parser.parse_args()

    data = args.input_bin.read_bytes()
    if len(data) == 0 or (len(data) % FRAME_WORD_BYTES) != 0:
        raise ValueError(f"{args.input_bin}: length {len(data)} B must be a non-empty 4-byte multiple.")
    if len(data) != EXPECTED_BITSTREAM_BYTES:
        print(f"[WARN] {args.input_bin.name} is {len(data)} B (expected {EXPECTED_BITSTREAM_BYTES} B).")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", encoding="utf-8", newline="\n") as f:
        for b in data:
            f.write(f"{b:02x}\n")
    print(f"[OK] Wrote {args.output} ({len(data)} exact bytes / {len(data) // FRAME_WORD_BYTES} words)")


if __name__ == "__main__":
    main()
