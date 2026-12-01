# Use this makefile to configure all relevant CPU / compiler options
# as these cannot be set by Eclipse (since this is a makefile-based project).

# Override the default CPU ISA
MARCH = rv32emc_zicsr_zifencei
MABI = ilp32e

# Override the default RISC-V GCC prefix
RISCV_PREFIX ?= riscv-none-elf-

# Override default optimization goal
EFFORT = -Os

# Additional sources
APP_SRC += \
$(wildcard ./*.c) \
$(wildcard ../hal/src/*.c) \
../../../vendor/efpga_subsystem/HAL/efpga_subsystem_hal.c

APP_INC += \
-I . \
-I ../hal/inc \
-I ../../../vendor/efpga_subsystem/HAL

# Adjust processor memory base/size (DI-OWAS SRAM0 @ 0x00000000, SRAM1 @ 0x80000000, 16 KB each)
USER_FLAGS += \
-Wl,--defsym,__neorv32_rom_size=16k \
-Wl,--defsym,__neorv32_rom_base=0x00000000 \
-Wl,--defsym,__neorv32_ram_size=16k \
-Wl,--defsym,__neorv32_ram_base=0x80000000 \
-ggdb -gdwarf-3

# Set path to NEORV32 root directory
NEORV32_HOME ?= ../../../vendor/neorv32
include $(NEORV32_HOME)/sw/common/common.mk

# Generate and install TB-compatible MEM file
sim_image: exe
	xxd -p -c 4 neorv32_exe.bin > boot_image.mem
	cp -f boot_image.mem ../../top/src/sim/.
