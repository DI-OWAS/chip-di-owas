# DI-OWAS eFPGA NPU — Bare-Metal Software API & Demo Workflow

Self-contained bare-metal software API, AXI4-Lite register definitions, Keras & PyTorch tensor-packing scripts, multi-tile bare-metal network demos, full pretrained network reference firmware (`Tiny-YOLOv2` and `15.7M Llama`), and an open-source simulation runner for the two checked-in V1 OWAS eFPGA NPU bitstreams:

* **Flex CNN** (`vendor/efpga_subsystem/SOFT_LOGIC/flex/flex.bin`, `39,316 B`): 3x3 & 1x1 Conv2D, per-channel bias + Q15 requantization, 256-entry activation LUT, fused 2x2 MaxPool.
* **Transformer / GEMM** (`vendor/efpga_subsystem/SOFT_LOGIC/transformer/transformer.bin`, `39,316 B`): arbitrary `M×K×N` INT8 GEMM, per-channel bias + Q15 requantization, 256-entry LUT (GELU/SiLU/Exp), causal masking.

## Directory Layout

| Path | Contents |
| :--- | :--- |
| `api/owas_efpga_npu.h` | DI-OWAS MMIO map, CFS reset bits, NEORV32 GPIO FIRQ `WFI` wait, dual-PMP `39,316 B` bitstream loader (`owas_efpga_boot()` / `owas_efpga_boot_ex()`) |
| `api/npu_flex_regs.h` | Flex CNN AXI4-Lite CSR offsets, bitfields, pointer alignment & shared-window `#define`s |
| `api/npu_flex_driver.h` | Flex CNN single-layer & multi-layer ping-pong net runner (`npu_flex_run_net()`) |
| `api/npu_xfmr_regs.h` | Transformer AXI4-Lite CSR offsets, bitfields, pointer alignment & shared-window `#define`s |
| `api/npu_xfmr_driver.h` | Transformer single-GEMM & multi-layer ping-pong net runner (`npu_xfmr_run_net()`) |
| `flex_net/` | Fast multi-tile **TensorFlow / Keras + TFLite INT8** 3-layer CNN demo (`20x20x4 -> 10x10x16 -> 10x10x8 -> 5x5x8`, 10 tiles, fits in SRAM) |
| `transformer_net/` | Fast multi-tile **PyTorch + custom W8A8 PTQ/Q15** 2-layer FFN demo (`36x16 -> 36x72 -> 36x8`, 6 tiles, fits in SRAM) |
| `yolo_full/` | Full 9-layer pretrained Pascal VOC **Tiny-YOLOv2 (`416×416`)** bare-metal C firmware (NEORV32 + 32 MB `OCTRAM`) |
| `llm_full/` | Full 8-layer pretrained **Veyra2-Mango-15M-Instruct (15.7M Llama)** bare-metal C firmware (NEORV32 + 32 MB `OCTRAM`) |
| `tools/` | `npu_pack.py` (NumPy packer, Q15 helper, bit-exact golden ref) and `bin_to_hex.py` (exact-length `.bin -> .hex`) |
| `sim/` | Standalone open-source `Makefile`, `demo_tb.v`, and `fast_soc_stubs.v` (fast RTL harness, real `OWAS_Fabric` bitstream, optional `FAST_SOC=1`, 32 MB `OCTRAM`, and RTL TB showcases) |

---

## 1. Simulation & Demo Target Options (100% Open-Source `iverilog -g2012`)

All commands run from the `chip-di-owas` repository root using Icarus Verilog (`iverilog -g2012` + `vvp`, matching `units/top/Makefile`) against the pre-transpiled `VERILOG_MIRROR_GENERATED/` RTL.

### Option A — Fast Multi-Tile Bare-Metal Software Demos (NEORV32 + On-Chip SRAM)

Use these targets for day-to-day C driver development and regression testing. Both run real bare-metal C firmware on NEORV32 inside `diowas_top` across **multiple hardware tiles** (`flex_net`: `2×2` spatial tiles × `2` channel groups = 10 tiles; `transformer_net`: `2` M-tiles × `2` N-tiles = 6 tiles) while fitting completely inside DI-OWAS's 16 KB `SRAM0` + 16 KB `SRAM1`:

