// This header declares the frame profiler of profiler.cpp. While the `profiler` setting is on, the
// profiler sums the time of the marked code sections in each frame, and logs their means and
// maxima.

#pragma once

namespace prof {

// Timed code sections, in the order of their log lines and of `sectionNames` (profiler.cpp).
enum class TimedSection {
    FRAME_FEATURES,
    GRASS_TRACKS,
    FOG_FRAME,
    TERRAIN_DRAW,
    TERRAIN_RENDERER,
    GRASS,
    GRASS_SETUP,
    GRASS_BLOCK_SEARCH,
    GRASS_BLOCK_JOBS,
    GRASS_BLOCK_SORT,
    GRASS_CACHE_LOOKUP,
    GRASS_BUILD,
    GRASS_JOB_BUSY,
    GRASS_STAGE_BLOCK_LISTS,
    GRASS_STAGE_GROUND,
    GRASS_STAGE_FOG,
    GRASS_STAGE_LIGHT,
    GRASS_STAGE_WIND_TRACKS,
    GRASS_STAGE_TUFT,
    GRASS_TUFTS,
    GRASS_DRAW,
    GRASS_SOLID_CALLS,
    GRASS_SOLID_SLOWEST_CALL,
    STATIC_MODELS,
    GRASS_EDGES,
    GRASS_EDGE_CALLS,
    GRASS_EDGE_SLOWEST_CALL,
    SCENE_MODELS,
    DRAW_CALLS,
    PRESENT,
    CLEAR,
    BEGIN_SCENE,
    END_SCENE,
    RENDERER_DRAW_CALLS,
    EDGE_SORT,
    GRASS_BUILD_WAIT,
    SCENE,
    OUTSIDE_SCENE,
    COUNT
};

// `prof::add` adds the time since `startSec` and one call, and `prof::addTotals` a measured time
// and call count, to `section` for the current frame; both do nothing while the profiler is off.
void add(TimedSection section, double startSec);
void addTotals(TimedSection section, double sec, int count);

// `prof::updateFrame` is called once per shown frame of the D3DX `context`. It times the frame
// while `isProfilerOn`, or stops the profiler. It logs each 5 s window that ends in a mission.
void updateFrame(void *context, bool isProfilerOn, bool isMission);

// `prof::isTestWindow` returns whether the current log window is a test window. Code under
// test runs its test variant in odd windows and its reference variant in even ones.
bool isTestWindow();

// `prof::markSceneStart` starts the scene section at `startSec` and adds the time since the
// previous present call ended to `TimedSection::OUTSIDE_SCENE`, unless the profiler is off.
void markSceneStart(double startSec);

// `prof::stop` turns the profiler off and removes its vtable hooks. It must run before the
// loader unloads the core; the vtable entries would otherwise point into unloaded code.
void stop();

}
