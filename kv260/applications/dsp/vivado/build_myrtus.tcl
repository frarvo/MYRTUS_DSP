# =============================================================================
# build_myrtus.tcl - Vivado 2024.2 batch flow for MYRTUS_DSP_IP on the KV260
#
# Stage 3 (block design) and Stage 4 (synthesis, implementation, timing, bitstream).
# Built from template.tcl (decision D8). Changes for MYRTUS:
#   - IP, stream width, pin names and addresses set for MYRTUS_DSP_IP;
#   - USE_AXILITE = 0: the IP has no AXI4-Lite port (ap_ctrl_none);
#   - one master script with modes full | bd | impl (decision D9);
#   - every connection is read back and checked (verify_bd);
#   - a CRITICAL WARNING, a failed run or a missing bitstream stops the script;
#   - timing is gated on setup and hold slack, not only on the reports existing.
#
# Usage (Vivado 2024.2, Windows; run from any folder):
#   vivado -mode batch -nojournal -source build_myrtus.tcl -tclargs bd    (Stage 3, default)
#   vivado -mode batch -nojournal -source build_myrtus.tcl -tclargs full  (Stages 3 and 4)
#   vivado -mode batch -nojournal -source build_myrtus.tcl -tclargs impl  (Stage 4 only;
#                                                  needs a previous full run in BUILD_ROOT)
#
# Results: the Vivado project and all build files go to BUILD_ROOT, a local folder.
# The Vitis HLS project is read (IP_REPO) and never written.
# Each stage prints "STAGEn RESULT: PASS" or "STAGEn RESULT: FAIL - <reason>".
# =============================================================================


# =============================================================================
# 0. User settings
# =============================================================================

set SCRIPT_DIR [file dirname [file normalize [info script]]]

# --- Device and board ---------------------------------------------------------
set PART          xck26-sfvc784-2LV-c
set BOARD_PATTERN *kv260_som*

# --- User IP (read only) ------------------------------------------------------
# IP_REPO: the IP that Vitis HLS exported (export_design -format ip_catalog). In the classic
#          project layout it is <project>/<solution>/impl/ip. The folder is relative to this
#          script: <dsp>/vivado/ -> <dsp>/vitis_hls/prj_MYRTUS_DSP/...
set IP_REPO      [file normalize [file join $SCRIPT_DIR .. vitis_hls prj_MYRTUS_DSP solution1 impl ip]]
set IP_VLNV      xilinx.com:hls:MYRTUS_DSP_IP:1.0
set IP_INST      MYRTUS_DSP_IP_0
set IP_CLK_PIN   ap_clk
set IP_RSTN_PIN  ap_rst_n          ;# active low, synchronous (RTGEN 206-101)
set STREAM_WIDTH 32                ;# TDATA is [31:0] (top_module.v)
set USE_AXILITE  0                 ;# no AXI4-Lite port on this IP

# --- PL clock -----------------------------------------------------------------
# D10: 100 MHz for the first build. The HLS target is 4.35 ns (about 230 MHz). The
# frequency is a Stage 4 decision, made from the timing report.
set PL_MHZ       100

# --- Address map (same values as the VPA design and pl_vpa.dtsi) --------------
set ADDR_DMA0    0xA0000000        ;# axi_dma_0 registers (MM2S, DDR -> IP)
set ADDR_DMA1    0xA0010000        ;# axi_dma_1 registers (S2MM, IP -> DDR)
set ADDR_IP      0xA0020000        ;# unused: USE_AXILITE = 0
set ADDR_RANGE   0x10000

# --- Names and build folders --------------------------------------------------
set PRJ_NAME     myrtus_system
set BD_NAME      system_bd
# Local disk, not the network share. Vivado writes many files and is slow on network paths.
set BUILD_ROOT   [file join $::env(LOCALAPPDATA) MYRTUS_stage3]
set PRJ_DIR      [file join $BUILD_ROOT vivado]
set OUT_DIR      [file join $BUILD_ROOT results]
set JOBS         4

