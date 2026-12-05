// The frame profiler sums the time of marked code sections in each frame, and logs their means
// and maxima every few seconds of a mission. It runs while the `profiler` setting is on; while
// the setting is off, it keeps no hooks in the game vtables and records no times.
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

#include "mod.h"
#include "profiler.h"
#include "game_object.h"
#include "gc_screen.h"

#define PROFILE_REPORT_SECONDS 5.0        // length of each logged window
#define PROFILE_LINE_SIZE 512
#define SLOW_FRAME_SECONDS 0.010        // longer frames count as slow in the log

static const char *const SECTION_NAMES[PROFILE_SECTION_COUNT] = {
    "mod frame features (all)",
    "  grass tracks",
    "  fog of war frame",
    "terrain draw (game, with sky)",
    "  terrain renderer draw (mod)",
    "grass build and draw",
    "  grass setup",
    "  grass block search",
    "    block search jobs",
    "    block sort",
    "    block cache lookup",
    "  grass build (wall)",
    "  grass build (all job time)",
    "    jobs: block shadow, gust lists",
    "    jobs: ground (cache misses)",
    "    jobs: fog of war light",
    "    jobs: ground light",
    "    jobs: gusts and tracks",
    "    jobs: tuft vertices",
    "  grass tufts (calls)",
    "  grass solid draw",
    "    solid draw calls",
    "    solid slowest call",
    "detailed trees build and draw",
    "procedural trees build and draw",
    "static models draw (game)",
    "grass soft edges",
    "  edge draw calls",
    "  edge slowest call",
    "scene models draw (game)",
    "Direct3D draw calls (all)",
    "DirectDraw Flip and Blt (present)",
    "Direct3D Clear",
    "Direct3D BeginScene",
    "Direct3D EndScene",
    "terrain renderer draw calls",
    "soft edge sort",
    "grass build wait (frame end)",
    "scene (terrain start to frame end)",
    "outside the scene",
};

static double present_end_seconds;        // end of the last present, 0 before the first
static double scene_start_seconds;        // terrain draw start, 0 outside the scene

// `CD3duContext::UpdateFrame` (0x4085c4) shows the frame after the core frame event returns. It
// calls `Flip` or `Blt` (surface vtable `+0x2c` and `+0x14`) on the primary surface.
#define CONTEXT_PRIMARY_SURFACE 0x8c        // primary surface pointer in the D3DX context
// `RENDERER_DIRECT3D` holds the `IDirect3D7` pointer in the renderer. TODO: confirm the offset
// source.
#define RENDERER_DIRECT3D 0x4c

typedef HRESULT(WINAPI *SceneFunction)(IDirect3DDevice7 *device);

static void **begin_scene_entry;
static void **end_scene_entry;
static SceneFunction original_begin_scene;
static SceneFunction original_end_scene;

typedef HRESULT(WINAPI *SurfaceFlipFunction)(IDirectDrawSurface7 *surface,
                                             IDirectDrawSurface7 *target, DWORD flags);
typedef HRESULT(WINAPI *SurfaceBltFunction)(IDirectDrawSurface7 *surface, RECT *target_area,
                                            IDirectDrawSurface7 *source, RECT *source_area,
                                            DWORD flags, DDBLTFX *effects);

static void **flip_entry;
static void **blt_entry;
static SurfaceFlipFunction original_flip;
static SurfaceBltFunction original_blt;

static double frame_seconds_by_section[PROFILE_SECTION_COUNT];
static int frame_calls_by_section[PROFILE_SECTION_COUNT];
static double window_seconds_by_section[PROFILE_SECTION_COUNT];
static double window_max_seconds_by_section[PROFILE_SECTION_COUNT];
static long long window_calls_by_section[PROFILE_SECTION_COUNT];
static double worst_frame_seconds_by_section[PROFILE_SECTION_COUNT];
static double worst_frame_seconds;
static double window_frame_seconds;
static int window_frame_count;
static int window_slow_frame_count;
static long long window_number;
static double last_frame_seconds;          // 0 before the first frame
static double window_start_seconds;        // 0 before the first window
static bool is_profiling;                  // whether the profiler records and hooks


// `profiler_now` returns the performance counter time in seconds.
double profiler_now(void) {
    static double seconds_per_count;
    if (seconds_per_count == 0) {
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        seconds_per_count = 1.0 / (double)frequency.QuadPart;
    }
    LARGE_INTEGER count;
    QueryPerformanceCounter(&count);
    return (double)count.QuadPart * seconds_per_count;
}


// `profiler_add` adds the time since `start_seconds` to `section` for this frame. It adds
// nothing while the profiler is off.
void profiler_add(ProfileSection section, double start_seconds) {
    if (!is_profiling)
        return;
    frame_seconds_by_section[section] += profiler_now() - start_seconds;
    frame_calls_by_section[section]++;
}