```bash
# Fast RTL harness (default, 1x simulation baseline)
make -C units/firmware/efpga_npu_demo/sim flex
make -C units/firmware/efpga_npu_demo/sim xfmr

# Real 144-tile OWAS_Fabric with the checked-in 39,316 B .bin bitstream
# WARNING (SLOW): simulates every LUT and routing wire across all 144 fabric tiles under
# interpreted vvp (~5-15x slower than the default MODE=harness). Use MODE=harness above
# for iteration and reserve MODE=bitstream for final sign-off.
make -C units/firmware/efpga_npu_demo/sim flex MODE=bitstream
make -C units/firmware/efpga_npu_demo/sim xfmr MODE=bitstream
```

### Option B — Full Pretrained Networks, Software-Driven (NEORV32 C Firmware + 32 MB `OCTRAM`)

These targets run the **complete pretrained models via real bare-metal C firmware on NEORV32** (`yolo_full/main.c` and `llm_full/main.c`), auto-invoking the generator scripts in `vendor/efpga_subsystem/TEST/GoldenReference/{yolo_tiny,gpt_chat}/` (which download the public ONNX / HuggingFace weights on demand) and preloading them into 4× `APS12808L` Octal DDR PSRAM simulation models (`32 MB` at `0x2000_0000`):

```bash
# WARNING (EXTREMELY SLOW IN RTL SIM): executes tens of millions of MACs through full NEORV32 +
# Octal DDR PSRAM serialization (~1,000-10,000x slower than `make flex` / `make xfmr`).
# Both firmware binaries are production-ready for real DI-OWAS silicon (< 16 KB SRAM0 / SRAM1).
make -C units/firmware/efpga_npu_demo/sim yolo_full
make -C units/firmware/efpga_npu_demo/sim llm_full

# Optional FAST_SOC=1 mode (works on flex, xfmr, yolo_full, and llm_full):
# Compiles the unmodified diowas_top.v against sim/fast_soc_stubs.v instead of the 4 idle partner
# peripherals (BHsensorIF, dc_cam_if, cryptoCore, spiram) and swaps OctalMemoryController_quad +
# 4x APS12808L for a single-cycle 32 MB axi_ram at 0x2000_0000 (skips the 20 ms PSRAM power-up
# reset and octal bus serialization while keeping exact NEORV32 + efpga_subsystem_top behavior).
# Leave FAST_SOC=0 (default) when verifying real Octal DDR PSRAM controller timing.
make -C units/firmware/efpga_npu_demo/sim flex      FAST_SOC=1
make -C units/firmware/efpga_npu_demo/sim xfmr      FAST_SOC=1
make -C units/firmware/efpga_npu_demo/sim yolo_full FAST_SOC=1
make -C units/firmware/efpga_npu_demo/sim llm_full  FAST_SOC=1
```

### Option C — Full Pretrained Networks, **RTL Testbench Showcase ONLY (NO CPU / NO C Software!)**

> [!WARNING]
> **HARDWARE SHOWCASE ONLY — NOT SOFTWARE-DRIVEN!**
> `yolo_tb_showcase` and `llm_tb_showcase` run standalone Verilog testbenches (`vendor/efpga_subsystem/VERILOG_MIRROR_GENERATED/TEST/SoftLogic/{flex,transformer}/system/tb_npu_{flex_yolo_tiny,xfmr_gpt_chat}.v`) directly against `efpga_subsystem_top` + 32 MB `axi_ram` in Icarus Verilog with **NO NEORV32 CPU, NO Octal PSRAM controller, and NO C software in the loop**.
> They exist **strictly as a faster hardware showcase** to preview full-network object detection / LLM chat generation and bit-exact NPU throughput. They are **not** a template for writing firmware — to write or test C software, use **Option A** (`flex`, `xfmr`) or **Option B** (`yolo_full`, `llm_full`).

