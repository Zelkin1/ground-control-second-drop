// The tests in this file check the vector helpers (vector.h) and the fast math functions
// (fast_math.h) against the C library results. tests/run_tests.sh builds and runs them.

#include <float.h>
#include <math.h>
#include <stdbool.h>

#include "vector.h"
#include "fast_math.h"
#include "check.h"

#define VECTOR_TOLERANCE 1e-6f                  // tolerance for vector components
#define MIN_DIRECTION_LENGTH_SQUARED 1e-6f      // shorter vectors give the fallback direction
#define ANGLE_STEP_COUNT 4000                   // steps between the first and last sampled angle
#define ANGLE_RANGE_TURNS 4.0f                  // angles range from -4 to 4 turns
// fast_math.h states errors below 4e-6. The trigonometry and exponential tests use that bound.
#define MAX_TRIG_ERROR 4e-6f
#define EXP_STEP_COUNT 4000                     // steps between the first and last sampled input
#define MIN_EXP_INPUT (-80.0f)
#define MAX_EXP_INPUT 80.0f
#define MAX_EXP_RELATIVE_ERROR 4e-6f            // the fast_math.h bound, as a relative error
// e^200 lies above 2^127, and e^-200 below 2^-126. `exponential` holds both results at these
// limits.
#define EXP_LIMIT_INPUT 200.0f
#define DIVIDEND_LIMIT 1000                     // dividends range from -1000 to 1000


// `is_near` returns true when `value` differs from `expected` by at most `tolerance`.
static bool is_near(float value, float expected, float tolerance) {
    return fabsf(value - expected) <= tolerance;
}


// `is_near_v2` returns true when the components of `value` lie within `VECTOR_TOLERANCE` of
// `expected_x` and `expected_y`.
static bool is_near_v2(V2 value, float expected_x, float expected_y) {
    return is_near(value.x, expected_x, VECTOR_TOLERANCE) &&
           is_near(value.y, expected_y, VECTOR_TOLERANCE);
}


// `test_vector_helpers` checks each vector.h helper on small vectors with exact results.
static void test_vector_helpers(void) {
    // Arithmetic, lengths, and directions
    V2 a = v2(3, 4);
    V2 b = v2(-1, 2);
    V2 sum = add(a, b);
    V2 difference = sub(a, b);
    V2 product = mul(a, 2);
    V2 right = get_right(v2(0, 1));
    V2 direction = get_direction(a, MIN_DIRECTION_LENGTH_SQUARED, v2(0, 0));
    V2 fallback_direction = get_direction(v2(0, 0), MIN_DIRECTION_LENGTH_SQUARED, v2(1, 0));
    check(is_near_v2(sum, 2, 6), "add", 0);
    check(is_near_v2(difference, 4, 2), "sub", 0);
    check(is_near_v2(product, 6, 8), "mul", 0);
    check(dot(a, b) == 5, "dot", 0);
    check(det2(a, b) == 10, "det2", 0);
    check(length_squared(a) == 25, "length_squared", 0);
    check(len(a) == 5, "len", 0);
    check(is_near_v2(right, 1, 0), "get_right", 0);
    check(is_near_v2(direction, 0.6f, 0.8f), "get_direction", 0);
    check(is_near_v2(fallback_direction, 1, 0), "get_direction", 1);

    // Conversion into the frame of a facing direction and back
    V2 forward = v2(1, 0);
    V2 frame_offset = get_frame_offset(v2(2, 5), forward);
    V2 map_offset = get_map_offset(frame_offset, forward);
    check(is_near_v2(frame_offset, -5, 2), "get_frame_offset", 0);
    check(is_near_v2(map_offset, 2, 5), "get_map_offset", 0);

    // Values below, above, and inside the clamp range
    check(clamp_float(5, 0, 1) == 1, "clamp_float", 0);
    check(clamp_float(-1, 0, 1) == 0, "clamp_float", 1);
    check(clamp_float(0.5f, 0, 1) == 0.5f, "clamp_float", 2);
}


// `test_round_to_int` checks that `round_to_int` rounds to the nearest whole number.
static void test_round_to_int(void) {
    check(round_to_int(2.4f) == 2, "round_to_int", 0);
    check(round_to_int(2.6f) == 3, "round_to_int", 1);
    check(round_to_int(-2.6f) == -3, "round_to_int", 2);

    // The default SSE rounding mode rounds halves to the even neighbor.
    check(round_to_int(2.5f) == 2, "round_to_int", 3);
    check(round_to_int(3.5f) == 4, "round_to_int", 4);
}


// `test_trigonometry` compares `sine`, `cosine`, and `sine_turns` with `sinf` and `cosf` at
// evenly spaced angles over several turns. The range covers the angle reduction to one turn.
static void test_trigonometry(void) {
    for (int step_index = 0; step_index <= ANGLE_STEP_COUNT; step_index++) {
        float turns = ANGLE_RANGE_TURNS * ((float)step_index / ANGLE_STEP_COUNT * 2 - 1);
        float radians = turns * TURN_RADIANS;
        float library_sine = sinf(radians);
        float fast_sine = sine(radians);
        float fast_cosine = cosine(radians);
        float fast_turn_sine = sine_turns(turns);
        check(is_near(fast_sine, library_sine, MAX_TRIG_ERROR), "sine", step_index);
        check(is_near(fast_cosine, cosf(radians), MAX_TRIG_ERROR), "cosine", step_index);
        check(is_near(fast_turn_sine, library_sine, MAX_TRIG_ERROR), "sine_turns", step_index);
    }
}


// `test_exponential` compares `exponential` with `expf` at evenly spaced inputs, then checks that
// it holds very small and very large results at 2^-126 and 2^127.
static void test_exponential(void) {
    // The error is relative; the results span many powers of 2.
    float input_span = MAX_EXP_INPUT - MIN_EXP_INPUT;
    for (int step_index = 0; step_index <= EXP_STEP_COUNT; step_index++) {
        float value = MIN_EXP_INPUT + input_span * (float)step_index / EXP_STEP_COUNT;
        float expected = expf(value);
        float relative_error = fabsf(exponential(value) - expected) / expected;
        check(relative_error <= MAX_EXP_RELATIVE_ERROR, "exponential", step_index);
    }

    // `FLT_MIN` is 2^-126, the smallest normal float.
    check(exponential(-EXP_LIMIT_INPUT) == FLT_MIN, "exponential limits", 0);
    check(exponential(EXP_LIMIT_INPUT) == ldexpf(1, 127), "exponential limits", 1);
}


// `test_floor_divide` compares `floor_divide` with a floating-point floor for each dividend from
// -1000 to 1000. The divisors include negative ones, powers of 2, and other numbers.
static void test_floor_divide(void) {
    const int divisors[] = {1, 2, 3, 4, 7, 256, -3, -4};
    int divisor_count = sizeof divisors / sizeof divisors[0];
    int case_index = 0;
    for (int divisor_index = 0; divisor_index < divisor_count; divisor_index++) {
        int divisor = divisors[divisor_index];
        for (int value = -DIVIDEND_LIMIT; value <= DIVIDEND_LIMIT; value++) {
            int expected = (int)floor((double)value / divisor);
            check(floor_divide(value, divisor) == expected, "floor_divide", case_index);
            case_index++;
        }
    }
}


int main(void) {
    test_vector_helpers();
    test_round_to_int();
    test_trigonometry();
    test_exponential();
    test_floor_divide();
    return report_checks("test_vector_math");
}
