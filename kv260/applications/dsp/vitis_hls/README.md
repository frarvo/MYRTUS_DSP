# Vitis HLS flow

This flow builds `MYRTUS_DSP_IP` from the C++ sources. It also runs the C simulation that writes the golden vectors used by the RTL simulation and the Vivado flow.

Repository overview: [../../../../README.md](../../../../README.md)

## Outputs

All outputs are written inside `prj_MYRTUS_DSP/`, created in this folder when the run starts.

| Output | Path inside `prj_MYRTUS_DSP/solution1/` | Used by |
|---|---|---|
| Exported IP (`component.xml`, RTL) | `impl/ip/` | Vivado flow, `IP_REPO` in `build_myrtus.tcl` |
| Verilog RTL | `syn/verilog/` | `sim/run_xsim.bat` |
| Golden input stream | `csim/build/emg_axis_input_words.csv` | `sim/run_xsim.bat` |
| Golden output stream | `csim/build/emg_axis_expected_output.csv` | `sim/run_xsim.bat` |
| Comparison with the float reference | `csim/build/emg_comparison.csv` | Reference only. Not a golden |

`prj_MYRTUS_DSP/` is generated. It is not in the repository, and git ignores it.

## Folder contents

| File | Role |
|---|---|
| `run_hls.tcl` | Creates the project, runs C simulation, C synthesis and the IP export |
| `src/emg_dsp.cpp`, `src/emg_dsp.h` | Top function `top_module`: AXI-Stream interface, packing, reset, frame logic, decimation |
| `src/emg_notch_fixed.cpp`, `.h` | Five cascaded Direct-Form-I notch biquads per channel. Q14 coefficients |
| `src/emg_lowpass_fixed.cpp`, `.h` | Second-order Butterworth low-pass, 8 Hz at 2000 Hz. Q20 coefficients, Q12 state |
| `src/tb_emg_dsp.cpp` | C testbench. Runs the recorded input, compares with the float reference, writes the golden CSVs. This is the Stage 1 patched version (SHA-256 `969cdafa80ddf4f837411f548ca36cc8991b7c1595c26c610b0a57517463c81e`). The original testbench does not write the golden files |
| `src/emg_raw_input.csv` | Recorded EMG input: 3130 frames |
| `src/emg_process_output_float.csv` | Float reference from the Python prototype. Used for the MAE figures only. It is not an HLS output and not a golden |

## Prerequisites

* Vitis HLS 2024.2, installed with the `xck26-sfvc784-2LV-c` part (KV260).
* Windows. The validated run was on Windows.

## Run the flow

**Important.** `run_hls.tcl` starts with `open_project -reset prj_MYRTUS_DSP`. The `-reset` deletes the project folder that is already in the current directory. If you keep a validated project, run the flow in a copy of this folder.

### Command line (used in validation)

Open a Windows command prompt in `kv260\applications\dsp\vitis_hls`, then run:

```bat
vitis-run --mode hls --tcl run_hls.tcl
```

The script runs C simulation, then C synthesis, then the IP export. A failure in synthesis or export does not change the C-simulation result. Report it separately.

### Vitis HLS GUI (not used in validation)

1. Open Vitis HLS 2024.2.
2. In the Tcl console, change to this folder: `cd {C:/path/to/MYRTUS_DSP/kv260/applications/dsp/vitis_hls}`.
3. Run `source run_hls.tcl`.

## Check the C simulation

Look for these lines in the run log:

```text
CSim done with 0 errors
PASS: 3130 frames processed, 40 words in / 1 word out per frame
```

The MAE lines for channel 1 and channel 2 must read `0.00138786687` and `0.00123823985`. A different value means the numerics or the testbench changed.

Line counts of the golden files, with the header line included:

| File | Lines | Content |
|---|---|---|
| `emg_axis_input_words.csv` | 125202 | 125201 beats: 1 reset beat + 3130 frames × 40 beats |
| `emg_axis_expected_output.csv` | 3132 | 3131 words: 1 reset acknowledgement + 3130 frame envelopes |

Check the golden files with SHA-256:

```bat
certutil -hashfile prj_MYRTUS_DSP\solution1\csim\build\emg_axis_input_words.csv SHA256
certutil -hashfile prj_MYRTUS_DSP\solution1\csim\build\emg_axis_expected_output.csv SHA256
certutil -hashfile prj_MYRTUS_DSP\solution1\csim\build\emg_comparison.csv SHA256
```

Expected values from the validated run:

| File | SHA-256 |
|---|---|
| `emg_axis_input_words.csv` | `71ac0e0e5687cc3ecb215e9bdb7f3d2d5cc58bf4bda7201639d27cfd384c7df0` |
| `emg_axis_expected_output.csv` | `cb2acba9986babb61411e3de3639b169a679b47502ae72045cf259e77cc226f1` |
| `emg_comparison.csv` | `380b012d43fa7366e7b364871731f80073745cf34d15e434bbfa5441ccba3ff7` |

To confirm the run is repeatable, run the flow in two copies and compare the three files with `fc /b`. In the validated runs, runs A and C were byte-identical on all three files.

## Golden file format

Input (`emg_axis_input_words.csv`): `Transaction,Beat,TDATA_Hex,TKEEP_Hex,TSTRB_Hex,TLAST`

* Transaction 0 is the reset: one beat, TLAST = 1.
* Transactions 1 to 3130 are frames: 40 beats each, TLAST = 1 on beat 39.

Expected output (`emg_axis_expected_output.csv`): `Transaction,TDATA_Hex,Ch1_Fixed_Q15,Ch2_Fixed_Q15,TKEEP_Hex,TSTRB_Hex,TLAST`

* Transaction 0 is the reset acknowledgement: word 0, TLAST = 1.
* Each further row is one frame's envelope word.
* The columns named `Q15` hold the signed int16 counts. Convert to mV with counts / 16384. The name comes from the testbench.

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| The project in the working folder disappeared | `run_hls.tcl` uses `open_project -reset`. Run it in a copy |
| `Cannot open AXI vector export CSV` | The csim folder is not writable. Run from a local folder, not a read-only share |
| The testbench throws an exception on framing, missing output, or an input outside ±1.99994 mV | The recorded input or the testbench changed. Compare with the golden hashes above |
| MAE values differ from the expected values | Numerics or testbench changed. Compare `src/` with the repository copy |
| The line counts differ | The testbench wrote a different number of beats or words. Check the input CSV and the testbench |
| `csim/build/*.csv` missing when the Vivado flow starts | The C simulation did not run with this `tb_emg_dsp.cpp`. Run the flow again |
| Synthesis or export fails but csim passed | Expected to be reported separately. The Vivado flow needs the export and the RTL, so fix them before Stage 2 or Stage 3 |

## Verification status

| Check | Result |
|---|---|
| C simulation with the patched testbench, three runs | PASS, 0 errors. MAE identical in all runs. Golden files byte-identical between runs A and C. Verified on Windows, Vitis HLS 2024.2 |
| Golden hashes | Match the values above. Verified with `certutil` on the Windows run |
| IP export and RTL | Used by the Vivado flow and by Stage 2 and Stage 3. Verified by those stages |
| GUI route | Not run |
