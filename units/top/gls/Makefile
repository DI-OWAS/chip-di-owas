# SPDX-FileCopyrightText: 2026 DI-OWAS team
# SPDX-License-Identifier: Apache-2.0

# Gate-level simulation of single diowas_top instances (iverilog).
#   make sim_gl_inst [options]  in units/top (runs gl_inst)
#   make <target> [options]     here
#
#   gl_inst       RTL with the pad ring, the GL_INST instances as gate-level netlists
#                 (default: the AXI interconnect), see sim_gl_inst.py
#   gl_netlists   only synthesize the netlists
#   clean_gl      remove the build files
#
# Options:
#   GL_INST="<inst> .."   instances of diowas_top to simulate at gate level
#   CMOS5L_PDK=<dir>      SG13CMOS5L PDK (default: PDK_ROOT, else the ciel install)
#   WAVEDUMP=1            dump all signals to diowas_tb.vcd (large)

GL_TARGETS := help_gl gl_inst gl_netlists clean_gl

ifneq ($(wildcard sim_gl_inst.py),)
# Called in gls/: the file lists of ../Makefile are relative to units/top, run from there.
.PHONY: $(GL_TARGETS)
$(GL_TARGETS):
	@$(MAKE) --no-print-directory -C .. -f gls/Makefile $@
else

include Makefile
.DEFAULT_GOAL := help_gl

GLS   := gls
BUILD := $(GLS)/build

CMOS5L_PDK ?= $(firstword $(wildcard $(PDK_ROOT)/ihp-sg13cmos5l $(HOME)/.ciel/ihp-sg13/ihp-sg13cmos5l))
MODELS_IO    := $(CMOS5L_PDK)/libs.ref/sg13cmos5l_io/verilog/*.v
MODELS_CELLS := $(addprefix $(CMOS5L_PDK)/libs.ref/sg13cmos5l_stdcell/verilog/,sg13cmos5l_udp.v sg13cmos5l_stdcell.v)
MODELS_SRAM  := $(filter %/sg13g2_sram/verilog/*.v,$(FILES_RTL))

.PHONY: $(GL_TARGETS) pdk_check axi_patch_check FORCE

GL_INST ?= axi_crossbar_inst axil_interconnect_inst axi_lite_bridge axi_lite_bridge_spiram
GL_INST_TOP      := $(BUILD)/gl_inst_diowas_top.v
GL_INST_NETLISTS := $(foreach i,$(GL_INST),$(BUILD)/$(i)_gl.v)
GL_INST_DEFINES  := IHP_CMOS5L
GL_INST_LIB      := $(CMOS5L_PDK)/libs.ref/sg13cmos5l_stdcell/lib/sg13cmos5l_stdcell_typ_1p20V_25C.lib
# RTL that sim_gl_inst.py elaborates, the eFPGA and the SRAMs are black boxes there
GL_INST_RTL      := $(filter-out $(RTL_EFPGA) $(MODELS_SRAM),$(FILES_RTL))
GL_INST_BLACKBOX := ../../vendor/efpga_subsystem/MACROS/efpga_subsystem_top/efpga_subsystem_top.v
GL_INST_ENV = GL_INST_RTL="$(GL_INST_RTL)" GL_INST_SRAM="$(MODELS_SRAM)" GL_INST_BLACKBOX="$(GL_INST_BLACKBOX)" \
  GL_INST_DEFINES="$(GL_INST_DEFINES)" GL_INST_LIB="$(GL_INST_LIB)"

pdk_check:
	@test -d "$(CMOS5L_PDK)/libs.ref" || \
	  (echo "SG13CMOS5L PDK not found, set CMOS5L_PDK to the ihp-sg13cmos5l directory"; exit 1)

# The netlists use vendor/verilog-axi directly (git status hides its changes).
axi_patch_check:
	@git -C ../../vendor/verilog-axi apply --check -R $(CURDIR)/verilog-axi.patch 2>/dev/null || \
	  (echo "verilog-axi.patch is not applied to vendor/verilog-axi: run make patch"; exit 1)

$(BUILD)/%_gl.v: $(GLS)/sim_gl_inst.py $(wildcard $(GL_INST_RTL) $(MODELS_SRAM) $(GL_INST_BLACKBOX) $(GL_INST_LIB)) \
  | pdk_check axi_patch_check vhdl_to_verilog
	@$(GL_INST_ENV) $(GLS)/sim_gl_inst.py synth $* $@

gl_netlists: $(GL_INST_NETLISTS)

# always rewritten: GL_INST can change without RTL_TOP changing
$(GL_INST_TOP): $(GLS)/sim_gl_inst.py $(RTL_TOP) FORCE
	$(GLS)/sim_gl_inst.py top $@ $(GL_INST)

FILES_GL_INST = $(FILES_SIM) $(GL_INST_TOP) $(filter-out $(RTL_TOP),$(FILES_RTL_SIM)) \
  $(GL_INST_NETLISTS) $(MODELS_CELLS) $(RTL_TOP_ASIC) $(MODELS_IO)

gl_inst: pdk_check vhdl_to_verilog $(RTL_AXI_SIM) $(GL_INST_NETLISTS) $(GL_INST_TOP)
	@echo "Compiling gl_inst (iverilog) ..."
	@iverilog $(SIM_DEFINES) $(addprefix -D,$(GL_INST_DEFINES)) -g2012 -s diowas_top_tb -I $(INC_SIM) -o $(BUILD)/gl_inst.sim $(FILES_GL_INST)
	@echo "Running gl_inst, log: $(BUILD)/gl_inst.log ..."
	@vvp -n -l $(BUILD)/gl_inst.log $(BUILD)/gl_inst.sim > /dev/null
	@grep -F '[TB] Simulation successful!' $(BUILD)/gl_inst.log

clean_gl:
	rm -rf $(BUILD)

help_gl:
	@sed -n '/^[^#]/q;/^# SPDX/d;s/^# \{0,1\}//p' $(GLS)/Makefile

endif