# --- Mode ---------------------------------------------------------------------
# bd   : Stage 3 only. Project, block design, connection checks. No synthesis.
# full : Stage 3, then Stage 4 (synthesis, implementation, reports, bitstream, outputs).
# impl : Stage 4 only. Reuses the project from a previous full run. Checks that the
#        synthesis run is complete before implementation starts.
set MODE [expr {[llength $argv] > 0 ? [lindex $argv 0] : "bd"}]
if {$MODE ni {full bd impl}} { error "MODE must be full, bd or impl (got '$MODE')" }

if {![file isdirectory $IP_REPO]} { error "IP_REPO not found: $IP_REPO" }
if {![file exists [file join $IP_REPO component.xml]]} { error "component.xml not in $IP_REPO" }
if {$USE_AXILITE ni {0 1}} { error "USE_AXILITE must be 0 or 1" }
if {$STREAM_WIDTH ni {8 16 32 64 128 256 512 1024}} { error "Unsupported STREAM_WIDTH: $STREAM_WIDTH" }


# =============================================================================
# 1. Helpers
# =============================================================================

# A check that prints its result and stops the stage when it fails.
proc check {what ok detail} {
    if {!$ok} { error "check failed: $what ($detail)" }
    puts "CHECK ok: $what ($detail)"
}

# Full VLNV of a catalog IP in the latest version the running Vivado offers. Nothing is
# hard-coded, so a newer IP version is picked up. [VERSION] Check the printed versions in the log.
proc latest_vlnv {pattern} {
    set defs [lsort -dictionary [get_ipdefs -all $pattern]]
    if {[llength $defs] == 0} { error "IP not in catalog: $pattern" }
    return [lindex $defs end]
}

# Interface pin of a cell, selected by bus type (axis, aximm) and direction (Master, Slave).
# The IP must have exactly one interface of each requested kind.
proc intf_pin {cell bus mode} {
    set pins [get_bd_intf_pins -of_objects [get_bd_cells $cell] \
                  -filter "VLNV =~ *:${bus}_rtl:* && MODE == $mode"]
    if {[llength $pins] != 1} {
        error "$cell: expected one $bus $mode interface, found [llength $pins]"
    }
    return [lindex $pins 0]
}

# "cell/pin" name of a pin, the form used in the expected connection lists.
proc pinpath {p} {
    return "[get_property NAME [get_bd_cells -of_objects $p]]/[get_property NAME $p]"
}

# Sorted "cell/pin" names of every pin on the net of p ("intf" = interface net, "pin" = signal
# net). An empty list means p is not connected.
proc net_peers {kind p} {
    if {$kind eq "intf"} {
        set nets [get_bd_intf_nets -quiet -of_objects $p]
        set cmd  get_bd_intf_pins
    } else {
        set nets [get_bd_nets -quiet -of_objects $p]
        set cmd  get_bd_pins
    }
    if {[llength $nets] == 0} { return {} }
    set names {}
    foreach q [$cmd -quiet -of_objects $nets] { lappend names [pinpath $q] }
    return [lsort $names]
}

# (name, offset) of every segment mapped in one master address space.
# OFFSET belongs to this mapping (SEG_<cell>_Reg), not to the slave segment. On the first
# Vivado 2024.2 run, get_property OFFSET on axi_dma_0/S_AXI_LITE/Reg was empty, although
# assign_bd_address had placed the segment at the forced address.
# [NEEDS-CHECK] get_bd_addr_segs -of_objects on an address space, and the SEG_<cell>_Reg name,
# are assumed for 2024.2. The check detail prints the names Vivado returns.
proc space_segments {space} {
    set r {}
    foreach seg [get_bd_addr_segs -of_objects [get_bd_addr_spaces $space]] {
        lappend r [list [get_property NAME $seg] [get_property OFFSET $seg]]
    }
    return $r
}

# True when a read-back offset equals the expected one. Offsets may come back as hex or
# decimal text, with or without underscores. An empty value never matches.
proc same_address {got want} {
    set g [string map {_ ""} $got]
    if {$g eq ""} { return 0 }
    if {[catch {expr {$g == $want}} res]} { return 0 }
    return $res
}

