# MYRTUS_DSP

AXI4-Stream EMG envelope accelerator for the AMD Kria KV260.

The DSP chain runs in the Programmable Logic (PL): five notch biquads per channel, rectification, an 8 Hz second-order Butterworth low-pass, and decimation by 40. The Processing System (PS) moves the data with an AXI DMA, driven from Linux through `/dev/uniss_dma`.

This repository contains the Vitis HLS and Vivado flows that turn the HLS IP into a bitstream, and the RTL simulation that checks the IP against the HLS golden vectors. The layout follows the [mdc-suite/AXI-based-driver-applications](https://github.com/mdc-suite/AXI-based-driver-applications) reference.

## Requirements for the custom IP

The `/dev/uniss_dma` driver controls an AXI DMA and only supports transfers on AXI4-Stream interfaces. It uses the MM2S channel to send data and the S2MM channel to receive data. The IP therefore needs:

* one AXIS input port, `raw_in`, connected to `M_AXIS_MM2S` of the DMA;
* one AXIS output port, `processed_out`, connected to `S_AXIS_S2MM` of the DMA.

`MYRTUS_DSP_IP` meets both. It has no AXI-Lite port and no `ap_start`/`ap_done` handshake (`ap_ctrl_none`), so the two streams alone control it.

## Data format

| Item | Format |
|---|---|
| Input word (TDATA) | Two signed int16 samples. Ch1 in bits 15:0, Ch2 in bits 31:16 |
| Frame | 40 input words. TLAST = 1 on the 40th word |
| Output word | One word per frame: envelope of Ch1 in bits 15:0, envelope of Ch2 in bits 31:16. TLAST = 1 |
| Reset | A one-word transaction with TLAST = 1. The IP clears all filter state and returns one zero word |

The output is the envelope at the first sample of each frame. This matches the original Python `envelope[::40]`.

Fixed-point scale: input counts = round(mV × 16384), clipped to int16 (±1.99994 mV). Output mV = counts / 16384.

## Repository structure

```text
MYRTUS_DSP/
├── README.md                          this file
└── kv260/
    ├── applications/
    │   ├── README.md
    │   └── dsp/
    │       ├── vitis_hls/             HLS C simulation and IP export
    │       │   ├── README.md          Vitis HLS flow
    │       │   ├── run_hls.tcl
    │       │   └── src/               DUT, patched testbench, recorded input
    │       ├── vivado/                Stages 3 and 4: block design, synthesis, bitstream
    │       │   ├── README.md          Vivado flow
    │       │   └── hlsPlatformdDesign_2024.tcl
    │       └── sw/
    │           ├── myrtus_system.bit.bin
    │           └── pl.dtsi
    └── ubuntu-drivers/
        ├── readme.md
        ├── set_env.sh
        ├── install_libs.sh
        └── axidma-driver/
            ├── README.md
            ├── Makefile
            └── axidma.c
```


## Flow and status

| Stage | What it does | Where | Tool | Status |
|---|---|---|---|---|
| 1 | C simulation on the recorded input. Exports the AXI-Stream golden vectors | `vitis_hls/` | Vitis HLS 2024.2 | Passed |
| 2 | RTL simulation of `top_module` against the golden vectors | `sim/` | Vivado XSim 2024.2 | Passed |
| 3 | Block design: IP, two DMAs, PS, connection checks | `vivado/` | Vivado 2024.2 | Passed |
| 4 | Synthesis, implementation, timing, utilization, bitstream, `.xsa` | `vivado/` | Vivado 2024.2 | Passed. Clock frequency still open |
| 5 | Run on the board through the Linux driver | Not in this repository yet | KV260, Ubuntu | Passed for TDATA only |

"Passed" means the step ran end to end on the validated setup. It does not mean the step is proven in every setup. The checks behind each status are listed in the flow READMEs.

Scope of each pass:

* Stage 2 shows the IP matches the golden vectors in simulation.
* Stage 3 shows the block design connects the streams, clock, reset and addresses as intended.
* Stage 4 shows the design implements and writes a bitstream at 100 MHz with setup and hold slack at or above 0.
* Stage 5 is the only stage run on hardware. It covers the TDATA of all 3131 words, with no sideband check.

Stage 1 and Stage 2 run on Windows. The Vivado scripts use `%LOCALAPPDATA%`, so they are Windows scripts as written.

## Where to start

1. [Vitis HLS flow](kv260/applications/dsp/vitis_hls/README.md): build the IP and the golden vectors.
2. [Vivado flow](kv260/applications/dsp/vivado/README.md): RTL simulation, block design, bitstream.

## Not in this repository yet

* **Linux driver.** `/dev/uniss_dma` comes from the mdc reference at commit `da60275`, under `kv260/ubuntu-driver/`. The validated Stage 5 run also used a patch, `axidma_idle_stop.patch`. It clears RS on a channel that is idle but still running, before START. Without it, START returns -2 for the second transfer on a channel. This patch is not yet in the repository, and it is not yet tested whether the unpatched driver fails on the same run.
* **Board test program** (Stage 5), `myrtus_dma_test.c`, and its negative-test inputs.
* **PS-side EMG software** that uses the driver, including the scenario-replay and real-sensor scripts.
* **Legacy VPA Tcl** (`hlsPlatformDesign.tcl`, `zynq_tb.v`, `constraints.xdc`). These come from the VPA example and are not used by this flow. The reference repository has them.
* **Stage 3 mock test** for the Tcl script logic. It runs without Vivado.

## Reference

mdc-suite/AXI-based-driver-applications, commit `da60275`. Source of the VPA example, the driver and the layout of these READMEs.
