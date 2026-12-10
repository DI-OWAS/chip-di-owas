# DI-OWAS Bare-Metal eFPGA Transformer / GEMM Accelerator Demo (8x16x8 Linear + GELU LUT)

# Target DI-OWAS NEORV32 ISA / ABI (RV32EMC, 16-register E ABI)
MARCH = rv32emc_zicsr_zifencei
MABI  = ilp32e

# Override the default RISC-V GCC prefix (e.g., RISCV_PREFIX=riscv64-zephyr-elf-)
RISCV_PREFIX ?= riscv-none-elf-

# Optimize for code size so firmware + golden vectors fit comfortably inside 16 KB SRAM0
EFFORT = -Os

# Optional build knobs:
#   SIM_FAST_UART=1       Use 2,500,000 baud instead of 19,200 baud for fast RTL simulation
#   BITSTREAM_ADDR=0x...  Stream 39,316 B transformer.bin from memory (e.g. 0x20000000 in OCTRAM);
#                         0 = skip streaming (fast RTL harness or TB-preloaded real fabric)
SIM_FAST_UART  ?= 0
BITSTREAM_ADDR ?= 0

EFPGA_HAL_DIR = ../../../vendor/efpga_subsystem/HAL

APP_SRC += \
$(wildcard ./*.c) \
$(wildcard ../hal/src/*.c) \
$(EFPGA_HAL_DIR)/efpga_subsystem_hal.c

APP_INC += \
-I . \
-I ../hal/inc \
-I $(EFPGA_HAL_DIR)

# Fit strictly inside DI-OWAS on-chip SRAM0 (16 KB @ 0x00000000) and SRAM1 (16 KB @ 0x80000000)
USER_FLAGS += \
-DSIM_FAST_UART=$(SIM_FAST_UART) \
-DBITSTREAM_ADDR=$(BITSTREAM_ADDR)U \
-Wl,--defsym,__neorv32_rom_size=16k \
-Wl,--defsym,__neorv32_rom_base=0x00000000 \
-Wl,--defsym,__neorv32_ram_size=16k \
-Wl,--defsym,__neorv32_ram_base=0x80000000 \
-Wl,--defsym,__neorv32_heap_size=0

NEORV32_HOME ?= ../../../vendor/neorv32
include $(NEORV32_HOME)/sw/common/common.mk