# wait_on_run returns also when a run fails: stop unless the run completed.
proc check_run {run} {
    set status   [get_property STATUS   [get_runs $run]]
    set progress [get_property PROGRESS [get_runs $run]]
    if {$progress ne "100%" || [string match -nocase "*error*" $status] || [string match -nocase "*failed*" $status]} {
        error "$run did not complete: $status"
    }
}

# Critical warnings are not allowed in any stage. Counted since the session started.
# [NEEDS-CHECK] get_msg_config -count -severity is assumed for 2024.2.
proc check_criticals {stage} {
    set n [get_msg_config -count -severity {CRITICAL WARNING}]
    check "no CRITICAL WARNING after $stage" [expr {$n == 0}] "$n found"
}

# Runs a stage. On failure the reason is printed and Vivado exits with status 1.
proc run_stage {name body} {
    if {[catch {uplevel 1 $body} err]} {
        puts "$name RESULT: FAIL - $err"
        exit 1
    }
    puts "$name RESULT: PASS"
}


# =============================================================================
# 2. Stage 3: project, block design, connection checks
# =============================================================================

proc make_project {} {
    global PRJ_DIR PRJ_NAME PART BOARD_PATTERN IP_REPO IP_VLNV
    file mkdir $PRJ_DIR
    # -force: every launch starts from a new project in PRJ_DIR
    create_project -force $PRJ_NAME $PRJ_DIR -part $PART

    # Board files give the PS preset (DDR, MIO, clocks) and are recorded in the .xsa.
    set board [lindex [lsort -dictionary [get_board_parts -quiet -latest_file_version $BOARD_PATTERN]] end]
    if {$board eq ""} { error "No board files matching '$BOARD_PATTERN': install them from the Vivado Store" }
    set_property board_part $board [current_project]

    set_property ip_repo_paths [list $IP_REPO] [current_project]
    update_ip_catalog -rebuild
    if {[llength [get_ipdefs -all $IP_VLNV]] == 0} { error "IP $IP_VLNV not found in $IP_REPO" }

    # Catalog versions used by this build. [VERSION] Compare with the 2024.2 values.
    puts "CATALOG: board part $board"
    puts "CATALOG: IP $IP_VLNV"
    puts "CATALOG: zynq_ultra_ps_e [latest_vlnv xilinx.com:ip:zynq_ultra_ps_e:*]"
    puts "CATALOG: axi_dma [latest_vlnv xilinx.com:ip:axi_dma:*]"
    puts "CATALOG: smartconnect [latest_vlnv xilinx.com:ip:smartconnect:*]"
    puts "CATALOG: proc_sys_reset [latest_vlnv xilinx.com:ip:proc_sys_reset:*]"
}

