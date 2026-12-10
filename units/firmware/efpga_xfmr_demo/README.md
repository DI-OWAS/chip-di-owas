# DI-OWAS Bare-Metal eFPGA Transformer / GEMM Demo (`efpga_xfmr_demo`)

Minimal bare-metal NEORV32 demo targeting the precompiled **Transformer / GEMM** eFPGA NPU accelerator (`vendor/efpga_subsystem/SOFT_LOGIC/transformer/transformer.bin`).

## Workload
* **Pass 1 (Linear GEMM)**: `8x16 @ 16x8 + bias -> requant` (`64` INT8 elements verified bit-exact).
* **Pass 2 (GELU LUT GEMM)**: Same `8x16x8` GEMM with `skip_act_load=true` (reusing pinned `A` inside Activation SRAM) + 256-entry GELU LUT (`64` INT8 elements verified bit-exact).
* **Memory Footprint**: Fits entirely inside on-chip `SRAM0` (16 KB) + `SRAM1` (16 KB), with PMP Region 0 sandboxing eFPGA DMA strictly to `SRAM1` (`0x8000_0000..0x8000_4000`).

## Build & Simulate
```bash
# Run full-SoC fast RTL harness simulation from units/top (iverilog; ~4.5 min, or ~25 s with SIMULATOR=xsim):
make -C ../../top demo_xfmr

# Run full-SoC real gate-level OWAS_Fabric + transformer.bin simulation (Vivado xsim; ~1 min):
make -C ../../top demo_xfmr SIMULATOR=xsim REAL_FABRIC=1

# Build standalone firmware binary for real hardware (streaming transformer.bin from OCTRAM @ 0x20000000):
make clean hex BITSTREAM_ADDR=0x20000000

# Optional: regenerate demo_vectors.h from Python + NumPy:
python3 gen_vectors.py
```

For full CSR reference, tensor layouts, and driver documentation, see [`vendor/efpga_subsystem/docs/NPU_SOFTWARE_GUIDE.md`](../../../vendor/efpga_subsystem/docs/NPU_SOFTWARE_GUIDE.md).
