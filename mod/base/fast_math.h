// This header gives the mod a fast sine, cosine, and exponential, for code that calls them many
// times per frame, such as the grass tuft build: in the 32-bit MinGW runtime, `sinf` takes about
// 40 ns and `expf` about 54 ns per call, and the polynomials here a few ns, with errors below
// 4e-6. It also holds small math helpers, such as the square, the clamp, and the smooth step.
#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <emmintrin.h>
#include <numbers>

constexpr float pi = std::numbers::pi_v<float>;
// The sine uses Taylor factors of x^3 to x^9, for angles from -1/4 to 1/4 turn.
constexpr float turnsPerRad = 1.0f / (2.0f * pi);
constexpr float quarterTurn = 0.25f;
constexpr float halfTurn = 0.5f;
constexpr float sineFactor3 = -1.0f / 6.0f;
constexpr float sineFactor5 = 1.0f / 120.0f;
constexpr float sineFactor7 = -1.0f / 5040.0f;
constexpr float sineFactor9 = 1.0f / 362880.0f;
// The exponential uses Taylor factors of t^2 to t^6, and the normal floats from 2^-126 to 2^127.
constexpr float log2E = std::numbers::log2e_v<float>;
constexpr float ln2 = std::numbers::ln2_v<float>;
constexpr float expFactor2 = 0.5f;
constexpr float expFactor3 = 1.0f / 6.0f;
constexpr float expFactor4 = 1.0f / 24.0f;
constexpr float expFactor5 = 1.0f / 120.0f;
constexpr float expFactor6 = 1.0f / 720.0f;
constexpr float minExp2Power = -126.0f;
constexpr float maxExp2Power = 127.0f;
constexpr int floatExponentBias = 127;
constexpr int floatMantissaBits = 23;
constexpr float percentPerWhole = 100.0f;        // a value in percent divided by it is a fraction


// `squared` returns `value` times itself, as the type of `value * value` after promotion, such
// as `int` for a `uint8_t` value. It is `constexpr`, so that array sizes can use it.
template <typename T> constexpr auto squared(T value) {
    return value * value;
}


// `roundToInt` returns `value` rounded with the SSE rounding mode, to the nearest whole number
// unless other code changed the mode.
inline int roundToInt(float value) {
    return _mm_cvtss_si32(_mm_set_ss(value));
}


// `floorDivide` returns `value` / `divisor` (not 0) rounded toward minus infinity, unlike `/`,
// which rounds toward 0; for a power-of-2 `divisor`, the result matches an arithmetic right shift.
inline int floorDivide(int value, int divisor) {
    int quotient = value / divisor;
    int remainder = value % divisor;
    if (remainder != 0 && (remainder < 0) != (divisor < 0))
        quotient--;
    return quotient;
}


// `floorModulo` returns the remainder of `floorDivide` (`divisor` not 0), with the sign of
// `divisor`: from 0 to `divisor` - 1 for a positive `divisor`, also for a negative `value`.
inline int floorModulo(int value, int divisor) {
    return value - floorDivide(value, divisor) * divisor;
}


// `clampFloat` limits `value` to the range from `low` to `high`. Unlike `std::clamp`, it accepts
// `low` above `high`: it then returns `low` for a `value` below `low`, and `high` otherwise.
inline float clampFloat(float value, float low, float high) {
    if (value < low)
        return low;
    if (value > high)
        return high;
    return value;
}


// `smoothStep` rises smoothly from 0 at `start` to 1 at `end`, and returns the result at the
// nearer edge outside that range. The edges must differ; `end` may be below `start`.
inline float smoothStep(float start, float end, float value) {
    float fraction = std::clamp((value - start) / (end - start), 0.0f, 1.0f);
    float smoothedFraction = squared(fraction) * (3.0f - 2.0f * fraction);
    return smoothedFraction;
}


// `sineTurns` returns the sine of the angle `turns`, in turns (1 turn is 2 pi radians).
inline float sineTurns(float turns) {
    // The series is accurate only within 1/4 turn of 0; sin(1/2 turn - a) = sin(a) folds the rest.
    float reducedTurns = turns - roundToInt(turns);
    if (reducedTurns > quarterTurn)
        reducedTurns = halfTurn - reducedTurns;
    else if (reducedTurns < -quarterTurn)
        reducedTurns = -halfTurn - reducedTurns;

    float x = 2.0f * pi * reducedTurns;
    float x2 = squared(x);
    float series = sineFactor7 + x2 * sineFactor9;
    series = sineFactor5 + x2 * series;
    series = sineFactor3 + x2 * series;
    float angleSine = x * (1.0f + x2 * series);
    return angleSine;
}


// `cosineTurns` returns the cosine of the angle `turns`, in turns.
inline float cosineTurns(float turns) {
    return sineTurns(turns + quarterTurn);
}


// `sine` returns the sine of the angle `radians`, like `sinf`.
inline float sine(float radians) {
    return sineTurns(radians * turnsPerRad);
}


// `cosine` returns the cosine of the angle `radians`, like `cosf`.
inline float cosine(float radians) {
    return cosineTurns(radians * turnsPerRad);
}


// `exponential` returns e to the power `value`, like `expf`. Results that would fall below 2^-126
// or above 2^127 are clamped to these limits.
inline float exponential(float value) {
    // e^v = 2^n * e^t, with n = v * log2(e) rounded, and t the rest of v * log2(e), times ln 2.
    float power = std::clamp(value * log2E, minExp2Power, maxExp2Power);
    int wholePower = roundToInt(power);

    float t = (power - wholePower) * ln2;
    float series = expFactor5 + t * expFactor6;
    series = expFactor4 + t * series;
    series = expFactor3 + t * series;
    series = expFactor2 + t * series;
    series = 1.0f + t * series;
    series = 1.0f + t * series;

    // The clamp limits the exponent bits of 2^`wholePower` to 1-254, the range of normal floats.
    uint32_t bits = static_cast<uint32_t>(wholePower + floatExponentBias) << floatMantissaBits;
    float scale = std::bit_cast<float>(bits);
    float powerOfE = series * scale;
    return powerOfE;
}
