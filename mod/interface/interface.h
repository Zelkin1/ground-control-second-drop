#ifndef INTERFACE_H
#define INTERFACE_H

#include <stdbool.h>

#include "core_api.h"
#include "settings.h"

// The interface changes in mod/interface/ cover screenshots, click deselect, ground rings, camera
// control, screen sizes, interface scale, and the options pages. Each `*_install_hook` and
// `*_install_hooks` function does nothing while its feature is off, and logs the hooks that fail.

// Virtual key that saves a screenshot (screenshot.c). The HUD text in core.c lists it while the
// `screenshot` setting is on.
#define SCREENSHOT_KEY VK_F12

// `screenshot_note_frame` runs each frame. It saves a screenshot in the frame after a press of
// the screenshot key, and shows the path of the last saved file.
void screenshot_note_frame(void *context);
// `screenshot_is_pending` returns whether `screenshot_note_frame` saves a screenshot in the
// next frame. No HUD text should be queued then; otherwise, it would show in the picture.
bool screenshot_is_pending(void);

// `ground_click_install_hook` makes a left click on ground with no unit under the cursor
// deselect every squad without moving any (mod/interface/ui/ground_click.c).
void ground_click_install_hook(InstallHookFunction install_hook);

// `force_fire_draw_rings` draws a red ring around each selected artillery squad while the
// force-fire key is held. Around the mean member position, the ring shows where the first armed
// member can hit: an outline that shrinks where the ground rises above the shell launch height.
// Other squads get no ring. The cursor hook in mod/gameplay/dropship/dropship_call.c calls it.
void force_fire_draw_rings(const void *game_interface);

// `middle_rotate_install_hook` lets the held middle mouse button turn the camera. The rotation
// speed option of the game scales the turn.
void middle_rotate_install_hook(InstallHookFunction install_hook);
// `group_focus_install_hook` hooks the group selection of the game. A double press of a group key
// then moves the camera to a squad of that group, and each further double press moves it to the
// next squad. The camera centers on the squad, keeps its turn and tilt, and follows the squad
// until another camera move. It keeps `config` for the `camera_zoom_range` setting. While that
// setting is on, the zoom levels span 15 to 130 m instead of the game's 2.5 to 180 m.
void group_focus_install_hook(InstallHookFunction install_hook, const ModConfig *config);
// `group_focus_reset` stops the camera from tracking a squad. `note_map_loaded_in_core` (core.c)
// calls it, since a new mission has a new game interface and other squads.
void group_focus_reset(void);

// `resolution_install_hook` adds the modern screen sizes and the borderless window to the video
// menu, and keeps `config` for their settings (mod/interface/menu/resolution.c).
void resolution_install_hook(InstallHookFunction install_hook, const ModConfig *config);
// `resolution_stop` sets a modern size in the video menu back to a size of the game before a
// core unload. Otherwise, the game would hold a menu index that only the mod knows.
void resolution_stop(void);
// `resolution_is_modern_screen_size` returns whether `width` x `height` is one of the sizes that
// the mod adds to the video menu.
bool resolution_is_modern_screen_size(int width, int height);
// `resolution_is_borderless_screen_size` returns whether `width` x `height` is the desktop size
// while the `borderless` setting is on. It returns false before `resolution_install_hook()` runs.
bool resolution_is_borderless_screen_size(int width, int height);

// `ui_scale_install_hook` hooks the drawing of the game to stretch the interface from a smaller
// layout to the screen at the modern and borderless sizes (mod/interface/ui/ui_scale.c).
void ui_scale_install_hook(InstallHookFunction install_hook, const ModConfig *config);
// `ui_scale_read_screen_size` writes the screen size in pixels, even while the game draws its
// interface at a smaller size.
void ui_scale_read_screen_size(const void *renderer, int *width, int *height);
// `ui_scale_stop` gives the renderer and the in-game interface the screen size back, and removes
// the device hooks before a core unload.
void ui_scale_stop(void);
// `ui_scale_note_frame` runs each frame. On the first frame after `ui_scale_install_hook`, it
// starts the interface scaling if the renderer already runs at a modern size.
void ui_scale_note_frame(void);
// `ui_scale_has_ingame_interface` returns whether a mission runs, with its in-game interface.
bool ui_scale_has_ingame_interface(void);
// `ingame_layout_relayout_interface` places the in-game interface widgets of `game_interface` for
// a layout of `width` x `height`, as the game places them at the interface creation
// (mod/interface/ui/ingame_layout.c).
void ingame_layout_relayout_interface(void *game_interface, int width, int height);

