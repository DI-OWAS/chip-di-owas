#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 DI-OWAS team
# SPDX-License-Identifier: Apache-2.0
"""Gate-level netlists of single diowas_top instances for gls/Makefile (gl_inst).

Called by gls/Makefile, from units/top.

Synthesis: yosys elaborates the whole diowas_top, so every instance gets exactly its
parameters. Then only the instance's module is kept, flattened and mapped to the
SG13CMOS5L cells (zero delay). SRAM macros and the eFPGA stay black boxes.
Environment for synth, set by gls/Makefile: GL_INST_RTL (RTL files of diowas_top
without the eFPGA), GL_INST_SRAM (SRAM models), GL_INST_BLACKBOX (interface files of
the other black boxes), GL_INST_DEFINES, GL_INST_LIB (cell library). Optional: YOSYS.
"""
import argparse
import os
import re
import subprocess
import sys
from glob import glob
from pathlib import Path

TOP_MODULE = "diowas_top"
TOP = Path(f"src/rtl/{TOP_MODULE}.v")
TIE_HI = "sg13cmos5l_tiehi L_HI"  # tie-high cell and its output pin
TIE_LO = "sg13cmos5l_tielo L_LO"
OUT = Path(__file__).parent / "build"
YOSYS = os.environ.get("YOSYS", "yosys")
SYNTH_ENV = ("GL_INST_RTL", "GL_INST_SRAM", "GL_INST_BLACKBOX", "GL_INST_DEFINES", "GL_INST_LIB")
# the *_core_behavioral* files are the memory cores inside the macro models, not macros
SRAM_CORE_TAG = "behavioral"


def files(name):
    """Files of an environment variable with file patterns (relative to units/top)."""
    return [f for p in os.environ.get(name, "").split() for f in sorted(glob(p))]


def strip_comments(text):
    """Blank // and /* */ comments, keep offsets."""
    return re.sub(r"//[^\n]*|/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m[0]), text, flags=re.S)


def yosys(script, log):
    """Run a yosys script, saved next to its log."""
    script_file = log.with_suffix(".ys")
    script_file.write_text(script)
    if subprocess.run([YOSYS, "-q", "-l", str(log), str(script_file)]).returncode:
        sys.exit(f"yosys failed, see {log}")


def sram_blackboxes(inst):
    """Module header and port declarations of the SRAM macro models (one file per instance for make -j)."""
    out = OUT / f"{inst}_sram_blackbox.v"
    stubs = []
    for f in files("GL_INST_SRAM"):
        if SRAM_CORE_TAG in f:
            continue
        # the SRAM models don't parse in yosys: extract their port lists
        text = strip_comments(Path(f).read_text())
        m = re.search(r"\bmodule\s+\w+\s*\(.*?\);", text, re.S)
        if not m:
            continue
        decls = re.findall(r"^\s*(?:input|output|inout)\b[^;]*;", text[m.end():], re.M)
        stubs.append(m[0] + "\n" + "\n".join(decls) + "\nendmodule\n")
    out.write_text("".join(f"(* blackbox *)\n{s}" for s in stubs))
    return out


def read_design(inst, lib):
    """Yosys commands that read and elaborate the whole top module, black boxes as interfaces only."""
    defs = " ".join(f"-D{d}" for d in os.environ["GL_INST_DEFINES"].split())
    blackboxes = files("GL_INST_BLACKBOX") + [sram_blackboxes(inst)]
    lines = [f"read_liberty -lib {lib}"]
    lines += [f"read_verilog -sv -lib {defs} {f}" for f in blackboxes]
    lines += [f"read_verilog -sv -defer {defs} {' '.join(files('GL_INST_RTL'))}",
              f"hierarchy -check -top {TOP_MODULE}"]
    return "\n".join(lines) + "\n"


def synth(inst, out):
    """Netlist of one instance as module <inst>_gl, mapped to the cells of GL_INST_LIB."""
    missing = [v for v in SYNTH_ENV if not os.environ.get(v)]
    if missing:
        sys.exit(f"{', '.join(missing)} not set: run it through make -C gls gl_netlists")
    lib = Path(os.environ["GL_INST_LIB"])
    if not lib.exists():
        sys.exit(f"cell library not found: {lib}\nset CMOS5L_PDK to the ihp-sg13cmos5l directory")
    OUT.mkdir(parents=True, exist_ok=True)
    design = read_design(inst, lib)
    # pass 1: module (with its parameters) of the instance
    cell_dump = OUT / f"{inst}_cell.txt"
    yosys(design + f"tee -q -o {cell_dump} dump {TOP_MODULE}/c:{inst}\n", OUT / f"{inst}_elab.log")
    m = re.search(r"^\s*cell\s+(\S+)\s+\\" + re.escape(inst) + r"\s*$", cell_dump.read_text(), re.M)
    if not m:
        sys.exit(f"{inst}: instance not found in {TOP_MODULE}")
    module = m[1]
    gl_module = f"{inst}_gl"
    # pass 2: keep that module only, flatten and map.
    # setattr -unset init drops the register initial values: registers start as X, as on silicon.
    yosys(design + f"""hierarchy -top {module}
rename {module} {gl_module}
synth -flatten -top {gl_module}
setattr -unset init
delete t:$print
dfflibmap -liberty {lib}
abc -liberty {lib}
hilomap -singleton -hicell {TIE_HI} -locell {TIE_LO}
opt_clean -purge
check -assert
tee -o {OUT}/{inst}_stat.txt stat -liberty {lib}
write_verilog -noattr -noexpr -nohex -nodec {out}
""", OUT / f"{inst}.log")
    print(f"{inst} ({module}): {out}")


def top_copy(out, insts):
    """diowas_top.v with "<module> #(...) <inst> (" replaced by "<inst>_gl <inst> (", ifdefs included."""
    text = TOP.read_text()
    clean = strip_comments(text)
    for inst in insts:
        m = re.search(r"\b" + re.escape(inst) + r"\s*\(", clean)
        if not m:
            sys.exit(f"{inst}: instance not found in {TOP}")
        start = clean.rfind(";", 0, m.start()) + 1
        # keep a leading `endif / `else line of a preceding block, cut from the next line
        start = clean.find("\n", start) + 1
        while re.match(r"[ \t]*(`endif|`else)?[ \t]*\n", clean[start:]):
            start = clean.find("\n", start) + 1
        text_before = text[start:m.start()]
        if text_before.count("`ifdef") + text_before.count("`ifndef") != text_before.count("`endif"):
            sys.exit(f"{inst}: unbalanced ifdefs before the instance, can't replace")
        replacement = f"  // gate level (sim_gl_inst.py)\n  {inst}_gl "
        text = text[:start] + replacement + text[m.start():]
        clean = clean[:start] + replacement + clean[m.start():]
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(text)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    synth_cmd = commands.add_parser("synth", help="netlist of the instance (module <instance>_gl)")
    synth_cmd.add_argument("instance")
    synth_cmd.add_argument("out", type=Path)
    top_cmd = commands.add_parser("top", help=f"copy of {TOP}, the instances use <instance>_gl")
    top_cmd.add_argument("out", type=Path)
    top_cmd.add_argument("instances", nargs="+")
    args = parser.parse_args()
    if args.command == "synth":
        synth(args.instance, args.out)
    else:
        top_copy(args.out, args.instances)


if __name__ == "__main__":
    main()
