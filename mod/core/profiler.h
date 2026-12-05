// This header declares the frame profiler of profiler.c. While the `profiler` setting is on, the
// profiler sums the time of the marked code sections in each frame, and logs their means and
// maxima.

#ifndef PROFILER_H
#define PROFILER_H

#include <stdbool.h>

// Timed code sections, in the order of their log lines. The order must match `SECTION_NAMES` in
// profiler.c; otherwise, the log would print each time under the wrong name.
typedef enum {
    PROFILE_FRAME_FEATURES,
    PROFILE_TRAMPLE,
    PROFILE_FOG_FRAME,
    PROFILE_TERRAIN_DRAW,
    PROFILE_TERRAIN_RENDERER,
    PROFILE_GRASS,
    PROFILE_GRASS_SETUP,
    PROFILE_GRASS_BLOCKS,
    PROFILE_GRASS_BLOCK_JOBS,
    PROFILE_GRASS_BLOCK_SORT,
    PROFILE_GRASS_CACHE_LOOKUP,
    PROFILE_GRASS_BUILD,
    PROFILE_GRASS_JOB_BUSY,
    PROFILE_GRASS_STAGE_BLOCK_LISTS,
    PROFILE_GRASS_STAGE_GROUND,
    PROFILE_GRASS_STAGE_FOG,
    PROFILE_GRASS_STAGE_LIGHT,
    PROFILE_GRASS_STAGE_WIND_TRACKS,
    PROFILE_GRASS_STAGE_TUFT,
    PROFILE_GRASS_TUFTS,
    PROFILE_GRASS_DRAW,
    PROFILE_GRASS_SOLID_CALLS,
    PROFILE_GRASS_SOLID_SLOWEST_CALL,
    PROFILE_TREES,
    PROFILE_PROCEDURAL_TREES,
    PROFILE_STATIC_MODELS,
    PROFILE_GRASS_EDGES,
    PROFILE_GRASS_EDGE_CALLS,
    PROFILE_GRASS_EDGE_SLOWEST_CALL,
    PROFILE_SCENE_MODELS,
    PROFILE_DRAW_CALLS,
    PROFILE_PRESENT,
    PROFILE_CLEAR,
    PROFILE_BEGIN_SCENE,
    PROFILE_END_SCENE,
    PROFILE_RENDERER_DRAW_CALLS,
    PROFILE_EDGE_SORT,
    PROFILE_GRASS_BUILD_WAIT,
    PROFILE_SCENE,
    PROFILE_OUTSIDE_SCENE,
    PROFILE_SECTION_COUNT
} ProfileSection;

// `profiler_now` returns the performance counter time in seconds. A timed section starts with it
// and ends with `profiler_add`.
double profiler_now(void);

// `profiler_add` adds the time since `start_seconds` and one call to `section` for this frame,
// and `profiler_add_amount` adds a measured time and call count. Both add nothing while the
// profiler is off.
void profiler_add(ProfileSection section, double start_seconds);
void profiler_add_amount(ProfileSection section, double seconds, int call_count);

// `profiler_update_frame` runs once per shown frame with the D3DX `context` of that frame. While
// `is_profiler_on`, it ends the frame for the profile and hooks the present and scene methods;
// at the first frame with it off, it stops the profiler. A log window that ends while
// `is_mission` is false is dropped without a log line.
void profiler_update_frame(void *context, bool is_profiler_on, bool is_mission);

// `profiler_is_test_window` returns whether the current log window is a test window. Code under
// test runs its test variant in odd windows and its reference variant in even ones.
bool profiler_is_test_window(void);

// `profiler_mark_scene_start` starts the scene section of this frame at `start_seconds`.
void profiler_mark_scene_start(double start_seconds);

// `profiler_stop` turns the profiler off and removes its vtable hooks. It must run before the
// loader unloads the core; the vtable entries would otherwise point into freed code.
void profiler_stop(void);

#endif
