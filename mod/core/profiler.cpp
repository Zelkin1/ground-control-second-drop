// The frame profiler sums the time of marked code sections in each frame, and logs their means
// and maxima every few seconds of a mission. It runs while the `profiler` setting is on; while
// the setting is off, the DirectDraw and Direct3D vtables hold none of its hooks, and no times
// are recorded.
#include <algorithm>
#include <span>
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

#include "mod.h"
#include "profiler.h"
#include "directx_vtables.h"
#include "game_object.h"
#include "gc_screen.h"
#include "protected_memory.h"
#include "timer.h"

using namespace std;

namespace {

constexpr double logWindowSec = 5.0;          // length of each logged window
constexpr double slowFrameSec = 0.010;        // longer frames count as slow in the log
constexpr int sectionCount = static_cast<int>(prof::TimedSection::COUNT);

// Log labels, in the order of `prof::TimedSection`, indented under the section that they belong
// to.
const char *const sectionNames[sectionCount] = {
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

// Times and call counts of one timed section.
struct SectionTimes_ {
    double frameSec = 0;              // time in the current frame
    int frameCalls = 0;               // calls in the current frame
    double windowSec = 0;             // sum of the frame times in the log window
    double windowMaxSec = 0;          // longest frame time in the log window
    long long windowCalls = 0;        // calls in the log window
    double worstFrameSec = 0;         // time in the worst frame of the log window
};

// Profiler switch, log window totals, and frame time marks.
struct Profiler_ {
    bool isOn = false;        // whether the profiler records and hooks
    // Log window
    double windowStartSec = 0;             // 0 before the first window
    int windowNumber = 0;                  // windows since the start; odd ones are test windows
    double windowFrameSec = 0;             // sum of the frame times
    double windowWorstFrameSec = 0;        // longest frame time
    int windowFrameCount = 0;
    int windowSlowFrameCount = 0;        // frames longer than `slowFrameSec`
    // Frame marks
    double sceneStartSec = 0;              // terrain draw start, 0 outside the scene
    double presentEndSec = 0;              // end of the most recent present, 0 before the first
    double previousFrameEndSec = 0;        // 0 before the first frame
};

// Hooked vtable entries, `nullptr` while unset, and the surface whose `Flip` and `Blt` are timed.
struct VtableHooks_ {
    void **beginSceneEntry = nullptr;
    void **endSceneEntry = nullptr;
    void **flipEntry = nullptr;
    void **bltEntry = nullptr;
    IDirectDrawSurface7 *primarySurface = nullptr;        // read from the D3DX context each frame
};

// Original device and surface methods that the hooks of this file replace.
struct Originals_ {
    directx::SceneFunction beginScene = nullptr;
    directx::SceneFunction endScene = nullptr;
    directx::SurfaceFlipFunction flip = nullptr;
    directx::SurfaceBltFunction blt = nullptr;
};

constinit Originals_ Orig;
constinit Profiler_ Profiler;
constinit VtableHooks_ VtableHooks;
constinit SectionTimes_ SectionsTimes[sectionCount];


// `clearWindowTotals` resets the section sums and maxima and the frame counts of the log window.
// The first frame of the next window replaces the section times of the worst frame.
void clearWindowTotals(Profiler_ &Profiler, span<SectionTimes_, sectionCount> SectionsTimes) {
    for (SectionTimes_ &Times : SectionsTimes) {
        Times.windowSec = 0;
        Times.windowMaxSec = 0;
        Times.windowCalls = 0;
    }
    Profiler.windowWorstFrameSec = 0;
    Profiler.windowFrameSec = 0;
    Profiler.windowFrameCount = 0;
    Profiler.windowSlowFrameCount = 0;
}


// `logWindow` logs the frame times of the window that ends, then one line per section.
void logWindow(double windowSec,
               const Profiler_ &Profiler,
               span<const SectionTimes_, sectionCount> SectionsTimes) {

    // `noteFrame` counted the frame that ends the window, so that the frame count is above 0.
    int frameCount = Profiler.windowFrameCount;
    mod::writeLog("profiler: profile %.1f s: %d frames, frame mean %.2f ms, worst %.2f ms, %d "
                  "frames over %.0f ms, test window %d",
                  windowSec, frameCount, 1000 * Profiler.windowFrameSec / frameCount,
                  1000 * Profiler.windowWorstFrameSec, Profiler.windowSlowFrameCount,
                  1000 * slowFrameSec, prof::isTestWindow() ? 1 : 0);
    for (int i = 0; i < sectionCount; i++) {
        mod::writeLog("profiler:   %-32s mean %6.3f ms/frame, max %6.3f ms, %8.1f calls/frame, "
                      "worst frame %6.3f ms",
                      sectionNames[i], 1000 * SectionsTimes[i].windowSec / frameCount,
                      1000 * SectionsTimes[i].windowMaxSec,
                      static_cast<double>(SectionsTimes[i].windowCalls) / frameCount,
                      1000 * SectionsTimes[i].worstFrameSec);
    }
}


// `noteFrame` adds the frame and section times since the previous call to the window, and logs
// the window and starts the next one once it lasts `logWindowSec`.
void noteFrame(bool isMission,
               Profiler_ &Profiler,
               span<SectionTimes_, sectionCount> SectionsTimes) {

    // The scene section ends here, before the present of the current frame.
    double nowSec = timer::readClockSec();
    if (Profiler.sceneStartSec > 0) {
        int sceneIndex = static_cast<int>(prof::TimedSection::SCENE);
        SectionsTimes[sceneIndex].frameSec += nowSec - Profiler.sceneStartSec;
    }
    Profiler.sceneStartSec = 0;

    if (Profiler.previousFrameEndSec > 0) {
        double frameSec = nowSec - Profiler.previousFrameEndSec;
        Profiler.windowFrameSec += frameSec;
        Profiler.windowFrameCount++;
        if (frameSec > slowFrameSec)
            Profiler.windowSlowFrameCount++;
        for (SectionTimes_ &Times : SectionsTimes) {
            Times.windowSec += Times.frameSec;
            Times.windowCalls += Times.frameCalls;
            Times.windowMaxSec = max(Times.windowMaxSec, Times.frameSec);
        }
        // The section times of the worst frame are stored for the log.
        if (frameSec > Profiler.windowWorstFrameSec) {
            Profiler.windowWorstFrameSec = frameSec;
            for (SectionTimes_ &Times : SectionsTimes) {
                Times.worstFrameSec = Times.frameSec;
            }
        }
    }
    for (SectionTimes_ &Times : SectionsTimes) {
        Times.frameSec = 0;
        Times.frameCalls = 0;
    }
    Profiler.previousFrameEndSec = nowSec;

    // Windows that end outside a mission (`isMission` false) are dropped without a log line.
    if (Profiler.windowStartSec == 0)
        Profiler.windowStartSec = nowSec;
    double windowSec = nowSec - Profiler.windowStartSec;
    if (windowSec < logWindowSec)
        return;
    if (isMission)
        logWindow(windowSec, Profiler, SectionsTimes);

    clearWindowTotals(Profiler, SectionsTimes);
    Profiler.windowStartSec = nowSec;
    Profiler.windowNumber++;
}


// `notePresentEnd` adds the present time since `startSec` to the present section, and
// records in `Profiler` when the present ends.
void notePresentEnd(double startSec, Profiler_ &Profiler) {
    prof::add(prof::TimedSection::PRESENT, startSec);
    Profiler.presentEndSec = timer::readClockSec();
}


// `hookFlip` times the `Flip` of the primary surface, and records when the present ends. The other
// surfaces of its class share the hooked vtable, and their calls are not timed.
HRESULT WINAPI hookFlip(IDirectDrawSurface7 *Surface, IDirectDrawSurface7 *Target, DWORD flags) {
    double startSec = timer::readClockSec();
    HRESULT result = Orig.flip(Surface, Target, flags);
    if (Surface == VtableHooks.primarySurface)
        notePresentEnd(startSec, Profiler);
    return result;
}


// `hookBlt` times the `Blt` of the primary surface, and records when the present ends. The other
// surfaces of its class share the hooked vtable, and their calls are not timed.
HRESULT WINAPI hookBlt(IDirectDrawSurface7 *Surface,
                       RECT *TargetArea,
                       IDirectDrawSurface7 *Source,
                       RECT *SourceArea,
                       DWORD flags,
                       DDBLTFX *Effects) {

    double startSec = timer::readClockSec();
    HRESULT result = Orig.blt(Surface, TargetArea, Source, SourceArea, flags, Effects);
    if (Surface == VtableHooks.primarySurface)
        notePresentEnd(startSec, Profiler);
    return result;
}


// `hookBeginScene` times the Direct3D `BeginScene`.
HRESULT WINAPI hookBeginScene(IDirect3DDevice7 *Device) {
    double startSec = timer::readClockSec();
    HRESULT result = Orig.beginScene(Device);
    prof::add(prof::TimedSection::BEGIN_SCENE, startSec);
    return result;
}


// `hookEndScene` times the Direct3D `EndScene`.
HRESULT WINAPI hookEndScene(IDirect3DDevice7 *Device) {
    double startSec = timer::readClockSec();
    HRESULT result = Orig.endScene(Device);
    prof::add(prof::TimedSection::END_SCENE, startSec);
    return result;
}


// `restoreSceneEntries` writes the original `BeginScene` and `EndScene` back into the device
// vtable, except over a method that replaced the hook, and clears the stored entries.
void restoreSceneEntries(VtableHooks_ &VtableHooks, const Originals_ &OrigMethods) {
    void *beginHook = reinterpret_cast<void *>(hookBeginScene);
    void *endHook = reinterpret_cast<void *>(hookEndScene);

    // TODO: confirm that a write back cannot fail once the hook write worked.
    if (VtableHooks.beginSceneEntry && *VtableHooks.beginSceneEntry == beginHook)
        static_cast<void>(memory::writeFunctionPointer<directx::SceneFunction>(
            VtableHooks.beginSceneEntry, OrigMethods.beginScene));
    if (VtableHooks.endSceneEntry && *VtableHooks.endSceneEntry == endHook)
        static_cast<void>(memory::writeFunctionPointer<directx::SceneFunction>(
            VtableHooks.endSceneEntry, OrigMethods.endScene));
    VtableHooks.beginSceneEntry = nullptr;
    VtableHooks.endSceneEntry = nullptr;
}


// `rewriteSceneHooks` writes the scene hooks back into the vtable of the game device `Device` at
// each frame, because the Direct3D runtime can replace device methods after their first calls.
void rewriteSceneHooks(IDirect3DDevice7 *Device,
                       VtableHooks_ &VtableHooks,
                       Originals_ &OrigMethods) {

    // Only one vtable is hooked at a time, because `prof::stop` restores only the stored entries.
    void **vtable = directx::getVtable(Device);
    void **beginEntry = &vtable[directx::beginSceneSlot];
    void **endEntry = &vtable[directx::endSceneSlot];
    if (beginEntry != VtableHooks.beginSceneEntry)
        restoreSceneEntries(VtableHooks, OrigMethods);
    VtableHooks.beginSceneEntry = beginEntry;
    VtableHooks.endSceneEntry = endEntry;

    // The hook calls a method that replaced it; a failed write is retried in the next frame.
    if (*beginEntry != reinterpret_cast<void *>(hookBeginScene)) {
        OrigMethods.beginScene = reinterpret_cast<directx::SceneFunction>(*beginEntry);
        static_cast<void>(
            memory::writeFunctionPointer<directx::SceneFunction>(beginEntry, hookBeginScene));
    }
    if (*endEntry != reinterpret_cast<void *>(hookEndScene)) {
        OrigMethods.endScene = reinterpret_cast<directx::SceneFunction>(*endEntry);
        static_cast<void>(
            memory::writeFunctionPointer<directx::SceneFunction>(endEntry, hookEndScene));
    }
}


// `installPresentHooks` stores the primary surface of the D3DX `context`, which a screen change
// replaces, and hooks `Flip` and `Blt` of its class once.
void installPresentHooks(void *context, VtableHooks_ &VtableHooks, Originals_ &OrigMethods) {
    IDirectDrawSurface7 *PrimarySurface = gc::readPointer(context, gc::contextPrimarySurface);
    VtableHooks.primarySurface = PrimarySurface;
    if (VtableHooks.flipEntry || !PrimarySurface)
        return;

    // Both entries are hooked or neither, for `prof::stop`.
    void **vtable = directx::getVtable(PrimarySurface);
    void **candidateFlipEntry = &vtable[directx::flipSlot];
    void **candidateBltEntry = &vtable[directx::bltSlot];
    OrigMethods.flip = reinterpret_cast<directx::SurfaceFlipFunction>(*candidateFlipEntry);
    OrigMethods.blt = reinterpret_cast<directx::SurfaceBltFunction>(*candidateBltEntry);
    if (!memory::writeFunctionPointer<directx::SurfaceFlipFunction>(candidateFlipEntry, hookFlip))
        return;
    if (!memory::writeFunctionPointer<directx::SurfaceBltFunction>(candidateBltEntry, hookBlt)) {
        // TODO: confirm that this write back cannot fail once the `Flip` write worked.
        static_cast<void>(memory::writeFunctionPointer<directx::SurfaceFlipFunction>(
            candidateFlipEntry, OrigMethods.flip));
        return;
    }
    VtableHooks.flipEntry = candidateFlipEntry;
    VtableHooks.bltEntry = candidateBltEntry;
    mod::writeLog("profiler: present timed on surface vtable %p", static_cast<void *>(vtable));
}

}        // --------------------- END namespace ---------------------


// `prof::add` adds the time since `startSec` and one call to `section` for the current frame. It
// adds nothing while the profiler is off.
void prof::add(prof::TimedSection section, double startSec) {
    if (!Profiler.isOn)
        return;
    int sectionIndex = static_cast<int>(section);
    SectionsTimes[sectionIndex].frameSec += timer::readClockSec() - startSec;
    SectionsTimes[sectionIndex].frameCalls++;
}


// `prof::addTotals` adds `sec` and `count` calls to `section` for the current frame. It adds
// nothing while the profiler is off.
void prof::addTotals(prof::TimedSection section, double sec, int count) {
    if (!Profiler.isOn)
        return;
    int sectionIndex = static_cast<int>(section);
    SectionsTimes[sectionIndex].frameSec += sec;
    SectionsTimes[sectionIndex].frameCalls += count;
}


// `prof::markSceneStart` starts the scene section at `startSec`, and adds the time since the end
// of the previous present to the section outside the scene, unless the profiler is off.
void prof::markSceneStart(double startSec) {
    if (!Profiler.isOn)
        return;
    Profiler.sceneStartSec = startSec;
    if (Profiler.presentEndSec > 0) {
        int outsideIndex = static_cast<int>(prof::TimedSection::OUTSIDE_SCENE);
        SectionsTimes[outsideIndex].frameSec += startSec - Profiler.presentEndSec;
    }
}


// `prof::isTestWindow` returns whether the current log window is a test window: odd windows run
// the test variant and even ones the reference variant, for log lines that compare them.
bool prof::isTestWindow() {
    bool isTest = Profiler.windowNumber % 2 == 1;
    return isTest;
}


// `prof::stop` turns the profiler off and writes the original methods back into their vtables.
// It must run before the core unloads; the entries would otherwise point into freed code.
void prof::stop() {
    restoreSceneEntries(VtableHooks, Orig);
    if (VtableHooks.flipEntry) {
        // TODO: confirm that these writes cannot fail once the hook writes worked.
        static_cast<void>(memory::writeFunctionPointer<directx::SurfaceFlipFunction>(
            VtableHooks.flipEntry, Orig.flip));
        static_cast<void>(memory::writeFunctionPointer<directx::SurfaceBltFunction>(
            VtableHooks.bltEntry, Orig.blt));
        VtableHooks.flipEntry = nullptr;
        VtableHooks.bltEntry = nullptr;
    }

    // The next start of the profiler must not count the time during which it was off.
    Profiler = Profiler_{.windowNumber = Profiler.windowNumber};
    for (SectionTimes_ &Times : SectionsTimes) {
        Times = {};
    }
}


// `prof::updateFrame` ends the profiled frame and installs or rewrites the vtable hooks while
// `isProfilerOn`; at the first frame with the setting off, it removes them with `prof::stop`.
void prof::updateFrame(void *context, bool isProfilerOn, bool isMission) {
    if (!isProfilerOn) {
        if (Profiler.isOn)
            prof::stop();
        return;
    }
    Profiler.isOn = true;
    noteFrame(isMission, Profiler, SectionsTimes);

    // Before the game creates its device, only the present hooks are installed.
    const void *renderer = gc::readRenderer();
    IDirect3DDevice7 *Device = nullptr;
    if (renderer)
        Device = gc::readPointer(renderer, gc::rendererDevice);
    if (Device)
        rewriteSceneHooks(Device, VtableHooks, Orig);
    installPresentHooks(context, VtableHooks, Orig);
}
