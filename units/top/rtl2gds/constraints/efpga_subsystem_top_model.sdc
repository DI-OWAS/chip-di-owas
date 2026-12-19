# SPDX-FileCopyrightText: 2026 DI-OWAS team
# SPDX-License-Identifier: Apache-2.0
#
# Timing model constraints of the efpga_subsystem_top macro, source after the clocks.
# The macro is timed from its .lib (no netlist + SPEF in MACROS). Its per-corner model SDC sets the early
# clock-to-out of the outputs for the corners mapped to its view.

set FABRIC_INSTANCE diowas_top_i/efpga_subsystem_top_inst
set FABRIC_CORNER_MAP {nom_fast_1p32V_m40C fast nom_typ_1p20V_25C typ nom_slow_1p08V_125C slow}
set _efpga_model_dir $::env(DESIGN_DIR)/../../../../vendor/efpga_subsystem/MACROS/efpga_subsystem_top/views/fabric_timing_sdc

if {[llength [info commands ::sta::scenes]]} {
    set _efpga_corners [lmap scene [::sta::scenes] {get_name $scene}]
} else {
    set _efpga_corners [lmap view [::sta::corners] {$view name}]
}
if {![llength $_efpga_corners]} {
    puts "WARNING: no timing corners defined, eFPGA macro model SDC not applied"
}
foreach _efpga_corner $_efpga_corners {
    if {![dict exists $FABRIC_CORNER_MAP $_efpga_corner]} {
        error "Corner $_efpga_corner is not in FABRIC_CORNER_MAP"
    }
    set _efpga_sdc $_efpga_model_dir/$_efpga_corner/efpga_subsystem_top__$_efpga_corner.sdc
    puts "eFPGA macro model SDC: corner $_efpga_corner, $_efpga_sdc"
    source $_efpga_sdc
}
unset _efpga_model_dir _efpga_corners
