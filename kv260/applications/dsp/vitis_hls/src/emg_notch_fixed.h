
#ifndef MYRTUS_EMG_NOTCH_FIXED_H
#define MYRTUS_EMG_NOTCH_FIXED_H

#include <stdint.h>

// One independent Direct Form I biquad state.
// x_buffer[0] = x[n], x_buffer[1] = x[n-1], x_buffer[2] = x[n-2]
// y_buffer[0] = y[n], y_buffer[1] = y[n-1], y_buffer[2] = y[n-2]

// EmgIirState stores the filter history
// output depends on previous inputs and previous outputs
struct EmgIirState {
    int16_t x_buffer[3];
    int16_t y_buffer[3];
};

// Clear both histories before starting a new independent signal.
void emg_iir_reset(EmgIirState &state);

// Generic fixed-point IIR biquad
// Q14 coefficients, int16_t histories, int32_t accumulator, floor(/16384).
int16_t emg_iir_biquad_fixed(
    const int16_t b[3],
    const int16_t a[3],
    EmgIirState &state,
    int16_t new_sample
);

// Notch configured with coefficients
int16_t emg_notch_fixed(EmgIirState &state, int16_t new_sample);

#endif // MYRTUS_EMG_NOTCH_FIXED_H