```bash
# Standalone Verilog TB showcase (bypasses NEORV32; ~50-200x faster than Option B, still heavy)
make -C units/firmware/efpga_npu_demo/sim yolo_tb_showcase
make -C units/firmware/efpga_npu_demo/sim llm_tb_showcase

# Optional quick 1-layer prefill + M=1 decode smoke inside the LLM TB showcase:
make -C units/firmware/efpga_npu_demo/sim llm_tb_showcase SMOKE_LAYERS=1
```

> **Note (`iverilog` temp copy):** `sim/Makefile` copies `vendor/verilog-axi/rtl/*.v` into `sim/build/sim_verilog_axi/` with `always @*` rewritten to `always_comb` (matching `units/top/Makefile`) so `iverilog -g2012` evaluates combinational blocks at `t=0`. Tracked `vendor/verilog-axi` files are never modified.

---

## 2. Building Firmware & Streaming Bitstreams on Real Silicon (`BITSTREAM_ADDR`)

On DI-OWAS, on-chip **`SRAM0`** (`.text` / `.rodata`) and **`SRAM1`** (`.data` / `.bss` / stack) are only **16 KB each**, whereas `flex.bin` and `transformer.bin` are **`39,316 B` (~38.4 KB)** — too large to link directly inside `SRAM0` or `SRAM1`.

`main.c` takes a compile-time `BITSTREAM_ADDR` macro controlling whether firmware streams a bitstream from external `OCTRAM` (`0x2000_0000`, 64 MB) during `owas_efpga_boot()`:

* **`BITSTREAM_ADDR=0` (simulation default):** Passes `bitstream = NULL` to `owas_efpga_boot()`. Firmware skips the `9,829`-word `CONFIG_DATA` MMIO write loop because either the behavioral RTL harness is already wired in (`MODE=harness`) or `demo_tb.v` loads the bitstream through the fast simulation hook (`MODE=bitstream`).
* **`BITSTREAM_ADDR != 0` (real silicon / bootloader deployment):** Preload the raw `39,316 B` `.bin` file into `OCTRAM` (e.g., `0x2000_0000` for SRAM demos, or `0x2180_0000` above the 24 MB weight arena for `yolo_full` / `llm_full`), then build firmware with:

```bash
# Small SRAM nets (bitstream placed at start of OCTRAM, 0x2000_0000):
make -C units/firmware/efpga_npu_demo/flex_net clean hex BITSTREAM_ADDR=0x20000000
make -C units/firmware/efpga_npu_demo/transformer_net clean hex BITSTREAM_ADDR=0x20000000

# Full pretrained OCTRAM nets (bitstream placed at 0x2180_0000 above the 24 MB model arena):
make -C units/firmware/efpga_npu_demo/yolo_full clean hex BITSTREAM_ADDR=0x21800000
make -C units/firmware/efpga_npu_demo/llm_full  clean hex BITSTREAM_ADDR=0x21800000
```

When built with `BITSTREAM_ADDR != 0`, `owas_efpga_boot()` / `owas_efpga_boot_ex()` automatically:
1. Decouples Slot 0 (`efpga_subsystem_decouple`).
2. Streams all **`9,829` 32-bit words (`39,316 B`)** from `BITSTREAM_ADDR` into `EFPGA_MGR->CONFIG_DATA` (`0xF000_0008`).
3. Verifies `EFPGA_MGR->CONFIG_COUNT` (`0xF000_000C`) incremented by exactly `9,829` words (fails immediately if truncated or padded with trailing zeroes).
4. Pulses soft-logic & NPU resets (`CFS->REG[0]` + `DEBUG_OUT[0]`), clears faults, configures 4 KB-aligned PMP Region 0 (RW) and optional Region 1 (RO), recouples Slot 0, and enables GPIO FIRQ interrupts.

> **OCTRAM Power-Up Delay on Silicon:** `OctalMemoryController_quad` holds `RESET#` low for 20 ms (`1,000,000` cycles at 50 MHz) after power-up while blocking AXI ready. Because NEORV32's XBUS times out after 4,096 stalled cycles, `yolo_full` and `llm_full` wait `OWAS_OCTRAM_INIT_CYCLES` (~22 ms) before their first `OCTRAM` access (skipped in sim via `SIM_FAST_OCTRAM=1` because `demo_tb.v` waits for `init_done` before releasing NEORV32).