// `profiler_add_amount` adds `seconds` and `call_count` calls to `section` for this frame. It
// adds nothing while the profiler is off.
void profiler_add_amount(ProfileSection section, double seconds, int call_count) {
    if (!is_profiling)
        return;
    frame_seconds_by_section[section] += seconds;
    frame_calls_by_section[section] += call_count;
}


// `clear_window_totals` resets the section sums, the section maxima and the frame counts of the
// log window. The section times of the worst frame stay; the first frame of the next window
// replaces them.
static void clear_window_totals(void) {
    memset(window_seconds_by_section, 0, sizeof window_seconds_by_section);
    memset(window_max_seconds_by_section, 0, sizeof window_max_seconds_by_section);
    memset(window_calls_by_section, 0, sizeof window_calls_by_section);
    worst_frame_seconds = 0;
    window_frame_seconds = 0;
    window_frame_count = 0;
    window_slow_frame_count = 0;
}


// `log_window_debug` logs the frame times of the window that ends, then one line per section.
static void log_window_debug(double window_seconds) {
    char line[PROFILE_LINE_SIZE];
    // A window without frames would divide by zero.
    int frame_count = window_frame_count > 0 ? window_frame_count : 1;
    mod_write_log("profiler: profile %.1f s: %d frames, frame mean %.2f ms, worst %.2f ms, %d "
                  "frames over %.0f ms, test window %d",
                  window_seconds, window_frame_count, 1000 * window_frame_seconds / frame_count,
                  1000 * worst_frame_seconds, window_slow_frame_count, 1000 * SLOW_FRAME_SECONDS,
                  profiler_is_test_window());
    for (int section_index = 0; section_index < PROFILE_SECTION_COUNT; section_index++) {
        snprintf(line, sizeof line,
                 "  %-32s mean %6.3f ms/frame, max %6.3f ms, %8.1f calls/frame, worst frame "
                 "%6.3f ms",
                 SECTION_NAMES[section_index],
                 1000 * window_seconds_by_section[section_index] / frame_count,
                 1000 * window_max_seconds_by_section[section_index],
                 (double)window_calls_by_section[section_index] / frame_count,
                 1000 * worst_frame_seconds_by_section[section_index]);
        mod_write_log("profiler: %s", line);
    }
}


// `profiler_mark_scene_start` starts the scene section of this frame at `start_seconds`, and adds
// the time since the end of the last present to the section outside the scene. It does nothing
// while the profiler is off.
void profiler_mark_scene_start(double start_seconds) {
    if (!is_profiling)
        return;
    scene_start_seconds = start_seconds;
    if (present_end_seconds > 0)
        frame_seconds_by_section[PROFILE_OUTSIDE_SCENE] += start_seconds - present_end_seconds;
}


// `note_frame` ends the frame since the last call: it adds the frame and section times to the
// window. Once the window lasts `PROFILE_REPORT_SECONDS`, it logs the window and starts the next
// one.
static void note_frame(bool is_mission) {
    // The scene section ends here, before the present of this frame.
    double now_seconds = profiler_now();
    if (scene_start_seconds > 0)
        frame_seconds_by_section[PROFILE_SCENE] += now_seconds - scene_start_seconds;
    scene_start_seconds = 0;
    if (last_frame_seconds > 0) {
        double frame_seconds = now_seconds - last_frame_seconds;
        window_frame_seconds += frame_seconds;
        window_frame_count++;
        if (frame_seconds > SLOW_FRAME_SECONDS)
            window_slow_frame_count++;
        for (int section_index = 0; section_index < PROFILE_SECTION_COUNT; section_index++) {
            double seconds = frame_seconds_by_section[section_index];
            window_seconds_by_section[section_index] += seconds;
            window_calls_by_section[section_index] += frame_calls_by_section[section_index];
            if (seconds > window_max_seconds_by_section[section_index])
                window_max_seconds_by_section[section_index] = seconds;
        }

        // The worst frame keeps its section times for the log.
        if (frame_seconds > worst_frame_seconds) {
            worst_frame_seconds = frame_seconds;
            memcpy(worst_frame_seconds_by_section, frame_seconds_by_section,
                   sizeof worst_frame_seconds_by_section);
        }
    }
    memset(frame_seconds_by_section, 0, sizeof frame_seconds_by_section);
    memset(frame_calls_by_section, 0, sizeof frame_calls_by_section);
    last_frame_seconds = now_seconds;

    // Windows that end outside a mission (`is_mission` false) are dropped without a log line.
    if (window_start_seconds == 0)
        window_start_seconds = now_seconds;
    double window_seconds = now_seconds - window_start_seconds;
    if (window_seconds < PROFILE_REPORT_SECONDS)
        return;
    if (is_mission)
        log_window_debug(window_seconds);

    // The next window starts empty.
    clear_window_totals();
    window_start_seconds = now_seconds;
    window_number++;
}


