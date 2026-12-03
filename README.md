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
├── README.md                                      This file
└── kv260/
    ├── applications/
    │   ├── README.md                              Overview of the applications
    │   └── dsp/
    │       ├── vitis_hls/                         HLS simulation and IP export
    │       │   ├── README.md                      Vitis HLS flow
    │       │   ├── run_hls.tcl                    Project, C simulation, synthesis, IP export
    │       │   └── src/                           DUT, patched testbench, recorded input
    │       ├── vivado/                            Block design, synthesis, bitstream
    │       │   ├── README.md                      Vivado flow
    │       │   └── hlsPlatformdDesign_2024.tcl    Block design generation
    │       └── sw/                                Board-side files
    │           ├── README.md                      Deploy
    │           ├── myrtus_system.bit.bin          Bitstream
    │           └── pl.dtsi                        Device-tree overlay
    └── ubuntu-drivers/                            Linux driver for /dev/uniss_dma
        ├── README.md                              Driver instructions
        ├── set_env.sh                             Downloads, builds and installs the driver
        ├── install_libs.sh                        Installs build libraries and kernel headers
        └── axidma-driver/
            ├── README.md                          Driver usage and ioctl table
            ├── Makefile                           Builds axidma.ko
            └── axidma.c                           Kernel module source
```

## Where to start

1. [Vitis HLS flow](kv260/applications/dsp/vitis_hls/README.md): Build the IP.
2. [Vivado flow](kv260/applications/dsp/vivado/README.md): Block design and bitstream generation.
3. [Driver installation](kv260/ubuntu-driver/readme.md): Ubuntu driver installation.
4. [Deploy on the PL](kv260/applications/dsp/README.md): Bitstream deployment.

