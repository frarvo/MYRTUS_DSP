
#include "emg_dsp.h"
#include "emg_notch_fixed.h"
#include "emg_lowpass_fixed.h"

#include <stdint.h>

// Decode a signed 16-bit sample from AXI data.
static int16_t decode_sample(ap_uint<16> bits)
{
    uint32_t u = (uint32_t)bits;

    int32_t value = (u & 0x8000U) ? ((int32_t)u - 65536): (int32_t)u;

    return (int16_t)value;
}

// Pack two signed 16-bit samples into one 32-bit AXI word.
// Ch1: bits 15:0
// Ch2: bits 31:16
static ap_uint<32> pack_samples(int16_t ch1, int16_t ch2)
{
    ap_uint<32> lower = (ap_uint<32>)(uint16_t)ch1;
    ap_uint<32> upper = (ap_uint<32>)(uint16_t)ch2;

    return (upper << 16) | lower;
}

// Prepare one AXI4-Stream output word.
static axis_t make_output_word(ap_uint<32> data, bool is_last)
{
    axis_t word;

    word.data = data;
    word.keep = 0xF;
    word.strb = 0xF;
    word.last = is_last ? 1 : 0;

    return word;
}

// ============================================================
// MAIN DSP PROCESSING CHAIN
// ============================================================

void top_module(
    hls::stream<axis_t> &raw_in,
    hls::stream<axis_t> &processed_out
)
{
#pragma HLS INTERFACE mode=axis register_mode=both port=raw_in register
#pragma HLS INTERFACE mode=axis register_mode=both port=processed_out register
#pragma HLS INTERFACE ap_ctrl_none port=return

    // Persistent states for 5 notch stages per channel.
    static EmgIirState
        notch_states[EMG_CHANNELS][EMG_NOTCH_STAGES] = {};

    // Persistent low-pass state for each channel.
    static EmgLowpassState
        lowpass_states[EMG_CHANNELS] = {};

    // One final envelope value per channel.
    int16_t envelope_results[EMG_CHANNELS] = {0, 0};

    // Read the first input word.
    axis_t first = raw_in.read();

    // ========================================================
    // RESET HANDLING
    // A single-word packet (TLAST=1) resets all filter states.
    // ========================================================

    if (first.last) {

        for (int ch = 0; ch < EMG_CHANNELS; ch++) {

            for (int stage = 0;
                 stage < EMG_NOTCH_STAGES;
                 stage++) {

                emg_iir_reset(
                    notch_states[ch][stage]
                );
            }

            emg_lowpass_reset(lowpass_states[ch]);
        }

        // Send reset acknowledgement.
        processed_out.write(
            make_output_word(0, true)
        );

        return;
    }

    // ========================================================
    // PROCESS ONE FRAME OF 40 SAMPLES PER CHANNEL
    // ========================================================

    for (int sample_index = 0;
         sample_index < EMG_SAMPLES_PER_FRAME;
         sample_index++) {

        axis_t input_word =
            (sample_index == 0) ? first : raw_in.read();

        // Extract the two channels.
        ap_uint<16> ch1_bits =
            (ap_uint<16>)(input_word.data & 0xFFFFU);

        ap_uint<16> ch2_bits =
            (ap_uint<16>)(input_word.data >> 16);

        int16_t input_samples[EMG_CHANNELS] = {
            decode_sample(ch1_bits),
            decode_sample(ch2_bits)
        };

        // Process each channel independently.
        for (int ch = 0; ch < EMG_CHANNELS; ch++) {

            int16_t sample = input_samples[ch];

            // ================================================
            // STAGE 1: FIVE CASCADED IIR NOTCH FILTERS
            // ================================================

            for (int stage = 0;
                 stage < EMG_NOTCH_STAGES;
                 stage++) {

                sample = emg_notch_fixed(
                    notch_states[ch][stage],
                    sample
                );
            }

            // ================================================
            // STAGE 2: RECTIFICATION (ABSOLUTE VALUE)
            // ================================================

            int16_t rectified;

            if (sample == INT16_MIN) {
                rectified = INT16_MAX;
            } else {
                rectified = (sample < 0)
                    ? (int16_t)(-sample)
                    : sample;
            }

            // ================================================
            // STAGE 3: IIR LOW-PASS ENVELOPE FILTER
            // ================================================

            int16_t envelope = emg_lowpass_fixed(
                lowpass_states[ch],
                rectified
            );

            // ================================================
            // STAGE 4: DECIMATION BY 40
            // ================================================

            // Python uses envelope[::40].
            // Retain the first sample of each frame.
            if (sample_index == 0) {
                envelope_results[ch] = envelope;
            }
        }
    }

    // ========================================================
    // OUTPUT: ONE 32-BIT WORD PER FRAME
    // ========================================================

    // Ch1 envelope: bits 15:0
    // Ch2 envelope: bits 31:16
    // TLAST = 1 to terminate the DMA output packet.

    processed_out.write(
        make_output_word(
            pack_samples(
                envelope_results[0],
                envelope_results[1]
            ),
            true
        )
    );
}