// `profiler_is_test_window` returns whether the current log window is a test window. Code under
// test runs its test variant in odd windows and its reference variant in even ones, and the log
// lines of neighboring windows compare the two.
bool profiler_is_test_window(void) {
    return window_number % 2 == 1;
}


// `note_present_end` adds the present time since `start_seconds` to the present section, and
// records when the present ends.
static void note_present_end(double start_seconds) {
    profiler_add(PROFILE_PRESENT, start_seconds);
    present_end_seconds = profiler_now();
}


// `hook_flip` times the `Flip` of the primary surface, and records when the present ends.
static HRESULT WINAPI hook_flip(IDirectDrawSurface7 *surface, IDirectDrawSurface7 *target,
                                DWORD flags) {
    double start_seconds = profiler_now();
    HRESULT result = original_flip(surface, target, flags);
    note_present_end(start_seconds);
    return result;
}


// `hook_blt` times the `Blt` of the primary surface, and records when the present ends.
static HRESULT WINAPI hook_blt(IDirectDrawSurface7 *surface, RECT *target_area,
                               IDirectDrawSurface7 *source, RECT *source_area, DWORD flags,
                               DDBLTFX *effects) {
    double start_seconds = profiler_now();
    HRESULT result = original_blt(surface, target_area, source, source_area, flags, effects);
    note_present_end(start_seconds);
    return result;
}


// `write_entry` overwrites the vtable `entry` with `method`, and returns whether the write worked.
static bool write_entry(void **entry, void *method) {
    DWORD old_protection;
    if (!VirtualProtect((void *)entry, sizeof *entry, PAGE_READWRITE, &old_protection))
        return false;
    *entry = method;
    VirtualProtect((void *)entry, sizeof *entry, old_protection, &old_protection);
    return true;
}


// `hook_begin_scene` times the Direct3D `BeginScene`.
static HRESULT WINAPI hook_begin_scene(IDirect3DDevice7 *device) {
    double start_seconds = profiler_now();
    HRESULT result = original_begin_scene(device);
    profiler_add(PROFILE_BEGIN_SCENE, start_seconds);
    return result;
}


// `hook_end_scene` times the Direct3D `EndScene`.
static HRESULT WINAPI hook_end_scene(IDirect3DDevice7 *device) {
    double start_seconds = profiler_now();
    HRESULT result = original_end_scene(device);
    profiler_add(PROFILE_END_SCENE, start_seconds);
    return result;
}


// `restore_scene_entries` writes the original `BeginScene` and `EndScene` back into the device
// vtable, and forgets the entries. An entry that no longer holds the hook is left alone; writing
// over it would undo the method that replaced the hook.
static void restore_scene_entries(void) {
    if (begin_scene_entry && *begin_scene_entry == (void *)hook_begin_scene)
        write_entry(begin_scene_entry, (void *)original_begin_scene);
    if (end_scene_entry && *end_scene_entry == (void *)hook_end_scene)
        write_entry(end_scene_entry, (void *)original_end_scene);
    begin_scene_entry = NULL;
    end_scene_entry = NULL;
}


// `watch_scene_entries` puts the `BeginScene` and `EndScene` hooks back into the game device
// vtable at each frame. The Direct3D runtime can replace device methods after their first calls
// (`DrawPrimitive` and `screen_scale_keep_device_hooks` in screen_scale.c); a hook written once
// could stop timing.
static void watch_scene_entries(void) {
    const void *renderer = gc_read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    IDirect3DDevice7 *device = renderer ? gc_read_pointer(renderer, RENDERER_DEVICE) : NULL;
    if (!device)
        return;

    // A device with another vtable gets the hooks, and the old vtable gets its methods back.
    void **current_begin_entry = (void **)&device->lpVtbl->BeginScene;
    if (current_begin_entry != begin_scene_entry)
        restore_scene_entries();
    begin_scene_entry = current_begin_entry;
    end_scene_entry = (void **)&device->lpVtbl->EndScene;

    // A method that replaced a hook becomes the method that the hook calls.
    if (*begin_scene_entry != (void *)hook_begin_scene) {
        original_begin_scene = (SceneFunction)*begin_scene_entry;
        write_entry(begin_scene_entry, (void *)hook_begin_scene);
    }
    if (*end_scene_entry != (void *)hook_end_scene) {
        original_end_scene = (SceneFunction)*end_scene_entry;
        write_entry(end_scene_entry, (void *)hook_end_scene);
    }
}