---

## 3. DI-OWAS Platform Contract (`api/owas_efpga_npu.h`)

* **CPU**: 50 MHz NEORV32 (`rv32emc_zicsr_zifencei`, `ilp32e`), no caches (`fence` suffices for DMA ordering).
* **Memory Map**:
  * `SRAM0` `0x0000_0000` (16 KB): `.text` / `.rodata`
  * `SRAM1` `0x8000_0000` (16 KB): `.data` / `.bss` / stack (fast DMA arena for small nets)
  * `OCTRAM` `0x2000_0000` (64 MB): primary real-silicon home for `.bin` bitstreams and full pretrained models
  * `SPIRAM` `0x1000_0000` (2 MB): 1-bit SPI bridge — avoid for NPU DMA
  * `EFPGA_MGR` `0xF000_0000`: manager (`CONFIG_DATA` `0x008`, `CONFIG_COUNT` `0x00C`, `SLOT_CTRL` `0x1004`, `DEBUG_OUT` `0x1010`, PMP `0x1018..0x1024`)
  * `EFPGA_SLOT` `0xF100_0000`: soft-logic AXI4-Lite CSRs
  * `NEORV32_CFS->REG[0]` (`0xFFEB_0000`): active-HIGH resets (`bit 7` = `OCTRAM`, `bit 11` = `SLOT`, `bit 12` = `NPU`; `EFPGA_MGR->SLOT_RESET` is unmapped on DI-OWAS)
* **Bitstream Length**: Exact **`39,316` bytes (`9,829` words)** — never append trailing zero padding past the desync word (`0x00100000`), or `CONFIG_COUNT` verification fails.
* **Interrupt-Driven Completion (`WFI` Sleep)**: DI-OWAS routes `irq_cpu[15:0]` into NEORV32's interrupt-capable GPIO controller (`units/core_complex/src/rtl/core_complex_wrapper.vhd`), with pin 1 = `efpga_usr_irq_o[0]` (NPU done) and pin 0 = `efpga_fault_irq_o` (PMP/watchdog fault). `owas_efpga_boot()` installs a `GPIO_TRAP_CODE` FIRQ handler (`GPIO_TRIG_EDGE_RISING` on pin 1, `GPIO_TRIG_LEVEL_HIGH` on pin 0), and `owas_efpga_wait_done_irq()` halts the CPU in **`neorv32_cpu_sleep()` (`WFI`)** until the interrupt wakes it — zero busy-polling and zero AXI crossbar contention while waiting.

---

## 4. AXI4-Lite Register & Pointer Specification

Both soft-logics reconstruct full 32-bit AXI4 DMA addresses by combining upper bits from **`REG_ACT_BASE`** with the lower offset bits of the other base registers. Both drivers (`npu_flex_validate_layer()` / `npu_xfmr_validate_gemm()`) verify all alignment and window rules before writing hardware.

### 4.1 Flex CNN (`api/npu_flex_regs.h`, `api/npu_flex_driver.h`)

All 8 registers at `0xF100_0000..0xF100_001C` are **write-only** (do not read them; wait on `owas_efpga_wait_done_irq()`):

| Offset | Register | Stored Bits | Alignment | Shared Window (from `ACT_BASE`) |
| :--- | :--- | :--- | :--- | :--- |
| `0x00` | `REG_CONFIG` | Mode flags (`1X1`, `LUT`, `POOL_S2`, `POOL_S1`), `TOTAL_PASSES[18:8]`, geometry MSBs `[30:24]`, `START[1]` | — | — |
| `0x04` | `REG_ACT_BASE` | `[31:6]` | **64 B** | **Window owner (`[31:25]` & `[31:22]`)** |
| `0x08` | `REG_WEIGHT_BASE` | `[24:5]` | **32 B** | Same **32 MB** (`[31:25]`) |
| `0x0C` | `REG_OUT_BASE` | `[21:6]` | **64 B** | Same **4 MB** (`[31:22]`) |
| `0x10` | `REG_BIAS_BASE` | `[21:5]` | **32 B** | Same **4 MB** (`[31:22]`) |
| `0x14` | `REG_QUANT_BASE` | `[21:5]` | **32 B** | Same **4 MB** (`[31:22]`) |
| `0x18` | `REG_LUT_BASE` | `[21:8]` | **256 B** | Same **4 MB** (`[31:22]`) |
| `0x1C` | `REG_GEOM` | `TILE_X[3:0]`, `TILE_Y[7:4]`, `IMG_W[15:8]`, `IMG_H[23:16]`, `CIN[31:24]` | — | — |