proc make_bd {} {
    global BD_NAME IP_INST IP_VLNV IP_CLK_PIN IP_RSTN_PIN STREAM_WIDTH USE_AXILITE PL_MHZ
    global ADDR_DMA0 ADDR_DMA1 ADDR_RANGE OUT_DIR

    create_bd_design $BD_NAME

    # --- PS. The board preset loads DDR, MIO and clocks from the board files.
    set ps [create_bd_cell -type ip -vlnv [latest_vlnv xilinx.com:ip:zynq_ultra_ps_e:*] zynq_ultra_ps_e_0]
    apply_bd_automation -rule xilinx.com:bd_rule:zynq_ultra_ps_e -config {apply_board_preset "1"} $ps
    # M_AXI_HPM0_FPD: the processor writes the PL registers through it.
    # S_AXI_HPC0_FPD: the DMAs reach DDR through it (D13: HPC0 as in template.tcl).
    # IRQ0 off: the driver polls the DMA status registers.
    # PL0 clock: pl_clk0 at PL_MHZ, the clock of the whole PL.
    set_property -dict [list \
        CONFIG.PSU__USE__M_AXI_GP0 {1} \
        CONFIG.PSU__USE__M_AXI_GP1 {0} \
        CONFIG.PSU__USE__M_AXI_GP2 {0} \
        CONFIG.PSU__MAXIGP0__DATA_WIDTH {128} \
        CONFIG.PSU__USE__S_AXI_GP0 {1} \
        CONFIG.PSU__SAXIGP0__DATA_WIDTH {128} \
        CONFIG.PSU__USE__IRQ0 {0} \
        CONFIG.PSU__FPGA_PL0_ENABLE {1} \
        CONFIG.PSU__CRL_APB__PL0_REF_CTRL__FREQMHZ $PL_MHZ \
    ] $ps

    # --- AXI DMA, one per direction, direct register mode (no scatter-gather)
    set VLNV_DMA [latest_vlnv xilinx.com:ip:axi_dma:*]
    set dma_mm_width [expr {$STREAM_WIDTH < 32 ? 32 : $STREAM_WIDTH}]
    set dma_common [list \
        CONFIG.c_include_sg {0} \
        CONFIG.c_sg_include_stscntrl_strm {0} \
        CONFIG.c_sg_length_width {26} \
        CONFIG.c_addr_width {64} \
    ]
    set dma0 [create_bd_cell -type ip -vlnv $VLNV_DMA axi_dma_0]
    set_property -dict [concat $dma_common [list \
        CONFIG.c_include_mm2s {1} \
        CONFIG.c_include_s2mm {0} \
        CONFIG.c_m_axi_mm2s_data_width $dma_mm_width \
        CONFIG.c_m_axis_mm2s_tdata_width $STREAM_WIDTH \
        CONFIG.c_mm2s_burst_size {16} \
    ]] $dma0
    set dma1 [create_bd_cell -type ip -vlnv $VLNV_DMA axi_dma_1]
    set_property -dict [concat $dma_common [list \
        CONFIG.c_include_mm2s {0} \
        CONFIG.c_include_s2mm {1} \
        CONFIG.c_m_axi_s2mm_data_width $dma_mm_width \
        CONFIG.c_s_axis_s2mm_tdata_width $STREAM_WIDTH \
        CONFIG.c_s2mm_burst_size {16} \
    ]] $dma1

    # --- The user IP (the packaged HLS component)
    create_bd_cell -type ip -vlnv $IP_VLNV $IP_INST

    # --- Interconnect: SmartConnect converts AXI4 to AXI4-Lite and adapts widths
    set VLNV_SMC [latest_vlnv xilinx.com:ip:smartconnect:*]
    set smc_data [create_bd_cell -type ip -vlnv $VLNV_SMC axi_smc_data]
    set_property -dict [list CONFIG.NUM_SI {2} CONFIG.NUM_MI {1}] $smc_data
    set smc_ctrl [create_bd_cell -type ip -vlnv $VLNV_SMC axi_smc_ctrl]
    set_property -dict [list CONFIG.NUM_SI {1} CONFIG.NUM_MI [expr {$USE_AXILITE ? 3 : 2}]] $smc_ctrl

    # --- Reset: proc_sys_reset makes the active-low peripheral reset for pl_clk0
    create_bd_cell -type ip -vlnv [latest_vlnv xilinx.com:ip:proc_sys_reset:*] rst_pl0

    # --- Data path: DDR -> axi_dma_0 -> user IP -> axi_dma_1 -> DDR
    connect_bd_intf_net [get_bd_intf_pins axi_dma_0/M_AXIS_MM2S] [intf_pin $IP_INST axis Slave]
    connect_bd_intf_net [intf_pin $IP_INST axis Master]          [get_bd_intf_pins axi_dma_1/S_AXIS_S2MM]
    connect_bd_intf_net [get_bd_intf_pins axi_dma_0/M_AXI_MM2S]  [get_bd_intf_pins axi_smc_data/S00_AXI]
    connect_bd_intf_net [get_bd_intf_pins axi_dma_1/M_AXI_S2MM]  [get_bd_intf_pins axi_smc_data/S01_AXI]
    connect_bd_intf_net [get_bd_intf_pins axi_smc_data/M00_AXI]  [get_bd_intf_pins zynq_ultra_ps_e_0/S_AXI_HPC0_FPD]

    # --- Control path: PS -> registers
    connect_bd_intf_net [get_bd_intf_pins zynq_ultra_ps_e_0/M_AXI_HPM0_FPD] [get_bd_intf_pins axi_smc_ctrl/S00_AXI]
    connect_bd_intf_net [get_bd_intf_pins axi_smc_ctrl/M00_AXI] [get_bd_intf_pins axi_dma_0/S_AXI_LITE]
    connect_bd_intf_net [get_bd_intf_pins axi_smc_ctrl/M01_AXI] [get_bd_intf_pins axi_dma_1/S_AXI_LITE]
    if {$USE_AXILITE} {
        connect_bd_intf_net [get_bd_intf_pins axi_smc_ctrl/M02_AXI] [intf_pin $IP_INST aximm Slave]
    }

    # --- Clock: one domain for the whole PL. The IP clock is ap_clk.
    connect_bd_net [get_bd_pins zynq_ultra_ps_e_0/pl_clk0] \
        [get_bd_pins zynq_ultra_ps_e_0/maxihpm0_fpd_aclk] \
        [get_bd_pins zynq_ultra_ps_e_0/saxihpc0_fpd_aclk] \
        [get_bd_pins rst_pl0/slowest_sync_clk] \
        [get_bd_pins axi_dma_0/s_axi_lite_aclk] [get_bd_pins axi_dma_0/m_axi_mm2s_aclk] \
        [get_bd_pins axi_dma_1/s_axi_lite_aclk] [get_bd_pins axi_dma_1/m_axi_s2mm_aclk] \
        [get_bd_pins axi_smc_data/aclk] [get_bd_pins axi_smc_ctrl/aclk] \
        [get_bd_pins $IP_INST/$IP_CLK_PIN]

    # --- Reset: pl_resetn0 from the PS -> proc_sys_reset -> peripheral_aresetn (active low)
    connect_bd_net [get_bd_pins zynq_ultra_ps_e_0/pl_resetn0] [get_bd_pins rst_pl0/ext_reset_in]
    connect_bd_net [get_bd_pins rst_pl0/peripheral_aresetn] \
        [get_bd_pins axi_dma_0/axi_resetn] [get_bd_pins axi_dma_1/axi_resetn] \
        [get_bd_pins axi_smc_data/aresetn] [get_bd_pins axi_smc_ctrl/aresetn] \
        [get_bd_pins $IP_INST/$IP_RSTN_PIN]

    # --- Addresses: the DMA registers at fixed addresses, the rest assigned automatically
    set ps_data [get_bd_addr_spaces zynq_ultra_ps_e_0/Data]
    assign_bd_address -offset $ADDR_DMA0 -range $ADDR_RANGE -target_address_space $ps_data \
        [get_bd_addr_segs axi_dma_0/S_AXI_LITE/Reg] -force
    assign_bd_address -offset $ADDR_DMA1 -range $ADDR_RANGE -target_address_space $ps_data \
        [get_bd_addr_segs axi_dma_1/S_AXI_LITE/Reg] -force
    assign_bd_address

    # Design rule check: unconnected pins, width and clock mismatches, address conflicts.
    validate_bd_design
    check_criticals "block design validation"
    verify_bd
    save_bd_design

    file mkdir $OUT_DIR
    write_bd_tcl -force [file join $OUT_DIR ${BD_NAME}.tcl]
}

