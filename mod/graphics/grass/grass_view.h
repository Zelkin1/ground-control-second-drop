// This header defines the inputs of one frame that the grass build jobs (grass_build.cpp,
// grass_tuft.cpp) read: the camera, the `grass_*` settings, and the wind.
#pragma once

#include "scene_view.h"
#include "grass_wind.h"

namespace grass {

// Inputs of one frame for the grass build, filled by `prepareGrassDraw` (grass.cpp).
struct View_ {
    // Camera of the current frame.
    const scene::View_ *scene;        // game view, with a projection that gives screen pixels
    float rightX;                     // unit map vector toward the right edge of the screen
    float rightY;
    // Grass settings, from `readGrassSettings`.
    float rangeM;                   // grass range, a flat distance from the camera
    float rangeFadeM;               // length of the fade at the end of the range
    float candidateFraction;        // largest fraction of the candidate tufts of a cell that grow
    float sizeScale;                // size factor of all tufts, `grass_size`
    float brightnessScale;          // brightness factor of all tufts, `grass_brightness`
    float gustSheenScale;           // factor of the gust sheen on seen ground, `grass_gust_sheen`
    float gustSheenFogScale;        // sheen factor under the fog of war, `grass_gust_sheen_fog`
    bool hasBarePatches;            // `grass_sparsity` is above 0
    float bareLevel;                // noise level at the middle of the edge of the bare patches
    // Ground bump, wind, and unit tracks of the current frame.
    float bumpLevel;          // mean level of the bump texture, 0 to 1; 1 without bump mapping
    const Wind_ *wind;        // from `grass::readWind`
    bool isTrampleOn;         // `grass_trample` setting
    float gameSec;            // game clock, for the ages of the unit tracks
};

}
