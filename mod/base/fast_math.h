#ifndef FAST_MATH_H
#define FAST_MATH_H

#include <emmintrin.h>
#include <stdint.h>
#include <string.h>

// These functions compute a fast sine, cosine and exponential. They are used in code that calls
// them many times per frame. In the 32-bit MinGW runtime, `sinf` takes about 40 ns and `expf`
// about 54 ns per call on the test machine, and the grass build calls them for each tuft. The
// polynomials here take a few ns, with errors below 4e-6.

// The sine uses Taylor factors of x^3 to x^9, for angles from -1/4 to 1/4 turn.
#define TURN_RADIANS 6.28318531f
#define RADIANS_TO_TURNS 0.159154943f
#define QUARTER_TURN 0.25f
#define HALF_TURN_SHARE 0.5f
#define SINE_FACTOR_3 (-1.0f / 6.0f)
#define SINE_FACTOR_5 (1.0f / 120.0f)
#define SINE_FACTOR_7 (-1.0f / 5040.0f)
#define SINE_FACTOR_9 (1.0f / 362880.0f)
// The exponential uses e^v = 2^n · e^(f · ln 2), with `n` the power of 2 rounded to a whole
// number and `f` the rest, from -1/2 to 1/2. The Taylor factors of t^2 to t^6 give e^t. The power
// limits keep 2^n a normal float, and its exponent bits are `n` plus the bias.
#define LOG2_E 1.44269504f
#define LN_2 0.693147181f
#define EXP_FACTOR_2 0.5f
#define EXP_FACTOR_3 (1.0f / 6.0f)
#define EXP_FACTOR_4 (1.0f / 24.0f)
#define EXP_FACTOR_5 (1.0f / 120.0f)
#define EXP_FACTOR_6 (1.0f / 720.0f)
#define MIN_EXP2_POWER (-126.0f)
#define MAX_EXP2_POWER 127.0f
#define FLOAT_EXPONENT_BIAS 127
#define FLOAT_MANTISSA_BITS 23


// `round_to_int` returns `value` rounded with the SSE rounding mode, to the nearest whole number
// unless other code changed the mode.
static inline int round_to_int(float value) {
    return _mm_cvtss_si32(_mm_set_ss(value));
}


// `floor_divide` returns `value` divided by `divisor`, rounded down toward minus infinity. The C
// `/` operator rounds toward 0 instead. For a power-of-2 `divisor`, the result matches an
// arithmetic right shift, also for a negative `value`. `divisor` must not be 0.
static inline int floor_divide(int value, int divisor) {
    int quotient = value / divisor;
    int remainder = value % divisor;
    if (remainder != 0 && (remainder < 0) != (divisor < 0))
        quotient--;
    return quotient;
}


// `sine_turns` returns the sine of the angle `turns`, in turns (1 turn is 2 pi radians).
static inline float sine_turns(float turns) {
    // The angle is reduced to -1/2 to 1/2 turn, then folded with sin(1/2 turn - a) = sin(a) to
    // -1/4 to 1/4 turn. The series is accurate in that range.
    float reduced = turns - (float)round_to_int(turns);
    if (reduced > QUARTER_TURN)
        reduced = HALF_TURN_SHARE - reduced;
    else if (reduced < -QUARTER_TURN)
        reduced = -HALF_TURN_SHARE - reduced;
    float x = TURN_RADIANS * reduced;        // folded angle in radians
    float x_squared = x * x;
    float series = SINE_FACTOR_7 + x_squared * SINE_FACTOR_9;
    series = SINE_FACTOR_5 + x_squared * series;
    series = SINE_FACTOR_3 + x_squared * series;
    return x * (1 + x_squared * series);
}


// `cosine_turns` returns the cosine of the angle `turns`, in turns.
static inline float cosine_turns(float turns) {
    return sine_turns(turns + QUARTER_TURN);
}


// `sine` returns the sine of the angle `radians`, like `sinf`.
static inline float sine(float radians) {
    return sine_turns(radians * RADIANS_TO_TURNS);
}


// `cosine` returns the cosine of the angle `radians`, like `cosf`.
static inline float cosine(float radians) {
    return cosine_turns(radians * RADIANS_TO_TURNS);
}


// `exponential` returns e to the power `value`, like `expf`. Results below 2^-126 and above
// 2^127 are held at these limits.
static inline float exponential(float value) {
    float power = value * LOG2_E;
    if (power < MIN_EXP2_POWER)
        power = MIN_EXP2_POWER;
    if (power > MAX_EXP2_POWER)
        power = MAX_EXP2_POWER;
    int whole_power = round_to_int(power);
    float t = (power - (float)whole_power) * LN_2;        // rest of the power, as a power of e
    float series = EXP_FACTOR_5 + t * EXP_FACTOR_6;
    series = EXP_FACTOR_4 + t * series;
    series = EXP_FACTOR_3 + t * series;
    series = EXP_FACTOR_2 + t * series;
    series = 1 + t * series;
    series = 1 + t * series;

    // 2^`whole_power` is built from its float exponent bits, with a zero mantissa.
    uint32_t scale_bits = (uint32_t)(whole_power + FLOAT_EXPONENT_BIAS) << FLOAT_MANTISSA_BITS;
    float scale;
    memcpy(&scale, &scale_bits, sizeof scale);
    return series * scale;
}

#endif