# Reads the connections back from the block design and compares them with the expected
# ones. A connection that was not made, or was made to the wrong pin, stops the stage.
proc verify_bd {} {
    global IP_INST IP_CLK_PIN IP_RSTN_PIN ADDR_DMA0 ADDR_DMA1

    # 1. Stream data path: each stream has exactly its two endpoints
    check "raw_in stream (DMA0 -> IP)" \
        [expr {[net_peers intf [intf_pin $IP_INST axis Slave]] eq [lsort [list axi_dma_0/M_AXIS_MM2S $IP_INST/raw_in]]}] \
        [net_peers intf [intf_pin $IP_INST axis Slave]]
    check "processed_out stream (IP -> DMA1)" \
        [expr {[net_peers intf [intf_pin $IP_INST axis Master]] eq [lsort [list axi_dma_1/S_AXIS_S2MM $IP_INST/processed_out]]}] \
        [net_peers intf [intf_pin $IP_INST axis Master]]

    # 2. Memory path: DMA masters -> SmartConnect -> PS HP port
    check "DMA0 memory master" \
        [expr {[net_peers intf [get_bd_intf_pins axi_dma_0/M_AXI_MM2S]] eq [lsort [list axi_dma_0/M_AXI_MM2S axi_smc_data/S00_AXI]]}] \
        [net_peers intf [get_bd_intf_pins axi_dma_0/M_AXI_MM2S]]
    check "DMA1 memory master" \
        [expr {[net_peers intf [get_bd_intf_pins axi_dma_1/M_AXI_S2MM]] eq [lsort [list axi_dma_1/M_AXI_S2MM axi_smc_data/S01_AXI]]}] \
        [net_peers intf [get_bd_intf_pins axi_dma_1/M_AXI_S2MM]]
    check "PS HP port" \
        [expr {[net_peers intf [get_bd_intf_pins axi_smc_data/M00_AXI]] eq [lsort [list axi_smc_data/M00_AXI zynq_ultra_ps_e_0/S_AXI_HPC0_FPD]]}] \
        [net_peers intf [get_bd_intf_pins axi_smc_data/M00_AXI]]

    # 3. Control path: PS -> SmartConnect -> DMA registers
    check "PS control port" \
        [expr {[net_peers intf [get_bd_intf_pins zynq_ultra_ps_e_0/M_AXI_HPM0_FPD]] eq [lsort [list zynq_ultra_ps_e_0/M_AXI_HPM0_FPD axi_smc_ctrl/S00_AXI]]}] \
        [net_peers intf [get_bd_intf_pins zynq_ultra_ps_e_0/M_AXI_HPM0_FPD]]
    check "DMA0 registers" \
        [expr {[net_peers intf [get_bd_intf_pins axi_dma_0/S_AXI_LITE]] eq [lsort [list axi_dma_0/S_AXI_LITE axi_smc_ctrl/M00_AXI]]}] \
        [net_peers intf [get_bd_intf_pins axi_dma_0/S_AXI_LITE]]
    check "DMA1 registers" \
        [expr {[net_peers intf [get_bd_intf_pins axi_dma_1/S_AXI_LITE]] eq [lsort [list axi_dma_1/S_AXI_LITE axi_smc_ctrl/M01_AXI]]}] \
        [net_peers intf [get_bd_intf_pins axi_dma_1/S_AXI_LITE]]

    # 4. Clock and reset of the IP: the PL clock and the active-low peripheral reset
    set clk_net [net_peers pin [get_bd_pins $IP_INST/$IP_CLK_PIN]]
    check "IP clock comes from pl_clk0" \
        [expr {[lsearch -exact $clk_net zynq_ultra_ps_e_0/pl_clk0] >= 0}] $clk_net
    set rst_net [net_peers pin [get_bd_pins $IP_INST/$IP_RSTN_PIN]]
    check "IP reset comes from peripheral_aresetn" \
        [expr {[lsearch -exact $rst_net rst_pl0/peripheral_aresetn] >= 0}] $rst_net

    # 5. Addresses of the DMA registers as forced in make_bd. Read from the mapping in the PS
    #    data address space. The detail lists every mapped segment, so a mismatch can be diagnosed.
    set segs [space_segments zynq_ultra_ps_e_0/Data]
    foreach {label cell want} [list "DMA0 register address" axi_dma_0 $ADDR_DMA0 \
                                    "DMA1 register address" axi_dma_1 $ADDR_DMA1] {
        set mine [lsearch -all -inline -index 0 -glob $segs "*${cell}*"]
        check $label \
            [expr {[llength $mine] == 1 && [same_address [lindex $mine 0 1] $want]}] \
            "mapped: $mine; all in PS data space: $segs"
    }
}