### 4.2 Transformer / GEMM (`api/npu_xfmr_regs.h`, `api/npu_xfmr_driver.h`)

9 registers at `0xF100_0000..0xF100_0020` (`REG_CTRL` reads `{DONE[31], BUSY[30], 0}`; all others write-only):

| Offset | Register | Stored Bits | Alignment | Shared Window (from `ACT_BASE`) |
| :--- | :--- | :--- | :--- | :--- |
| `0x00` | `REG_CTRL` | Flags (`LUT`, `CAUSAL_MASK`, `ZERO_BIAS`, `SKIP_ACT_LOAD`, `ACC_CONT`, `COMPACT_M1`), `N_BLKS_M1`, `K_PASSES_M1`, `START[0]` | — | — |
| `0x04` | `REG_DIM_MN` | `[15:0] M`, `[31:16] N` | — | — |
| `0x08` | `REG_DIM_KTILE` | `K_VALID[7:0]`, `K_CHUNK_IDX[15:8]`, `TILE_M[23:16]`, `TILE_N[31:24]` | — | — |
| `0x0C` | `REG_ACT_BASE` | `[31:2]` | **4 B** | **Window owner (`[31:25]`)** |
| `0x10..0x20` | `REG_{WEIGHT,OUT,BIAS,QUANT,LUT}_BASE` | `[24:2]` (set `BIAS_BASE = 0` for `ZERO_BIAS`) | **4 B** | Same **32 MB** (`[31:25]`) |

---

## 5. Model Export, `.mem` / Header Generation, Keras vs. PyTorch & Custom Quantization Math

The hardened NPU requantizer (`npu_requantizer_lane.sv`) implements Google's TFLite/gemmlowp fixed-point affine requantization pipeline:

```text
out_i8 = clamp(((int64(psum) * int64(m0_i16) + round_half_away_from_zero) >> shift) + zp_i8, -128, 127)
```

where `m0_i16` is a signed 16-bit multiplier (positive values in `0..32767`, i.e., **15-bit Q15 mantissa**), `shift` is a 6-bit right shift (`0..47`), and `zp_i8` is a signed 8-bit zero point (`-128..127`).

### Why Keras/TFLite Works Out-of-the-Box While PyTorch Needs Custom Quantization Math

* **TensorFlow / Keras + `TFLiteConverter` (`flex_net/gen_net.py`):**
  * TFLite's built-in full-integer quantizer (`TFLITE_BUILTINS_INT8`) natively produces the **exact Google affine quantization scheme** our NPU executes: per-channel symmetric INT8 weights (`s_w[c]`), per-tensor INT8 activations (`s_in, zp_in`, `s_out, zp_out`), and INT32 biases.
  * Exporting a standard `tf.keras.Model` requires **zero custom quantization math**: extract tensors and scales from the TFLite flatbuffer, fold input zero points into biases (`b_f = b - zp_in * sum(w)`), and convert `(s_in * s_w) / s_out` to Q15 `(m0, shift)` via `npu_pack.compute_q15_from_scales()`.
  * **Expected `±1 LSB` rounding difference vs. TFLite CPU interpreter:** TFLite's reference CPU interpreter uses a **31-bit fixed-point multiplier** (`MultiplyByQuantizedMultiplier`), whereas our NPU uses a **15-bit Q15 multiplier (`0..32767`)** to save silicon area. When an element's scaled accumulator `psum * M` lands right next to a `.5` rounding tie boundary, the 15-bit vs. 31-bit mantissa truncation can flip rounding by **`±1 LSB`**. In `flex_net`, NPU hardware matches `npu_pack.ref_flex_conv()` **100% bit-exact (`0 LSB`)** and matches TFLite's CPU interpreter on **`153/200` elements exact / `200/200` within `±1 LSB` (`max_diff = 1 LSB`)**.
  * **Flex `3x3` border padding rule:** `flex.bin` pads `3x3` `SAME` borders with literal `0` (`8'd0`). Keep tensors feeding `3x3` Conv2D layers symmetrically quantized (`zp_in == 0`, e.g., symmetric input calibration or a symmetric activation such as `tanh` before a `3x3` layer). `1x1` Conv2D layers and all Transformer `Dense`/GEMM layers have no spatial padding and accept any asymmetric `zp_in` via bias folding.
