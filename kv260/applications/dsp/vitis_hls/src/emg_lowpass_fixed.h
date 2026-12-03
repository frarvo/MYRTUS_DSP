
#ifndef MYRTUS_EMG_LOWPASS_FIXED_H
#define MYRTUS_EMG_LOWPASS_FIXED_H

#include <stdint.h>

// Independent state for one second-order IIR low-pass section.
struct EmgLowpassState {
    int16_t x_buffer[3];
    int32_t y_buffer[3];
};

// Reset only at the beginning of a new acquisition.
void emg_lowpass_reset(EmgLowpassState &state);

// Process one rectified fixed-point sample using Q14 coefficients.
int16_t emg_lowpass_fixed(EmgLowpassState &state, int16_t new_sample);

#endif // MYRTUS_EMG_LOWPASS_FIXED_H
