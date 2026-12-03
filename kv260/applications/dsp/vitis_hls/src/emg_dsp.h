#ifndef MYRTUS_EMG_DSP_H
#define MYRTUS_EMG_DSP_H

// Same Top-level AXI4-Stream interface as the KV260 VPA application.
#include <ap_int.h>
#include <ap_axi_sdata.h>
#include <hls_stream.h>

typedef hls::axis<ap_uint<32>, 0, 0, 0> axis_t;

static const int EMG_CHANNELS = 2;
static const int EMG_SAMPLES_PER_FRAME = 40;
static const int EMG_NOTCH_STAGES = 5;
static const int EMG_DECIMATION = 40;

//Implemented in emg_dsp.cpp
void top_module(hls::stream<axis_t> &raw_in,
                hls::stream<axis_t> &processed_out);

#endif // MYRTUS_EMG_DSP_H