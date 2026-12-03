
#include "emg_notch_fixed.h"

// Original tested notch coefficients (Q14).
static const int16_t NOTCH_B[3] = { 16254, -31932, 16254 };
static const int16_t NOTCH_A[3] = { 16384, -31932, 16124 };

// C signed division truncates toward zero; the original MATLAB/C reference
// instead requires floor(value / 2^14) for negative nonmultiples.
static int32_t floor_div_16384(int32_t value)
{
    const int32_t divisor = 16384;
    int32_t quotient  = value / divisor;
    int32_t remainder = value % divisor;

    if ((value < 0) && (remainder != 0)) {
        quotient--;
    }
    return quotient;
}


// Resets filter state to 0
void emg_iir_reset(EmgIirState &state)
{
    for (int i = 0; i < 3; i++) {
        state.x_buffer[i] = 0;
        state.y_buffer[i] = 0;
    }
}


//
int16_t emg_iir_biquad_fixed(
    const int16_t b[3],
    const int16_t a[3],
    EmgIirState &state,
    int16_t new_sample
)
{
    // Shift input history, then store x[n].
    state.x_buffer[2] = state.x_buffer[1];
    state.x_buffer[1] = state.x_buffer[0];
    state.x_buffer[0] = new_sample;

    // Shift output history; y[n] is calculated below.
    state.y_buffer[2] = state.y_buffer[1];
    state.y_buffer[1] = state.y_buffer[0];

    // Exactly the operation ordering and widths of the tested C version.
    int32_t temp =
          ((int32_t)state.x_buffer[2] * (int32_t)b[2])
        + ((int32_t)state.x_buffer[1] * (int32_t)b[1])
        + ((int32_t)state.x_buffer[0] * (int32_t)b[0])
        - ((int32_t)state.y_buffer[2] * (int32_t)a[2])
        - ((int32_t)state.y_buffer[1] * (int32_t)a[1]);

    int32_t output = floor_div_16384(temp);
    state.y_buffer[0] = (int16_t)output;
    return state.y_buffer[0];
}



int16_t emg_notch_fixed(EmgIirState &state, int16_t new_sample)
{
    return emg_iir_biquad_fixed(NOTCH_B, NOTCH_A, state, new_sample);
}
