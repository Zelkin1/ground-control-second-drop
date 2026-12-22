// The patch noise of the grass: smooth random levels over the map, from which the grass build
// (grass_build.cpp) takes its bare patches and the tuft builder (grass_tuft.cpp) its color and
// size patches.
#pragma once

#include <cmath>
#include <cstdint>

#include "fast_math.h"
#include "hashing.h"
#include "rng.h"

namespace grass {

// `grass::findPatchNoise` returns the value noise at (`x`, `y`), in lattice cells, for pattern
// `salt`: a level from 0 to 1 that changes smoothly over the map, unrelated between salts.
inline float findPatchNoise(float x, float y, uint32_t salt) {
    // Smooth steps, unlike a linear blend, leave no crease along the lattice lines.
    int cornerX = static_cast<int>(std::floor(x));
    int cornerY = static_cast<int>(std::floor(y));
    float xFraction = smoothStep(0.0f, 1.0f, x - cornerX);
    float yFraction = smoothStep(0.0f, 1.0f, y - cornerY);

    // `cornerLevels[i][j]` belongs to the lattice corner (`cornerX + j`, `cornerY + i`).
    float cornerLevels[2][2];
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 2; j++) {
            uint32_t state = rng::start(hashing::mixCell(cornerX + j, cornerY + i, salt));
            cornerLevels[i][j] = rng::drawFraction(state);
        }
    }
    float lowRowLevel = cornerLevels[0][0] + xFraction * (cornerLevels[0][1] - cornerLevels[0][0]);
    float highRowLevel =
        cornerLevels[1][0] + xFraction * (cornerLevels[1][1] - cornerLevels[1][0]);
    float level = lowRowLevel + yFraction * (highRowLevel - lowRowLevel);
    return level;
}

}
