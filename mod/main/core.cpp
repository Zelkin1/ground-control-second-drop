// This file holds the entry point of the reloadable core (gcsd_core.dll). `start_core` reads
// gcsd_settings.ini and installs the hooks of each feature, and the functions in `coreApi`
// receive the game events that the loader forwards. The core logs through the loader, and the
// loader owns gcsd.log.
#include <cpuid.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <windows.h>

#include "mod.h"
#include "core.h"
#include "game_textures.h"
#include "gameplay.h"
#include "keyboard.h"
#include "graphics.h"
#include "interface.h"
#include "overlay.h"
#include "pathfinding.h"
#include "profiler.h"
#include "settings.h"
#include "sound.h"
#include "timer.h"
#include "workers.h"

using namespace std;

namespace {

constexpr int cpuidFeaturesLeaf = 1;        // `cpuid` leaf of the feature bits
constexpr uint32_t cpuidExtendedLeaf =
    0x80000000u;        // leaf of the highest extended leaf number
constexpr uint32_t cpuidBrandFirstLeaf = 0x80000002u;        // first leaf of the CPU brand text
constexpr int cpuidBrandLeafCount = 3;        // each holds 16 bytes of the brand text
constexpr int cpuidBrandLength = cpuidBrandLeafCount * 16;        // bytes of brand text
constexpr int logLineSize = 512;
constexpr int statusTextSize = 64;
constexpr int keyTextSize = 64;        // each key line has at most 26 characters
constexpr int hudKey = VK_F10;         // shows or hides the HUD text

// State of the HUD text switch, toggled by `hudKey` in a mission.
struct HudToggle_ {
    bool isVisible = true;          // whether the HUD text shows
    bool wasKeyDown = false;        // whether `hudKey` was down at the previous mission frame
};

// Mod settings: only the log is on until `start_core` loads them, also in a reloaded core.
constinit settings::ModConfig_ Config = {
    .isLogOn = true,
};

constinit HudToggle_ HudToggle;
constinit SYSTEMTIME LoadTime = {};        // local time of the core load, shown in the HUD text
constinit const api::CoreHost_ *Host = nullptr;


// `logCpuFeatures` logs the CPU name and whether it has SSE2 and SSE4.1, with a warning when
// one of them is missing.
void logCpuFeatures() {
    char brand[cpuidBrandLength + 1] = "unknown CPU";
    unsigned int highestExtendedLeaf = __get_cpuid_max(cpuidExtendedLeaf, nullptr);
    unsigned int lastBrandLeaf = cpuidBrandFirstLeaf + cpuidBrandLeafCount - 1;
    if (highestExtendedLeaf >= lastBrandLeaf) {
        for (int i = 0; i < cpuidBrandLeafCount; i++) {
            unsigned int registers[4] = {};
            __get_cpuid(cpuidBrandFirstLeaf + i, &registers[0], &registers[1], &registers[2],
                        &registers[3]);
            int brandOffset = i * static_cast<int>(sizeof registers);
            memcpy(&brand[brandOffset], registers, sizeof registers);
        }
        brand[cpuidBrandLength] = '\0';
    }
    // Some CPU models pad the brand text with leading spaces.
    const char *name = brand;
    while (*name == ' ') {
        name++;
    }
    // build.sh lets the compiler use SSE2 and SSE4.1 in any core function.
    unsigned int eax = 0;
    unsigned int ebx = 0;
    unsigned int ecx = 0;
    unsigned int edx = 0;
    __get_cpuid(cpuidFeaturesLeaf, &eax, &ebx, &ecx, &edx);
    bool hasSse2 = (edx & bit_SSE2) != 0;
    bool hasSse41 = (ecx & bit_SSE4_1) != 0;
    mod::writeLog("core: CPU: %s; SSE2 %s, SSE4.1 %s", name, hasSse2 ? "yes" : "no",
                  hasSse41 ? "yes" : "no");
    if (!hasSse2 || !hasSse41)
        mod::writeLog("core: CPU: the mod needs SSE2 and SSE4.1, the game could crash");
}


// `noteFrameStart` runs the per-frame work of each feature, and in a mission queues the HUD text
// for the next frame: mod state, frame rate, clock, core load time, and mod keys.
void noteFrameStart(void *context) {
    // The grass build jobs read the fog of war and the tracks, which the updates below change.
    grass::finishBuild();

    // `prof::updateFrame` measures while `profiler` is on, and logs only in a mission.
    bool isMission = bridge::isMissionRunning();
    prof::updateFrame(context, Config.isProfilerOn, isMission);

    double featuresStartSec = timer::readClockSec();
    int frameRate = overlay::startFrame();
    ui::noteFrame();
    middle_rotate::noteFrame();
    crush::noteFrame(isMission && switches::IsCrushOn);
    boarding::noteFrame(isMission && switches::IsSquadBoardingOn,
                        switches::IsBoardingActiveTestOn);

    double trampleStartSec = timer::readClockSec();
    grass::noteTrampleFrame(isMission);
    prof::add(prof::TimedSection::GRASS_TRACKS, trampleStartSec);
    double fogStartSec = timer::readClockSec();
    fog::noteFrame(isMission);
    prof::add(prof::TimedSection::FOG_FRAME, fogStartSec);
    drop::queueCallBadge();
    prof::add(prof::TimedSection::FRAME_FEATURES, featuresStartSec);

    // Screenshots work in the menus too, the HUD and its keys only in a mission.
    bool isSavePending = shot::noteFrame(context);
    if (!isMission)
        return;
    if (keyboard::isNewPress(hudKey, HudToggle.wasKeyDown))
        HudToggle.isVisible = !HudToggle.isVisible;

    // The texture key is read before the HUD check, so that it works while the HUD is hidden.
    tex::noteSwitchFrame();

    // The next frame is saved as a screenshot while one is pending, and must not show the text.
    if (!HudToggle.isVisible || isSavePending)
        return;

    SYSTEMTIME Now;
    GetLocalTime(&Now);
    char statusText[statusTextSize];
    snprintf(statusText, sizeof statusText,
             "GC Second Drop: on   %d fps   %02d:%02d:%02d   updated %02d:%02d:%02d", frameRate,
             Now.wHour, Now.wMinute, Now.wSecond, LoadTime.wHour, LoadTime.wMinute,
             LoadTime.wSecond);

    // The codes of F1 to F12 are consecutive, so that `code - VK_F1 + 1` is the key number.
    char hudKeyText[keyTextSize];
    char textureKeyText[keyTextSize];
    char screenshotKeyText[keyTextSize];
    snprintf(hudKeyText, sizeof hudKeyText, "F%d: show/hide this text", hudKey - VK_F1 + 1);
    snprintf(textureKeyText, sizeof textureKeyText, "F%d: original/mod textures",
             tex::switchKey - VK_F1 + 1);
    snprintf(screenshotKeyText, sizeof screenshotKeyText, "F%d: screenshot",
             shot::key - VK_F1 + 1);
    const char *lines[] = {statusText, hudKeyText, textureKeyText, screenshotKeyText};
    overlay::queueHudText(lines);
}


// `stopCore` undoes the core changes in the game before the unload, saves the blocked-disc
// records, and stops the workers, which would crash in unloaded code. TODO: confirm the order.
void stopCore() {
    prof::stop();
    grass::finishBuild();
    workers::stop();
    bridge::stop();
    res::stop();
    ui::stop();
    hardware::stop();
    tex::stopLarge();
    terrain::stopDetailRange();
    beams::stopWidth();

    // The gc.exe import slot of `CreateFileA` points into the core until this step restores it.
    tex::stopSwitch();
    drop::storeBlockedDiscs();
}


// `noteMapLoaded` prepares the features for the new map, such as the Mod options that wait
// for a mission start, the grass, and the fog of war, then calls `bridge::noteMapLoaded`.
void noteMapLoaded(const char *mapName) {
    options::applyPendingValues();
    grass::noteMapLoaded(mapName);
    grass::logHiddenWeeds();
    drop::noteMapLoaded();

    // A new map can reuse the previous heightmap address, and has other squads to follow.
    fog::noteMapLoaded();
    focus::noteMapLoaded();
    bridge::noteMapLoaded(mapName);

    // After a core reload, the records saved by `stopCore` are restored after the clear above.
    drop::restoreBlockedDiscs();
}


constexpr api::CoreApi_ coreApi = {
    .apiVersion = api::layoutVersion,
    .noteSquadUpdate = bridge::noteSquadUpdate,
    .noteRoute = bridge::noteRoute,
    .tickFormationMover = bridge::tickFormationMover,
    .noteMapLoaded = noteMapLoaded,
    .noteSquadDestroyed = bridge::noteSquadDestroyed,
    .noteFrameStart = noteFrameStart,
    .stopCore = stopCore,
    .getCoreHeap = core::getHeap,
    .noteGroupPositions = groups::noteGroupPositions,
};

}        // --------------------- END namespace ---------------------