* **PyTorch (`transformer_net/gen_net.py` & `gpt_chat/2_generate_chat_mem.py`):**
  * PyTorch does not natively export TFLite's fixed-point `MultiplyByQuantizedMultiplier` flatbuffer format or per-channel Q15 `(m0, shift)` shift-chain tables, so PyTorch pipelines require **explicit custom PTQ + hardware requantization math**:
    1. Run an FP32 calibration pass to record activation `(scale, zp)` ranges (symmetric or asymmetric, e.g., asymmetric after `F.gelu`).
    2. Compute per-channel symmetric INT8 weight scales `s_w[c] = max(|W[:, c]|) / 127` and quantize weights to `[-127, 127]`.
    3. Quantize biases to INT32 and fold input zero points: `b_f[c] = round(b[c] / (s_in * s_w[c])) - zp_in * sum_k(w_q[k, c])`.
    4. Convert `(s_in * s_w[c]) / s_out` to Q15 `(m0[c], shift[c])` via `npu_pack.compute_q15_from_scales()` and sample 256-entry activation LUTs directly from `F.gelu` / `F.silu`.
    5. Run `npu_pack.ref_xfmr_gemm()` to produce a **100% bit-exact (`0 LSB`)** hardware golden reference (in `transformer_net`, INT8 hardware output achieves `0.99982` cosine similarity vs. FP32 PyTorch).
* **Full Pretrained `.mem` Generation (`vendor/efpga_subsystem/TEST/GoldenReference/`):**
  * **Tiny-YOLOv2 (`yolo_tiny/1_prepare_image.py` + `2_generate_yolo_mem.py`):** Pure NumPy + built-in ONNX protobuf parser (auto-downloads `tinyyolov2-8.onnx` with SHA-256 verification), folds BatchNorm, calibrates per-channel Q15 scales + LeakyReLU(0.1) LUT, and writes 32-bit AXI4 `.mem` files ready for `OCTRAM`. `3_render_detections.py` renders bounding boxes from the dumped Layer 9 `.mem` output.
  * **15.7M Llama (`gpt_chat/1_prepare_prompt.py` + `2_generate_chat_mem.py`):** PyTorch SmoothQuant W8A8 exporter (auto-downloads `veyra-ai/Veyra2-Mango-15M-Instruct` Apache-2.0 from HuggingFace), writes 24 MB of packed weights/embeddings/SiLU LUTs/RMSNorm/RoPE/Exp tables as 32-bit AXI4 `.mem` files.

### Hardware Layouts (Handled Automatically by `tools/npu_pack.py`)

* **Quantizer shift chain:** Within each 8-channel block, quant words are stored in **reverse channel order (`ch 7..0`)**.
* **Flex activations:** `[C][ceil(H/4)][W_stride][4]` (`W_stride = next_pow2(W) >= 16`), 4 vertical pixels per 32-bit word.
* **Transformer matrices:** `[ceil(Cols/4)][M_stride][4]` (`M_stride = ceil(M/32)*32`, or `1` with `compact_m1`), 4 horizontal columns per 32-bit word.

Pre-generated `net_data.h` headers are checked in so C firmware builds require **neither TensorFlow nor PyTorch**. To self-test the NumPy packer or regenerate `net_data.h`:

```bash
python3 units/firmware/efpga_npu_demo/tools/npu_pack.py --self-test
python3 units/firmware/efpga_npu_demo/flex_net/gen_net.py          # requires tensorflow
python3 units/firmware/efpga_npu_demo/transformer_net/gen_net.py   # requires torch
```
