# DI-OWAS Bare-Metal eFPGA Flex CNN Demo (`efpga_flex_demo`)

Minimal bare-metal NEORV32 demo targeting the precompiled **Flex CNN** eFPGA NPU accelerator (`vendor/efpga_subsystem/SOFT_LOGIC/flex/flex.bin`).

## Workload
* **Operation**: Single-tile `16x16x4 -> 16x16x8` 3×3 Conv2D + per-channel INT32 bias + fixed-point requantization + 256-entry LeakyReLU activation LUT (`2,048` INT8 output elements verified bit-exact).
* **Memory Footprint**: Fits entirely inside on-chip `SRAM0` (16 KB) + `SRAM1` (16 KB), with PMP Region 0 sandboxing eFPGA DMA strictly to `SRAM1` (`0x8000_0000..0x8000_4000`).

## Build & Simulate
```bash
# Run full-SoC fast RTL harness simulation from units/top (iverilog; ~5 min, or ~30 s with SIMULATOR=xsim):
make -C ../../top demo_flex

# Run full-SoC real gate-level OWAS_Fabric + flex.bin simulation (Vivado xsim; ~9 min):
make -C ../../top demo_flex SIMULATOR=xsim REAL_FABRIC=1

# Build standalone firmware binary for real hardware (streaming flex.bin from OCTRAM @ 0x20000000):
make clean hex BITSTREAM_ADDR=0x20000000

# Optional: regenerate demo_vectors.h from Python + NumPy:
python3 gen_vectors.py
```

For full CSR reference, tensor layouts, and driver documentation, see [`vendor/efpga_subsystem/docs/NPU_SOFTWARE_GUIDE.md`](../../../vendor/efpga_subsystem/docs/NPU_SOFTWARE_GUIDE.md).