// The mod adds sliders to the General options page (mod/interface/menu/options_page.c). Each
// slider shows a mod value. The Reset button sets the value to `default_value`, and the Accept
// button applies it when it changed.

#define OPTIONS_LABEL_SIZE 64

typedef enum {
    SLIDER_BEFORE_EFFECTS,        // between the voice and the effects volume sliders
    SLIDER_PAGE_END,
} SliderPlace;

typedef struct OptionsSlider OptionsSlider;
struct OptionsSlider {
    SliderPlace place;
    float default_value;               // value that the Reset button sets
    float (*get_value)(void);          // current mod value, shown when the page opens
    void (*apply)(float value);        // runs at Accept, only for a changed value
    // `prepare` sets `label`, `min_value`, and `max_value` each time the page is built. Its
    // `voice_label` is the label of the game's voice slider, in the game language, or NULL.
    void (*prepare)(OptionsSlider *slider, const char *voice_label);
    char label[OPTIONS_LABEL_SIZE];
    float min_value;
    float max_value;
    float *menu_value;        // value on the page, in the game heap; set by
                              // `options_page_register_slider`
};

// `options_page_register_slider` adds `slider` to the General options page, and keeps the pointer.
// It returns false when the page already holds 4 mod sliders. Call it before
// `options_page_install_hooks`.
bool options_page_register_slider(OptionsSlider *slider);
// `options_page_install_hooks` hooks the General page build, the slider draw, and the options
// load and save. The load and save hooks also fill and save the Mod options page.
void options_page_install_hooks(InstallHookFunction install_hook);
// `options_page_is_french_menu` returns whether the options menu is in French, as read from the
// label of the game's voice slider at the last General page build.
bool options_page_is_french_menu(void);
// `title_screen_install_hooks` adds the Second Drop logo and the mod version to the title
// screen, and slows the menu background movie. A hook that fails loses only its own change.
void title_screen_install_hooks(InstallHookFunction install_hook);
// `title_screen_find_menu_x` and `title_screen_find_menu_y` turn a coordinate on the 640x480 menu
// page into a layout coordinate, from the menu origin in the video settings.
int title_screen_find_menu_x(int page_x);
int title_screen_find_menu_y(int page_y);

// The Mod options page (mod/interface/menu/mod_options.c) is the "second drop" tab of the game
// options. Each setting saves to gcsd_settings.ini at Accept, and applies then or at the next
// mission start, as each setting marks.

// `mod_options_start` keeps the page defaults as the saved values, and keeps `config` for the
// later changes. `start_core` calls it after `settings_apply_setting_defaults` and before
// `settings_read_file`.
void mod_options_start(ModConfig *config);
// `mod_options_note_option_value` records `value` as the saved value of the page setting `name`,
// and ignores other names. `settings_read_file` calls it for each line that it applied.
void mod_options_note_option_value(const char *name, const char *value);
// `mod_options_start_page_parse` and `mod_options_finish_page_parse` wrap the dialog parser hook
// of title_screen.c. The first returns the page name to parse: the Mod page in place of its Reset
// command. For that command, it also sets the page values to the defaults. The second adds the
// "second drop" tab to the options pages, and the settings to the Mod page.
const char *mod_options_start_page_parse(const char *name);
void mod_options_finish_page_parse(const char *name, void *dialog);
// `mod_options_load` sets the page values to the saved values. The options load hook calls it,
// except for the Reset button of the General page.
void mod_options_load(void);
// `mod_options_save` saves each changed page value to gcsd_settings.ini, and applies the ones
// that apply at Accept. The Accept hook calls it.
void mod_options_save(void);
// `mod_options_apply_mission_start` applies the settings that were accepted since the last map
// load and wait for a mission start. It runs at each map load.
void mod_options_apply_mission_start(void);
// `value` points to the value of a slider. `mod_options_format_option_number` writes that value
// and its unit into `text`, and returns false for sliders that are not on the Mod page.
bool mod_options_format_option_number(const void *value, char *text, int text_size);
// `mod_options_build_option_widget` builds, in the game heap, the option widget of the page
// setting `name`, for a page other than the Mod page, with its area set. The page that adds it
// deletes it. A choice row gets no entries. Returns NULL for an unknown name, or when the game
// heap has no room.
void *mod_options_build_option_widget(const char *name);
// `mod_options_install_hook` hooks the update of the game list widgets (0x467460) to scroll the
// Mod page list by the mouse wheel. A failed hook is only logged, and the wheel then leaves that
// list in place.
void mod_options_install_hook(InstallHookFunction install_hook);

#endif
