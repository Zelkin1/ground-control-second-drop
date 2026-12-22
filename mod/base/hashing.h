// This header gives repeatable 32-bit hashes, which turn small or similar inputs, such as the seed
// of a random sequence, into well-spread bits.
#pragma once

#include <cstdint>

namespace hashing {

// Odd factors that spread the coordinates and the salt of a cell; TODO: confirm their source
constexpr uint32_t xFactor = 0x8da6b343u;
constexpr uint32_t yFactor = 0xd8163841u;
constexpr uint32_t saltFactor = 0xcb1ab31fu;
// Factors and shifts of the published "lowbias32" hash, tuned for a low bias
constexpr uint32_t mixFactor1 = 0x7feb352du;
constexpr uint32_t mixFactor2 = 0x846ca68bu;
constexpr int mixShift1 = 16;
constexpr int mixShift2 = 15;
// Knuth's multiplicative hash factor: a prime near 2^32 divided by the golden ratio
constexpr uint32_t knuthFactor = 2654435761u;


// `hashing::mixBits` mixes the bits of `value` with the "lowbias32" steps, so that two inputs that
// differ in one bit give unrelated results. It maps 0 to 0.
constexpr uint32_t mixBits(uint32_t value) {
    value ^= value >> mixShift1;
    value *= mixFactor1;
    value ^= value >> mixShift2;
    value *= mixFactor2;
    value ^= value >> mixShift1;
    return value;
}


// `hashing::mixCell` mixes the coordinates of a grid cell and `salt` into 32 well-spread bits.
// Another `salt` gives an unrelated hash for the same cell.
constexpr uint32_t mixCell(int x, int y, uint32_t salt) {
    uint32_t bits = static_cast<uint32_t>(x) * xFactor;
    bits ^= static_cast<uint32_t>(y) * yFactor;
    bits ^= salt * saltFactor;
    uint32_t hash = mixBits(bits);
    return hash;
}

}
