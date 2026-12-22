// This header exposes the tuft builder (grass_tuft.cpp) to the grass build jobs (grass_build.cpp):
// `grass::addTuft`, and the size and lean constants from which the build finds the largest tuft.
#pragma once

#include <cstdint>
#include <span>

#include "grass_draw.h"
#include "grass_ground.h"
#include "grass_shadows.h"
#include "grass_trample.h"
#include "grass_view.h"
#include "vector.h"

namespace grass {

// Shortest random tuft height, in meters, before scaling.
constexpr float minTuftHeightM = 1.25f;
// Largest random height added to `minTuftHeightM`.
constexpr float tuftHeightSpreadM = 2.2f;
// Largest fraction by which a size patch changes the tuft height.
constexpr float maxPatchHeightFraction = 0.18f;
// Smallest tuft width divided by its height, and the largest random ratio added to it.
constexpr float minTuftWidthRatio = 1.0f;
constexpr float tuftWidthRatioSpread = 0.4f;
// Largest wind and downwash lean: the horizontal move of the top per tuft height.
constexpr float maxTuftLean = 1.2f;
constexpr float flatLeanRad = 1.22f;        // lean angle of a fully bent trampled tuft, 70 degrees

// `grass::addTuft` writes a quad per piece of the tuft cut by the unit shadows of `Shadows` into
// `Vertices` (`quadVertexCount` long or more), and returns the vertex count, or 0 outside the
// view.
int addTuft(const View_ &View,
            const GroundSample_ &GroundSample,
            std::span<const float, colorChannels> channelsLight,
            scene::WorldPoint_ Root,
            uint32_t &randomState,
            float sizeFactor,
            float gustStrength,
            V2 downwash,
            const TrampledGrass_ *Trampled,
            const GroundTables_ &Ground,
            const BlockShadows_ &Shadows,
            std::span<Vertex_> Vertices);

}
