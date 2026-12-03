# Vivado flow

This flow takes the IP exported by the Vitis HLS flow and builds the KV260 platform: the block design, synthesis, implementation, timing and utilization reports, the bitstream, and the hardware handoff. It also contains the RTL simulation that checks the IP before integration (Stage 2, in `sim/` at the repository root).

Repository overview: [../../../../README.md](../../../../README.md)
Previous step: [Vitis HLS flow](../vitis_hls/README.md)

## Requirements

* Windows.
* Vivado 2024.2 with the KV260 board files. The script looks for `*kv260_som*`.
* The Vitis HLS flow has run in this repository, so the IP and the golden files exist (see below).

Versions of the validated run: board part `xilinx.com:kv260_som:part0:1.4`, `zynq_ultra_ps_e` 3.5, `axi_dma` 7.1, `smartconnect` 1.0, `proc_sys_reset` 5.0.

## Inputs that must exist first

| Item | Path (relative to the repository root) | Produced by |
|---|---|---|
| IP repository | `kv260\applications\dsp\vitis_hls\prj_MYRTUS_DSP\solution1\impl\ip\component.xml` | Vitis HLS export |
| RTL | `kv260\applications\dsp\vitis_hls\prj_MYRTUS_DSP\solution1\syn\verilog\top_module.v` | Vitis HLS C synthesis |
| Golden input and output | `kv260\applications\dsp\vitis_hls\prj_MYRTUS_DSP\solution1\csim\build\emg_axis_input_words.csv`, `emg_axis_expected_output.csv` | Vitis HLS C simulation with the patched testbench |

Check that `component.xml` exists before you start. The Vivado script reads the IP. It never writes to the HLS project.

## Stage 2: RTL simulation (`sim/`)

The testbench drives `top_module` with the golden input and compares every output word with the golden output. It checks the value, TKEEP, TSTRB and TLAST of each word, and it checks the input framing. It also fails on missing or extra words, on a timeout, and on any change of the output while it is stalled.

### Run it

1. Open a Windows command prompt. The folder you run from does not matter.
2. Run:

   ```bat
   "C:\path\to\MYRTUS_DSP\sim\run_xsim.bat"
   ```

   To use a different HLS project folder, pass it as the first argument. It must be the folder that contains `prj_MYRTUS_DSP`:

   ```bat
   "C:\path\to\MYRTUS_DSP\sim\run_xsim.bat" "C:\path\to\MYRTUS_DSP\kv260\applications\dsp\vitis_hls"
   ```

3. Wait for the four steps, `[1/4] xvlog` to `[4/4] result`. The last line is `STAGE2: PASS`.

The runner copies the RTL and the golden files into `%LOCALAPPDATA%\MYRTUS_stage2\sim_xsim`, and runs the simulation there. It does not write to the project folder.

Optional environment variable:

* `VIVADO_BIN`: the Vivado `bin` folder. The default is `C:\AMDDesignTools\2024.2\Vivado\bin`.

### Pass and fail

* **Pass:** the log file contains the line `TB_RESULT: PASS`, and the runner prints `STAGE2: PASS`.
* **Fail:** the runner prints `STAGE2: FAIL` with a reason, or the log contains `TB_RESULT: FAIL` with `TB_ERROR` lines that say what failed.
* The log is `%LOCALAPPDATA%\MYRTUS_stage2\sim_xsim\xsim_run.log`.

Validated result: 125201 input beats accepted, 3131 words received and compared, 0 mismatches, no extra, missing, protocol, X or timeout errors.

### Waveforms

The runner does not save a waveform file. The simulation is compiled with `-debug typical`, so a GUI session can open the same snapshot. This was not run in validation. To try it, change to `%LOCALAPPDATA%\MYRTUS_stage2\sim_xsim` and run:

```bat
xsim tb_myrtus_dsp_sim -gui
```

### What Stage 2 does not show

Stage 2 does not show timing closure or hardware operation. A passing simulation does not prove either.

## Stages 3 and 4: block design, synthesis and bitstream

The master script is `build_myrtus.tcl`. It builds the project in `%LOCALAPPDATA%\MYRTUS_stage3` and writes the outputs to `%LOCALAPPDATA%\MYRTUS_stage3\results`. The build folder is on the local disk, not on a network share, because Vivado writes many files and runs slowly on network paths.

### Settings

Edit these in section 0 of `build_myrtus.tcl`:

| Setting | Value in the validated run | Meaning |
|---|---|---|
| `PART` | `xck26-sfvc784-2LV-c` | KV260 device |
| `BOARD_PATTERN` | `*kv260_som*` | Board file used to find the board |
| `PL_MHZ` | `100` | PL clock, set on `zynq_ultra_ps_e` `PSU__CRL_APB__PL0_REF_CTRL__FREQMHZ`. Also used in the timing check label |
| `ADDR_DMA0` / `ADDR_DMA1` | `0xA0000000` / `0xA0010000` | DMA register addresses. Same as `pl_vpa.dtsi` |
| `STREAM_WIDTH` | `32` | TDATA width of the IP |
| `USE_AXILITE` | `0` | The IP has no AXI-Lite port |
| `BUILD_ROOT` | `%LOCALAPPDATA%\MYRTUS_stage3` | Local build folder |
| `JOBS` | `4` | Parallel jobs for synthesis and implementation |

