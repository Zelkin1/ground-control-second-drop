// This header gives every area repeatable random numbers from the 32-bit xorshift generator.
// Each draw advances a state stored by the caller, so that a start state gives the same numbers
// on every run.
#pragma once

#include <cstdint>

namespace rng {

// Shifts published with the 32-bit xorshift generator (Marsaglia, 2003).
constexpr int firstLeftShift = 13;
constexpr int rightShift = 17;
constexpr int secondLeftShift = 5;
constexpr int fractionBits = 24;        // top state bits of each draw; a float holds 24 exactly
constexpr float fractionSteps = 16777216.0f;        // 2^`fractionBits`
// Start state for 0 bits: 2^32 divided by the golden ratio; any well-spread value would do.
constexpr uint32_t fallbackState = 0x9e3779b9u;

// `rng::start` returns `bits` as a generator state, or `fallbackState` in place of the state 0,
// which draws only 0. Hash a small seed first (`hashing::mixBits`), whose first draws lie near 0.
constexpr uint32_t start(uint32_t bits) {
    uint32_t state = bits != 0 ? bits : fallbackState;
    return state;
}


// `rng::drawFraction` advances `state` and returns a number from 0 up to, but not including, 1.
constexpr float drawFraction(uint32_t &state) {
    state ^= state << firstLeftShift;
    state ^= state >> rightShift;
    state ^= state << secondLeftShift;
    float fraction = (state >> (32 - fractionBits)) / fractionSteps;
    return fraction;
}


// `rng::drawSignedFraction` advances `state` and returns a number from -1 up to, but not
// including, 1.
constexpr float drawSignedFraction(uint32_t &state) {
    float fraction = 2.0f * drawFraction(state) - 1.0f;
    return fraction;
}


// `rng::drawIndex` advances `state` and returns an index from 0 to `count` - 1, each about
// equally likely, for a `count` from 1 to 2^24.
constexpr int drawIndex(uint32_t &state, int count) {
    // No clamp: the largest fraction, 1 - 2^-24, times `count` rounds below `count`.
    int index = static_cast<int>(drawFraction(state) * count);
    return index;
}

}