// `mod::writeLog` formats a line and passes it to the loader, which writes it to gcsd.log.
void mod::writeLog(const char *format, ...) {
    // A line logged before `start_core` would otherwise read through a null `Host`.
    if (!Host || !Config.isLogOn)
        return;

    char line[logLineSize];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof line, format, arguments);
    va_end(arguments);
    Host->writeLogLine(line);
}


// `mod::getGameFolderPath` returns the folder of gc.exe that the loader found.
const char *mod::getGameFolderPath() {
    return Host->gameFolderPath;
}


// `start_core` is the export that the loader calls after each core load. It reads the settings,
// installs the feature hooks, and returns the event functions, or `nullptr` for another version.
extern "C" __declspec(dllexport) const api::CoreApi_ *start_core(
    const api::CoreHost_ *LoaderHost) {
    // A `api::CoreHost_` of another version can have another field layout.
    if (LoaderHost->apiVersion != api::layoutVersion)
        return nullptr;

    // The load time shows in the HUD text as the time of the most recent core update.
    Host = LoaderHost;
    GetLocalTime(&LoadTime);

    // `options::start` saves the option defaults before `settings::load` replaces them.
    options::start(Config);
    settings::load(Config);
    bridge::start();
    logCpuFeatures();

    // The loader removes these hooks at unload, and hooks only the base mover tick (0x50e5b0).
    api::InstallHookFunction install = Host->installGameHook;
    bridge::installHoverTickHook(install);
    click::installHook(install);
    reverse_order::installHook(install, Config);
    crush::installHook(install);
    slow::installHook(install, Config);
    budget::installHook(install);
    apc::installHooks(install);
    drop::installCallHooks(install, Config);
    drop::installHealHooks(install);
    drop::installFactionFix(install);
    middle_rotate::installHook(install);
    focus::installHook(install, Config);
    music::installHook(install, Config);
    voice::installHook(install, Config);
    res::installHook(install, Config);
    ui::installHook(install, Config);
    options::installHooks(install);
    title::installHooks(install);

    // Fonts load at game start, and the mod makes HD copies only of fonts loaded after its hook.
    fonts::installHooks(install);
    overlay::installHook(install);
    grass::installHooks(install, Config);
    grass::installWeedHook(install, Config);
    terrain::installRenderer(install, Config);
    hardware::install();
    fog::installHooks(install, Config);
    fog::installMinimapHook(install, Config);
    terrain::installDetailRange();
    beams::installWidth();
    tex::installLarge();
    tex::installSwitch();
    game_tex::installHooks(install);
    return &coreApi;
}
