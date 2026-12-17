#!/usr/bin/env python3
"""Generate a minimal simulation-only Verilog include for OWAS_Fabric sync_ff init.

Parses OWAS_Fabric/Fabric/eFPGA_top.v and eFPGA.v without modifying any fabric
or LUT RTL, emitting deterministic pseudo-random 0/1 initialization strictly
for FLUT51PSDM sync_ff.Q registers.

Why this exists:
  FLUT51PSDM + SAT-based dual-output packing relies on 2-state CMOS identities
  such as (a ^ a == 0) and (a ? a : 1 == 1) across shared LUT/carry inputs. In
  4-state Verilog (iverilog), uninitialized X flops evaluate (X ^ X == X) and
  (X ? X : 1 == X), blocking synchronous reset propagation. Initializing ONLY
  FLUT sync_ff.Q to pseudo-random 0/1 once right after bitstream configuration
  completes resolves 4-state X-pessimism while still catching missing soft-logic
  resets, missing firmware reset pulses, and uninitialized NPU SRAM reads.
"""

from __future__ import annotations

import argparse
import random
import re
from pathlib import Path

FLUT_SLICES = ("LA", "LB", "LC", "LD", "LE", "LF", "LG", "LH")


def parse_param(src: str, name: str) -> int:
    m = re.search(rf"\bparameter\s+{re.escape(name)}\s*=\s*(\d+)", src)
    if not m:
        raise ValueError(f"Could not locate parameter '{name}' in eFPGA_top.v")
    return int(m.group(1))


def generate_init_vh(efpga_top_path: Path, efpga_path: Path, prefix: str, seed: int) -> str:
    top_src = efpga_top_path.read_text(encoding="utf-8", errors="ignore")
    fab_src = efpga_path.read_text(encoding="utf-8", errors="ignore")

    num_rows = parse_param(top_src, "NumberOfRows")
    num_cols = parse_param(top_src, "NumberOfCols")

    fab_inst_m = re.search(r"^\s*eFPGA\s+(\w+)\s*\(", top_src, re.MULTILINE)
    if not fab_inst_m:
        raise ValueError(f"Could not locate eFPGA instance in {efpga_top_path}")
    fab_inst = fab_inst_m.group(1)

    flut_tiles = re.findall(r"^\s*(Tile_X\d+Y\d+_FLUT51PSDM)\s*$", fab_src, re.MULTILINE)
    if not flut_tiles:
        raise ValueError(f"No FLUT51PSDM tile instances found in {efpga_path}")

    rng = random.Random(seed)
    total_ffs = len(flut_tiles) * len(FLUT_SLICES) * 2

    lines: list[str] = [
        "// Auto-generated simulation-only post-config random 0/1 FLUT sync_ff.Q init",
        f"// Geometry: {num_cols} cols x {num_rows} rows ({len(flut_tiles)} FLUT51PSDM tiles, {total_ffs} sync_ffs, seed={seed})",
    ]

    for tile_inst in flut_tiles:
        for sl in FLUT_SLICES:
            for ff in ("ff0", "ff1"):
                bit = rng.randint(0, 1)
                lines.append(
                    f"    {prefix}.{fab_inst}.{tile_inst}.Inst_{sl}_FLUT51PSDM_architecture.{ff}.Q = 1'b{bit};"
                )

    return "\n".join(lines) + "\n"


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--efpga-top", required=True, type=Path, help="Path to eFPGA_top.v")
    ap.add_argument("--efpga", required=True, type=Path, help="Path to eFPGA.v")
    ap.add_argument(
        "--prefix",
        default="diowas_top_dut.efpga_subsystem_top_inst.fabric_inst",
        help="Hierarchical path to eFPGA_top instance",
    )
    ap.add_argument(
        "--seed",
        type=int,
        default=1,
        help="Deterministic RNG seed for random 0/1 sync_ff.Q power-on state (default: 1)",
    )
    ap.add_argument("-o", "--output", required=True, type=Path, help="Output Verilog include path")
    args = ap.parse_args()

    vh_text = generate_init_vh(args.efpga_top, args.efpga, args.prefix, args.seed)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(vh_text)


if __name__ == "__main__":
    main()