# =============================================================================
# 3. Stage 4: synthesis, implementation, reports, outputs
# =============================================================================

proc open_existing_project {} {
    global PRJ_DIR PRJ_NAME BD_NAME
    set xpr [file join $PRJ_DIR ${PRJ_NAME}.xpr]
    if {![file exists $xpr]} { error "No project at $xpr: run mode full first" }
    open_project $xpr
    open_bd_design [get_files ${BD_NAME}.bd]
}

proc check_synth_done {} {
    if {[get_property PROGRESS [get_runs synth_1]] ne "100%"} {
        error "synth_1 is not complete in this project: run mode full first"
    }
}

proc run_synth {} {
    global BD_NAME JOBS
    set bd_file [get_files ${BD_NAME}.bd]
    # Whole-BD synthesis in one run: simple, fast enough for this design
    set_property synth_checkpoint_mode None $bd_file
    generate_target all $bd_file
    set wrapper [make_wrapper -files $bd_file -top]
    add_files -norecurse $wrapper
    set_property top ${BD_NAME}_wrapper [current_fileset]
    update_compile_order -fileset sources_1
    launch_runs synth_1 -jobs $JOBS
    wait_on_run synth_1
    check_run synth_1
    check_criticals "synthesis"
}

proc run_impl {} {
    global JOBS
    set_property STEPS.WRITE_BITSTREAM.ARGS.BIN_FILE true [get_runs impl_1]
    launch_runs impl_1 -to_step write_bitstream -jobs $JOBS
    wait_on_run impl_1
    check_run impl_1
    check_criticals "implementation"
}

