// This header exposes the tuft build (grass_build.cpp) to the grass draw (grass.cpp). The build
// fills one of two vertex buffers with the tufts of the visible grass blocks, in parallel jobs of
// the workers.cpp pool, while the draw shows the other buffer. `grass::startBuild` and
// `grass::waitForBuild` run on the thread of the draw.
#pragma once

#include <span>

#include "grass_draw.h"
#include "workers.h"

namespace grass {

// Defined in grass_view.h and grass_ground.h; the build functions take them by reference.
struct View_;
struct GroundTables_;

// Most tuft quads per build; a tuft cut by unit shadows has one quad per piece.
constexpr int maxQuads = 160000;
constexpr int maxBuildJobs = 64;                               // most jobs, one per processor
constexpr int maxVertices = maxQuads * quadVertexCount;        // vertices of each vertex buffer
static_assert(maxBuildJobs <= workers::maxJobs, "the pool queues all build jobs at once");

// State of the tuft build, owned by the grass draw (grass.cpp), which passes it to each call.
struct BuildStatus_ {
    int jobCount = 1;                // build jobs, set from the processor count at install
    int bufferIndex = 0;             // vertex buffer of the most recently started build
    bool isPending = false;          // jobs submitted and not yet waited for
    int builtVertexCount = 0;        // vertices of the most recently finished build
    // Tufts per build job, in job order, of the most recently finished build; valid until the
    // second `grass::startBuild` after it, which fills the same vertex buffer again.
    std::span<const VertexSlice_> builtSlices;
};

// `grass::startBuild` submits the jobs that fill the vertex buffer not used by the previous build
// with the tufts visible in `FrameView`, from copies of the inputs. No build may be pending.
void startBuild(BuildStatus_ &Status, const View_ &FrameView, const GroundTables_ &FrameGround);

// `grass::waitForBuild` waits for the jobs of `grass::startBuild`, then sets `Status.builtSlices`
// to the tufts that each job wrote, and `Status.builtVertexCount` to their vertex count.
void waitForBuild(BuildStatus_ &Status);

}
