# DI-OWAS Bare-Metal Full 15.7M Llama Chatbot Firmware (OCTRAM + Transformer NPU)

MARCH = rv32emc_zicsr_zifencei
MABI  = ilp32e
RISCV_PREFIX ?= riscv-none-elf-
EFFORT = -Os

SIM_FAST_UART   ?= 0
SIM_FAST_OCTRAM ?= 0
BITSTREAM_ADDR  ?= 0
BITSTREAM_BYTES ?= 0
MAX_NEW_TOKENS  ?= 0

EFPGA_HAL_DIR = ../../../../vendor/efpga_subsystem/HAL
NPU_API_DIR   = ../api

APP_SRC += \
$(wildcard ./*.c) \
$(wildcard ../../hal/src/*.c) \
$(EFPGA_HAL_DIR)/efpga_subsystem_hal.c

APP_INC += \
-I . \
-I ../../hal/inc \
-I $(EFPGA_HAL_DIR) \
-I $(NPU_API_DIR)

USER_FLAGS += \
-DSIM_FAST_UART=$(SIM_FAST_UART) \
-DSIM_FAST_OCTRAM=$(SIM_FAST_OCTRAM) \
-DBITSTREAM_ADDR=$(BITSTREAM_ADDR)U \
-DBITSTREAM_BYTES=$(BITSTREAM_BYTES)U \
-DMAX_NEW_TOKENS=$(MAX_NEW_TOKENS)U \
-Wl,--defsym,__neorv32_rom_size=16k \
-Wl,--defsym,__neorv32_rom_base=0x00000000 \
-Wl,--defsym,__neorv32_ram_size=16k \
-Wl,--defsym,__neorv32_ram_base=0x80000000 \
-Wl,--defsym,__neorv32_heap_size=0

NEORV32_HOME ?= ../../../../vendor/neorv32
include $(NEORV32_HOME)/sw/common/common.mk