# Reports and timing gate. The gate checks the slack values, not only that the reports exist.
proc make_reports {} {
    global OUT_DIR PL_MHZ
    file mkdir $OUT_DIR
    open_run impl_1
    report_timing_summary -max_paths 10 -file [file join $OUT_DIR timing_summary.rpt]
    report_utilization -file [file join $OUT_DIR utilization.rpt]
    report_utilization -hierarchical -hierarchical_depth 2 -file [file join $OUT_DIR utilization_hier.rpt]
    # [NEEDS-CHECK] get_timing_paths / SLACK are assumed for 2024.2
    set wns [get_property SLACK [get_timing_paths -delay_type max -max_paths 1 -nworst 1]]
    set whs [get_property SLACK [get_timing_paths -delay_type min -max_paths 1 -nworst 1]]
    check "setup slack WNS >= 0 at $PL_MHZ MHz" [expr {$wns >= 0}] "$wns ns"
    check "hold slack WHS >= 0" [expr {$whs >= 0}] "$whs ns"
}

proc make_bin_file {} {
    global OUT_DIR PRJ_NAME
    set bootgen ""
    set candidates [list [lindex [auto_execok bootgen] 0]]
    if {[info exists ::env(XILINX_VIVADO)]} {
        set xv $::env(XILINX_VIVADO)
        # [VERSION] 2024.2 layout: <root>/Vivado/<version>, Vitis in <root>/Vitis/<version>
        set root [file dirname [file dirname $xv]]
        foreach dir [list [file join $xv bin] [file join $root Vitis [file tail $xv] bin]] {
            lappend candidates [file join $dir bootgen] [file join $dir bootgen.bat]
        }
    }
    foreach c $candidates {
        if {$c ne "" && [file isfile $c]} { set bootgen $c; break }
    }
    if {$bootgen eq ""} {
        puts "WARNING: bootgen not found: no $PRJ_NAME.bit.bin (the .bit is still written)"
        return
    }
    set fh [open [file join $OUT_DIR $PRJ_NAME.bif] w]
    puts $fh "all:\n\{\n  \[destination_device = pl\] $PRJ_NAME.bit\n\}"
    close $fh
    set here [pwd]
    cd $OUT_DIR
    # bootgen writes its banner to stderr, which exec reports as an error: check the output file
    catch {exec $bootgen -image $PRJ_NAME.bif -arch zynqmp -process_bitstream bin -w on}
    cd $here
    if {![file exists [file join $OUT_DIR $PRJ_NAME.bit.bin]]} {
        puts "WARNING: $PRJ_NAME.bit.bin not generated by bootgen"
    }
}