### Modes

| Mode | What it runs | What it needs |
|---|---|---|
| `bd` | Stage 3: project, block design, connection checks. No synthesis | Nothing beyond the inputs above |
| `full` | Stage 3, then Stage 4: synthesis, implementation, reports, bitstream, `.xsa`, overlay | Nothing beyond the inputs above |
| `impl` | Stage 4 only, on the project from an earlier `full` run | A completed `full` run in `BUILD_ROOT` |

The script has no sim-only mode. Stage 2 is the simulation gate.

### Run it from the command line (used in validation)

Open a Vivado 2024.2 shell. If `vivado` is not on the path, run `C:\AMDDesignTools\2024.2\Vivado\settings64.bat` first. Then:

```bat
cd kv260\applications\dsp\vivado
vivado -mode batch -nojournal -source build_myrtus.tcl -tclargs bd
```

Replace `bd` with `full` or `impl`. Start with `bd`. It is faster, and it checks the block design before the long runs.

### Run it from the Vivado GUI (not used in validation)

1. Start Vivado 2024.2.
2. In the Tcl console, change to the Vivado folder: `cd {C:/path/to/MYRTUS_DSP/kv260/applications/dsp/vivado}`.
3. Run `source build_myrtus.tcl -tclargs bd`.

### What each stage checks

Stage 3 (`bd`) reads each connection back and compares it with the expected pins:

* `raw_in` connects to exactly `axi_dma_0/M_AXIS_MM2S`, and `processed_out` connects to exactly `axi_dma_1/S_AXIS_S2MM`.
* The DMA memory masters go through `axi_smc_data` to `S_AXI_HPC0_FPD`.
* The PS `M_AXI_HPM0_FPD` port goes through `axi_smc_ctrl` to the two DMA register ports.
* The IP clock is `zynq_ultra_ps_e_0/pl_clk0`, and the IP reset is `rst_pl0/peripheral_aresetn`, active low.
* The DMA register addresses match `ADDR_DMA0` and `ADDR_DMA1`.
* `validate_bd_design` passes, with no critical warning.

Stage 4 (`full` and `impl`) checks:

* No critical warning after synthesis, and none after implementation.
* Setup slack (WNS) and hold slack (WHS) are both at least 0.
* The bitstream was written.

### Pass and fail lines

The script prints one line per stage:

```text
STAGE3 RESULT: PASS
STAGE4 RESULT: PASS
BUILD DONE: mode full, results in <path>\results
```

A failure prints `STAGEn RESULT: FAIL - <reason>` and stops with exit code 1. A `CHECK ok:` line appears for each check that passes.

### Outputs

Written to `%LOCALAPPDATA%\MYRTUS_stage3\results`:

| File | Mode | Content |
|---|---|---|
| `system_bd.tcl` | `bd`, `full` | Export of the block design (`write_bd_tcl`). Not an input to any stage |
| `myrtus_system.bit` | `full`, `impl` | Bitstream |
| `myrtus_system.bit.bin` | `full`, `impl` | Bitstream in `.bin` format, made by bootgen |
| `myrtus_system.xsa` | `full`, `impl` | Hardware handoff |
| `pl.dtsi` | `full`, `impl` | Device-tree overlay for the DMAs and the `uniss,dmas` node |
| `timing_summary.rpt` | `full`, `impl` | Timing summary |
| `utilization.rpt`, `utilization_hier.rpt` | `full`, `impl` | Utilization, flat and by block |

The project itself is `%LOCALAPPDATA%\MYRTUS_stage3\vivado\myrtus_system.xpr`.

### Results of the validated run (100 MHz)

| Item | Value |
|---|---|
| Stage 3 | `STAGE3 RESULT: PASS`, 6 CATALOG lines, 13 CHECK ok lines |
| Stage 4 | `STAGE4 RESULT: PASS`. DRC 0 errors. 38 DSP48E2, matching the HLS estimate |
| Setup WNS | 4.555 ns |
| Hold WHS | 0.010 ns. Passes the gate, with a small margin |
| Pulse width | 3.500 ns |
| CLB LUTs | 7134 of 117120 (6.09 %) |
| CLB registers | 10512 of 234240 (4.49 %) |
| Block RAM tiles | 13 of 144 (9.03 %) |
| DSP48E2 | 38 of 1248 (3.04 %) |

The bitstream of the validated build, `myrtus_system.bit.bin`, has SHA-256 `c158c830b79be24f196cc685c0a41eaef07ff00a025a88f515512ce27ef12f60`. Compare it with `certutil -hashfile <file> SHA256` to confirm you have the same build.

### Clock frequency (open)

The HLS target is 4.35 ns, about 230 MHz. The validated bitstream runs at 100 MHz. The worst setup path in that run is from the IP control register to a DSP input, with a data path of 4.705 ns, mostly routing. From this, the path would need about 5.45 ns (about 184 MHz). That figure is an estimate. A new implementation run at the higher clock is the only way to confirm it, and that run has not been done.

