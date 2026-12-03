# ============================================================
# MYRTUS DSP - Vitis HLS 2024.2
# C Simulation
# ============================================================

set C_PRJ_PATH "./src"

# Project creation
open_project -reset prj_MYRTUS_DSP

# Design sources
add_files $C_PRJ_PATH/emg_dsp.cpp
add_files $C_PRJ_PATH/emg_dsp.h

add_files $C_PRJ_PATH/emg_notch_fixed.cpp
add_files $C_PRJ_PATH/emg_notch_fixed.h

add_files $C_PRJ_PATH/emg_lowpass_fixed.cpp
add_files $C_PRJ_PATH/emg_lowpass_fixed.h

# Testbench
add_files -tb $C_PRJ_PATH/tb_emg_dsp.cpp

# Real EMG recordings used by the testbench
add_files -tb $C_PRJ_PATH/emg_raw_input.csv
add_files -tb $C_PRJ_PATH/emg_process_output_float.csv

# Top-level function
set_top top_module

# HLS solution - KV260
open_solution -reset solution1 -flow_target vivado

set_part {xck26-sfvc784-2LV-c}

# 230 MHz approximately, matching the existing PL clock
create_clock -period 4.35 -name default

# ============================================================
# C SIMULATION
# ============================================================

csim_design

# ============================================================
# SYNTHESIS
# ============================================================

csynth_design

# ============================================================
# CO-SIMULATION
# ============================================================

#cosim_design

# ============================================================
# EXPORT DESIGN
# ============================================================

export_design -rtl verilog -format ip_catalog -ipname MYRTUS_DSP_IP

exit