# Device tree overlay for the uniss_dma driver, same format as sw/pl_vpa.dtsi.
proc write_overlay {} {
    global OUT_DIR ADDR_DMA0 ADDR_DMA1 ADDR_RANGE STREAM_WIDTH
    set dma0_addr [format %x $ADDR_DMA0]
    set dma1_addr [format %x $ADDR_DMA1]
    set dma1_chan [format %x [expr {$ADDR_DMA1 + 0x30}]]
    set reg_range [format 0x%x $ADDR_RANGE]
    set width_hex [format 0x%x $STREAM_WIDTH]
    set fh [open [file join $OUT_DIR pl.dtsi] w]
    puts $fh "/dts-v1/;
/plugin/;

/ {
    fragment@0 {
        target-path = \"/\";
        __overlay__ {
            axi_dma_0: axi_dma_0@$dma0_addr {
                compatible = \"xlnx,axi-dma\";
                status = \"okay\";
                reg = <0x0 0x$dma0_addr 0x0 $reg_range>;
                mm2s-channels = <0x1>;
                s2mm-channels = <0x0>;
                dma_channel_$dma0_addr: dma-channel@$dma0_addr {
                    compatible = \"xlnx,axi-dma-mm2s-channel\";
                    xlnx,datawidth = <$width_hex>;
                    xlnx,device-id = <0x0>;
                    dma-channels = <0x1>;
                    mm2s = <0x1>;
                };
            };

            axi_dma_1: axi_dma_1@$dma1_addr {
                compatible = \"xlnx,axi-dma\";
                status = \"okay\";
                reg = <0x0 0x$dma1_addr 0x0 $reg_range>;
                mm2s-channels = <0x0>;
                s2mm-channels = <0x1>;
                dma_channel_$dma1_chan: dma-channel@$dma1_chan {
                    compatible = \"xlnx,axi-dma-s2mm-channel\";
                    xlnx,datawidth = <$width_hex>;
                    xlnx,device-id = <0x1>;
                    dma-channels = <0x1>;
                    mm2s = <0x0>;
                };
            };

            dmas {
                compatible = \"uniss,dmas\";
                status = \"okay\";
                dev-handles = <&axi_dma_0 &axi_dma_1>;
            };
        };
    };
};"
    close $fh
}

# Output files. The bitstream is required; the .bit.bin is a warning when bootgen is missing.
proc make_outputs {} {
    global OUT_DIR PRJ_NAME BD_NAME
    set run_dir [get_property DIRECTORY [get_runs impl_1]]
    set bit_src [file join $run_dir ${BD_NAME}_wrapper.bit]
    check "bitstream written" [file exists $bit_src] $bit_src
    file copy -force $bit_src [file join $OUT_DIR $PRJ_NAME.bit]
    make_bin_file
    write_hw_platform -fixed -include_bit -force -file [file join $OUT_DIR $PRJ_NAME.xsa]
    write_overlay
}


# =============================================================================
# 4. Dispatch by mode
# =============================================================================

switch -- $MODE {
    bd {
        run_stage "STAGE3" { make_project; make_bd }
    }
    full {
        run_stage "STAGE3" { make_project; make_bd }
        run_stage "STAGE4" { run_synth; run_impl; make_reports; make_outputs }
    }
    impl {
        run_stage "STAGE4" { open_existing_project; verify_bd; check_synth_done; run_impl; make_reports; make_outputs }
    }
}
puts "BUILD DONE: mode $MODE, results in $OUT_DIR"