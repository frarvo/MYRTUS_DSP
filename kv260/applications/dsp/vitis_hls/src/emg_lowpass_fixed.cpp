
#include "emg_lowpass_fixed.h"

// Second-order Butterworth low-pass, 8 Hz cutoff, fs = 2000 Hz.
// Coefficients generated using SciPy signal.butter(2, 8, fs=2000,
// btype="low", output="sos") and rounded to Q14.
static const int32_t LP_B[3] = {163, 325, 163};
static const int32_t LP_A[3] = {1048576, -2059886, 1011961};

// Scaling factors.
static const int32_t COEFF_SCALE = 1048576; // 2^20
static const int32_t STATE_SCALE = 4096;    // 2^12

// Match the original fixed-point C implementation's floor(value / 16384).
static int64_t floor_div_q20(int64_t value)
{
    int64_t quotient = value / COEFF_SCALE;

    if (value < 0 && value % COEFF_SCALE != 0) {
        --quotient;
    }

    return quotient;
}

static int64_t floor_div_q12(int64_t value)
{
    int64_t quotient = value / STATE_SCALE;

    if (value < 0 && value % STATE_SCALE != 0) {
        --quotient;
    }

    return quotient;
}

void emg_lowpass_reset(EmgLowpassState &state)
{
    for (int i = 0; i < 3; i++) {
        state.x_buffer[i] = 0;
        state.y_buffer[i] = 0;
    }
}

int16_t emg_lowpass_fixed(EmgLowpassState &state, int16_t new_sample)
{
    state.x_buffer[2] = state.x_buffer[1];
    state.x_buffer[1] = state.x_buffer[0];
    state.x_buffer[0] = new_sample;

    state.y_buffer[2] = state.y_buffer[1];
    state.y_buffer[1] = state.y_buffer[0];

    // Feedforward terms using Q20 coefficients.
    int64_t input_sum =
          (int64_t)state.x_buffer[2] * LP_B[2]
        + (int64_t)state.x_buffer[1] * LP_B[1]
        + (int64_t)state.x_buffer[0] * LP_B[0];

    // Maintain 12 extra fractional bits in feedback.
    int64_t temp =
          input_sum * STATE_SCALE
        - (int64_t)state.y_buffer[2] * LP_A[2]
        - (int64_t)state.y_buffer[1] * LP_A[1];

    // Remove coefficient scaling but retain
    // the additional fractional state precision.
    int64_t y_internal = floor_div_q20(temp);

    state.y_buffer[0] = (int32_t)y_internal;

    // Convert back to original Q15-scaled output.
    int64_t y_output = floor_div_q12(y_internal);

    return (int16_t)y_output;
}