// `log_device_debug` is the `EnumDevices` callback of `log_devices_debug`. It logs the name and
// description of one device, the first part of its GUID, and whether it has hardware transform
// and lighting.
static HRESULT WINAPI log_device_debug(char *description, char *name,
                                       D3DDEVICEDESC7 *device_description, void *unused) {
    (void)unused;
    DWORD capabilities = device_description->dwDevCaps;
    bool is_hardware_transform = (capabilities & D3DDEVCAPS_HWTRANSFORMANDLIGHT) != 0;
    mod_write_log("profiler: device '%s' (%s), guid %08lx, hardware transform %d", name,
                  description, device_description->deviceGUID.Data1, is_hardware_transform);
    return D3DENUMRET_OK;
}


// `log_devices_debug` is a temporary log, written once, of the game device GUID and of every
// device that the game's `IDirect3D7` lists. The matching GUID shows which listed device the
// game draws with.
static void log_devices_debug(void) {
    static bool is_logged;
    const void *renderer = gc_read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    IDirect3D7 *direct3d = renderer ? gc_read_pointer(renderer, RENDERER_DIRECT3D) : NULL;
    IDirect3DDevice7 *device = renderer ? gc_read_pointer(renderer, RENDERER_DEVICE) : NULL;
    if (is_logged || !direct3d || !device)
        return;
    is_logged = true;

    // Only the first part of each GUID is logged; it is enough to tell the devices apart.
    D3DDEVICEDESC7 description;
    memset(&description, 0, sizeof description);
    device->lpVtbl->GetCaps(device, &description);
    mod_write_log("profiler: game device guid %08lx", description.deviceGUID.Data1);
    direct3d->lpVtbl->EnumDevices(direct3d, log_device_debug, NULL);
}


// `watch_present` keeps the scene hooks in the device vtable, and hooks `Flip` and
// `Blt` of the primary surface in the D3DX `context` once. Every surface of the primary surface
// class shares its vtable, and the present section also counts their `Flip` and `Blt` calls. At
// the first frame with a device, it also logs the device list.
static void watch_present(void *context) {
    watch_scene_entries();
    log_devices_debug();
    if (flip_entry)
        return;
    IDirectDrawSurface7 *primary = gc_read_pointer(context, CONTEXT_PRIMARY_SURFACE);
    if (!primary)
        return;

    // Both entries are hooked, or neither: `profiler_stop` restores them as a pair. During a
    // movie frame, `hook_show_movie_frame` (ui_scale.c) puts its own hook over `hook_blt`, and
    // writes `hook_blt` back afterward.
    void **candidate_flip_entry = (void **)&primary->lpVtbl->Flip;
    void **candidate_blt_entry = (void **)&primary->lpVtbl->Blt;
    original_flip = (SurfaceFlipFunction)*candidate_flip_entry;
    original_blt = (SurfaceBltFunction)*candidate_blt_entry;
    if (!write_entry(candidate_flip_entry, (void *)hook_flip))
        return;
    if (!write_entry(candidate_blt_entry, (void *)hook_blt)) {
        write_entry(candidate_flip_entry, (void *)original_flip);
        return;
    }
    flip_entry = candidate_flip_entry;
    blt_entry = candidate_blt_entry;
    mod_write_log("profiler: present timed on surface vtable %p", (void *)primary->lpVtbl);
}


// `profiler_stop` turns the profiler off, and writes the original device and surface methods back
// into their vtables. It must run before the loader unloads the core; the entries would otherwise
// point into freed code.
void profiler_stop(void) {
    is_profiling = false;
    restore_scene_entries();
    if (flip_entry) {
        write_entry(flip_entry, (void *)original_flip);
        write_entry(blt_entry, (void *)original_blt);
        flip_entry = NULL;
        blt_entry = NULL;
    }

    // Without this reset, a later start would count the time while off in its first frame, in
    // the scene sections, and in the length of its first window.
    memset(frame_seconds_by_section, 0, sizeof frame_seconds_by_section);
    memset(frame_calls_by_section, 0, sizeof frame_calls_by_section);
    clear_window_totals();
    last_frame_seconds = 0;
    window_start_seconds = 0;
    present_end_seconds = 0;
    scene_start_seconds = 0;
}


// `profiler_update_frame` runs at each frame. While `is_profiler_on`, it ends the frame for the
// profile and keeps the present and scene hooks in place. At the first frame with the setting
// off, it removes the hooks with `profiler_stop`.
void profiler_update_frame(void *context, bool is_profiler_on, bool is_mission) {
    if (!is_profiler_on) {
        if (is_profiling)
            profiler_stop();
        return;
    }
    is_profiling = true;
    note_frame(is_mission);
    watch_present(context);
}