To try another clock, change `PL_MHZ` and run `full` again. Do not change the HLS project. A change to the control path itself would need a new HLS run.

## Warnings in the validated runs

None of these stopped the run. They are not all understood.

| Warning | Where | Status |
|---|---|---|
| `BD 41-237`: `AWUSER_WIDTH` and `ARUSER_WIDTH` differ between `S_AXI_HPC0_FPD` and `axi_smc_data/M00_AXI` | `bd` | The design does not use the user sideband. Not checked on hardware |
| `axi_smc_ctrl` is in Low-area mode, and Vivado warns that WRAP bursts return DECERR there | `bd` | CPU register accesses are not WRAP bursts. Not checked on hardware |
| `BD 41-1051`, `BD 41-1629`: `HPC0_LPS_OCM` is excluded from the DMA address spaces | `bd` | Expected. The DMAs map DDR and QSPI |
| `BD 41-2937`: the exported `system_bd.tcl` needs the IP repository before it is sourced | `bd` export | The export is not an input to any stage. Add the IP repository before you source it |
| `Synth 8-7071` and `Synth 8-7023`: `processed_out_TSTRB` is unconnected | `full` | The DMA S2MM stream has no TSTRB, so nothing downstream reads it |
| `WARNING::74`: unsupported FPGA device name `xck26-sfvc784-2LV-c` before `write_bitstream` | `full` | The bitstream and DRC completed. The cause is not determined. It may matter only for `updatemem` |

## Troubleshooting

| Message or symptom | Cause and fix |
|---|---|
| `IP_REPO not found` | The Vitis HLS flow has not run in this layout. The folder must be `kv260\applications\dsp\vitis_hls\prj_MYRTUS_DSP\solution1\impl\ip` |
| `component.xml not in ...` | The IP export did not finish. Run the Vitis HLS flow again |
| `IP xilinx.com:hls:MYRTUS_DSP_IP:1.0 not found in ...` | The `component.xml` VLNV does not match `IP_VLNV`. Check both |
| `MODE must be full, bd or impl` | Typo in the argument after `-tclargs` |
| `No project at ...: run mode full first` | `impl` needs the project from a `full` run in `BUILD_ROOT` |
| `check failed: no CRITICAL WARNING after ...` | Open the log, search for `CRITICAL WARNING`, and fix its cause. The script stops on any of them |
| `check failed: DMA0 register address ()` | The DMA address is not in the address map. This bug is fixed. If it returns, check the segments in `zynq_ultra_ps_e_0/Data` |
| `check failed: setup slack WNS >= 0 ...` or hold | Timing did not close at `PL_MHZ`. Open `timing_summary.rpt`. See Clock frequency |
| `WARNING: bootgen not found` | No `.bit.bin`, but the `.bit` is written. Put Vivado's bin folder on the path and run the mode again |
| `STAGE2: FAIL - not found: ...` | The RTL or the golden CSVs are missing. Run the Vitis HLS flow with the patched testbench |
| `STAGE2: FAIL - xvlog.bat not found` | Set `VIVADO_BIN` to the Vivado `bin` folder |
| `TB_RESULT: FAIL` | Read the `TB_ERROR` lines in `xsim_run.log` |
| Build folder is slow or fails on a network path | The scripts can be started from a network share, but the build folder is `BUILD_ROOT`, which must be on a local disk. To use another local folder, change `BUILD_ROOT` in section 0 |

## Validation checklist

* [ ] The Vitis csim log has `CSim done with 0 errors` and the expected PASS line, and the golden hashes match.
* [ ] `prj_MYRTUS_DSP\solution1\impl\ip\component.xml` and `syn\verilog\top_module.v` exist.
* [ ] `sim\run_xsim.bat` prints `STAGE2: PASS`, and the log has 0 mismatches.
* [ ] `build_myrtus.tcl bd` prints `STAGE3 RESULT: PASS` with 13 `CHECK ok` lines and no critical warning.
* [ ] `build_myrtus.tcl full` prints `STAGE4 RESULT: PASS`, with WNS and WHS at least 0.
* [ ] `results` contains `myrtus_system.bit`, `myrtus_system.bit.bin`, `myrtus_system.xsa` and `pl.dtsi`.
* [ ] Passing these checks is not hardware validation. Stage 5 is separate.

## Verification status

| Check | Result |
|---|---|
| Stage 2 XSim run, golden set | PASS. Verified on Windows, Vivado XSim 2024.2 |
| Stage 2 negative tests (mutants) | Run under Icarus, not XSim. Each failed as expected |
| Stage 3 `bd` | PASS after one fix. Verified in Vivado 2024.2 |
| Stage 4 `full` | PASS. Verified in Vivado 2024.2, with reports read |
| Bitstream and `.xsa` | Written. The validated `.bit.bin` was loaded on the board (Stage 5) |
| GUI route, `impl` mode in the GUI | Not run |
| Overlay `pl.dtsi` on the board | Used in Stage 5, not in this repository yet |
