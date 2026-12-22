// This header exposes the interface changes in mod/interface/ (screenshots, click deselect, camera
// control, screen sizes, interface scale, and the options pages) to the core start (core.cpp) and
// to the other areas of the mod. Each `installHook` and `installHooks` logs its failures.
#pragma once

#include <windows.h>

#include "core_api.h"

// Screenshots (ui/screenshot.cpp).
namespace shot {

constexpr int key = VK_F12;        // screenshot key, also listed in the HUD text of core.cpp

// `shot::noteFrame`, called each frame, saves the render buffer of `context` in the frame that
// follows a screenshot key press, and returns true in the preceding call: queue no HUD text.
[[nodiscard]] bool noteFrame(void *context);

}

// Click deselect (ui/ground_click.cpp).
namespace click {

// `click::installHook` makes a left click on ground with no unit under the cursor deselect every
// squad without moving any.
void installHook(api::InstallHookFunction installGameHook);

}

// Middle button rotation (camera/middle_rotate.cpp).
namespace middle_rotate {

// `middle_rotate::installHook` lets the held middle mouse button turn the camera. The rotation
// speed option of the game scales the turn.
void installHook(api::InstallHookFunction installGameHook);

// `middle_rotate::noteFrame` runs at each frame end, so that a hold that the game stopped
// checking, as while a selection box is open, starts again at the cursor.
void noteFrame();

}

// Group focus and wheel zoom (camera/group_focus.cpp).
namespace focus {

// `focus::installHook` inverts the wheel zoom, sets three zoom levels from 15 to 130 m with
// `camera_zoom_range`, and makes a double press of a group key follow the group's next squad.
void installHook(api::InstallHookFunction installGameHook);

// `focus::noteMapLoaded` stops the camera follow at each map load, because the new mission has a
// new game interface and other squads.
void noteMapLoaded();

}

// Modern and borderless screen sizes (menu/resolution.cpp).
namespace res {

// `res::installHook` adds the modern screen sizes and the borderless window to the video menu,
// and patches the keyboard setup, so that a window that covers the game does not stop it.
void installHook(api::InstallHookFunction installGameHook);

// `res::stop` sets the video menu from a modern size back to 1024x768 before a core unload, so
// that the game holds no menu index that only the mod knows.
void stop();

}

// Interface scale (ui/ui_scale.cpp).
namespace ui {

// `ui::installHook` hooks the game's drawing to stretch the interface from a smaller layout to
// the screen at the modern and borderless sizes, and adds the scale sliders to the General page.
void installHook(api::InstallHookFunction installGameHook);

// `ui::stop` gives the renderer and the in-game interface the screen size back, and removes
// the device hooks before a core unload.
void stop();

// `ui::noteFrame` runs each frame. Once `ui::installHook` has run, its first call starts the
// interface scaling if the renderer already runs at a modern or borderless size.
void noteFrame();

}

// Title screen (menu/title_screen.cpp).
namespace title {

// `title::installHooks` adds the Second Drop logo and the mod version to the title
// screen, and slows the menu background movie. When a hook fails, only its change is skipped.
void installHooks(api::InstallHookFunction installGameHook);

}

// The Mod options page, the "second drop" tab of the game options, and the mod sliders that other
// files register to the General options page (menu/mod_options.cpp).
namespace options {

constexpr int labelBytes = 64;        // bytes of a slider label, ending null included

enum class SliderPlace {
    BEFORE_EFFECTS,        // between the voice and the effects volume sliders
    PAGE_END,              // after the game's sliders, at the end of the page
};

// One mod slider: its place, its value functions, and the label and range that the page shows.
struct ModSlider_ {
    SliderPlace place;                 // where the General page build adds the slider
    float defaultValue;                // value that the Reset button sets
    float (*getValue)();               // returns the current mod value, shown when the page opens
    void (*apply)(float value);        // runs at Accept, only for a changed value
    // `prepare` sets `label`, and may change the range, at each page build. `voiceLabel` is the
    // label of the game's voice slider, in the game language, or null.
    void (*prepare)(ModSlider_ &ModSlider, const char *voiceLabel);
    char label[labelBytes];        // name shown on the page; set by `prepare`
    float minValue;                // value at the left end of the bar
    float maxValue;                // value at the right end of the bar
    float *menuValueSlot;          // shown value, in the game heap; set by `registerSlider`
};

// `options::registerSlider`, called before `options::installHooks`, adds a copy of `NewSlider`
// to the General options page, or returns false for a fifth slider or a full game heap.
[[nodiscard]] bool registerSlider(const ModSlider_ &NewSlider);

// `options::start` stores the page defaults as the saved values. Call it before `settings::load`,
// whose values replace them.
void start();

// `options::noteOptionValue` records `valueText` as the saved value of the settings table row
// `index`, if a page shows that row. `settings::load` calls it for each line that it applied.
void noteOptionValue(int index, const char *valueText);

// `options::applyPendingValues` applies the settings that wait for a mission start and were
// accepted since the previous map load. It runs at each map load.
void applyPendingValues();

// `options::installHooks` hooks the General page build, the slider binding and draw, the options
// load and save, which fill and save the Mod page, and the list update, for wheel scrolling.
void installHooks(api::InstallHookFunction installGameHook);

}
