// Modern screen sizes: the video menu lists 640x480, 800x600 and 1024x768, and the mod adds
// 1920x1080, 2560x1440 and 3840x2160. The mod resizes the D3DX renderer itself to a modern size,
// since the game's apply function would find no width for it, and saves the size in the
// `resolution` line of gcsd_settings.ini. At the next start, `hook_set_renderer_size` creates the
// renderer at that saved size, and `hook_apply_video_menu` puts it into the menu choice.
//
// Borderless full screen (`borderless` setting): the screen is a window of the desktop size, made
// with the game's own windowed mode. The game window has no border (WS_POPUP), and at the desktop
// position and size, it covers the whole desktop. `hook_set_renderer_size` creates the first
// screen this way, and `hook_apply_video_menu` enters or leaves the window right after the
// setting changes at Accept. While the window is on, the size chosen in the menu waits.
// `hook_window_proc` gives the window the cursor and Alt+Tab behavior of the full screen. The
// video menu page also shows the `borderless` check box that mod_options.c builds.
//
// Addresses are code and data addresses in gc.exe, and the other numbers below are byte offsets
// in game objects or vtable slots. Each `*_STOLEN_BYTES` count is the length of the whole
// instructions that the hook overwrites at its address.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "core.h"
#include "interface.h"
#include "settings.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_input.h"
#include "gc_screen.h"

// The game's video menu apply (`APPLY_VIDEO_MENU_ADDRESS`) runs in the main loop (in `WinMain`,
// 0x404210) at each iteration while the renderer is active. It compares the menu choices with
// the settings applied last, and after a change, it releases the D3DX context and creates it
// again at the new size. The hooked choice adder (`ADD_CHOICE_ADDRESS`) adds one labeled entry to
// a row of screen sizes, and the hooked list item adder (`ADD_LIST_ITEM_ADDRESS`) adds a widget
// to a menu page.

// Size row: the menu widget that lists screen sizes. Slot 4 of the widget vtable (0x4620c0) sets
// the widget area from its left, top, right and bottom edges.
#define SIZE_ROW_BYTES 0x60                // byte count of a size row object
#define SIZE_ROW_INDEX_POINTER 0x34        // points to the size index that the row sets

// Video settings fields. `MENU_*` fields hold the choices of the menu, and `APPLIED_*` fields the
// settings in use.
#define MENU_DEVICE_INDEX 0x7c4        // index in `DEVICE_TABLE`
#define MENU_SIZE_INDEX 0x7c8          // index of the chosen size entry
#define MENU_IS_FULLSCREEN 0x7cc
#define MENU_IS_32_BIT 0x818        // color depth
#define DEVICE_TABLE 0x98c          // array of Direct3D device entries
#define APPLIED_DEVICE_INDEX 0xd00
#define APPLIED_WIDTH 0xd08
#define APPLIED_IS_WINDOWED 0xd0c
#define APPLIED_IS_32_BIT 0xd0d

// Entries of `DEVICE_TABLE`.
#define DEVICE_ENTRY_SIZE 0x10
#define DEVICE_MAX_WIDTH 0xc        // largest screen width that the device supports

// Size entry indices. The game's menu lists 640x480, 800x600 and 1024x768 as indices 0 to 2.
// Index 3 is 1600x1200, from the command line option -1600, and the menu never lists it. The
// modern sizes take indices 4 to 6.
#define START_SIZE_INDEX 2
#define START_WIDTH 1024
#define START_HEIGHT 768
#define FIRST_MODERN_SIZE_INDEX 4
#define NO_SIZE_INDEX (-1)      // no modern size

// D3DX renderer. `RENDERER_WIDTH` and `RENDERER_HEIGHT` hold the layout size. `ui_scale.c` sets
// it below the screen size while it scales the interface. Slot 3 of the vtable creates the D3DX
// context, and slot 2 calls it. The window fields come from the base renderer (0x4293e0).
#define RELEASE_CONTEXT_SLOT 1           // vtable slot
#define SET_SIZE_SLOT 2                  // vtable slot
#define IS_SIZE_CHANGE 1                 // set-size flag of a change after the first screen
#define RENDERER_WINDOW 0x0c             // window handle
#define RENDERER_IS_WINDOWED 0x10        // windowed context, or full screen when 0
#define RENDERER_WINDOW_X 0x14           // window position that slot 3 moves the window to
#define RENDERER_WINDOW_Y 0x18

// The renderer size setter (`SET_RENDERER_SIZE_ADDRESS`) also runs when the game creates its
// first screen. The mouse object holds the cursor position in layout pixels, at `MOUSE_CURSOR_X`
// and `MOUSE_CURSOR_Y`.

// Application fields. When the player skips a movie, the mod frees it with the movie destructor
// (`DESTROY_MOVIE_ADDRESS`) and the game's `operator delete`.
#define APP_MOVIE 0        // open start-up movie, or NULL
#define APP_STATE 4
#define APP_NEXT_STATE 8        // state after the open movie

#define SIZE_TEXT_SIZE 16        // room for "3840x2160" or "off"

typedef bool (*ApplyVideoMenuFunction)(void);
typedef void(THISCALL *DestroyMovieFunction)(void *movie);
typedef void (*GameDeleteFunction)(void *object);
typedef void(THISCALL *AddSizeEntryFunction)(void *size_row, const char *label, int size_index);
typedef void(THISCALL *AddPageWidgetFunction)(void *page, void *widget, int flag);
typedef void *(*GameNewFunction)(size_t byte_count);
typedef void *(THISCALL *ConstructSizeRowFunction)(void *size_row, int flag);
typedef void(THISCALL *SetAreaFunction)(void *widget, int left, int top, int right, int bottom);
typedef void(THISCALL *ReleaseContextFunction)(void *renderer);
typedef HRESULT(THISCALL *SetSizeFunction)(void *renderer, int width, int height, int flag);
typedef void(THISCALL *SetMouseAreaFunction)(void *mouse, int left, int top, int right,
                                             int bottom);
typedef LRESULT(CALLBACK *WindowProcFunction)(HWND window, UINT message, WPARAM wparam,
                                              LPARAM lparam);

// A screen size that the mod adds, and the label of its entry in the size row.
typedef struct {
    int width;
    int height;
    const char *label;
} ModernSize;

// The modern sizes in the order of the size row. Element `i` has the size entry index
// `FIRST_MODERN_SIZE_INDEX + i`.
static const ModernSize MODERN_SIZES[] = {
    {
        .width = 1920,
        .height = 1080,
        .label = "1920x1080",
    },
    {
        .width = 2560,
        .height = 1440,
        .label = "2560x1440",
    },
    {
        .width = 3840,
        .height = 2160,
        .label = "3840x2160",
    },
};
#define MODERN_SIZE_COUNT (int)(sizeof MODERN_SIZES / sizeof MODERN_SIZES[0])

static ApplyVideoMenuFunction original_apply_video_menu;
static SetSizeFunction original_set_renderer_size;
static AddSizeEntryFunction original_add_size_entry;
static AddPageWidgetFunction original_add_page_widget;
static WindowProcFunction original_window_proc;

// Rows of the video menu page that the game is building: its own size row, and the row of
// modern sizes that goes right after it on the page.
static void *game_size_row;
static void *modern_size_row;

// Indexed like `MODERN_SIZES`: whether the size row shows each size.
static bool is_size_offered[MODERN_SIZE_COUNT];

// Size entry index of the `resolution` line in gcsd_settings.ini. While `is_restore_pending` is
// set, the first apply of the video menu still has to choose that size.
static int saved_size_index = NO_SIZE_INDEX;
static bool is_restore_pending;

// Size entry index and resulting screen size of the last resize by `resize_renderer()`.
static int resized_size_index = NO_SIZE_INDEX;
static int resized_width;
static int resized_height;

static int desktop_width;
static int desktop_height;

// The mod settings change at Accept. `was_borderless_on` holds the `borderless` setting at
// the last apply of the video menu. `is_borderless_refused` is set when Direct3D refused the
// borderless window, until the setting changes.
static const ModConfig *current_config;
static bool was_borderless_on;
static bool is_borderless_refused;

static void restart_movie(void);


// `get_modern_size` returns the modern size of a size entry index from `FIRST_MODERN_SIZE_INDEX`
// up.
static const ModernSize *get_modern_size(int size_index) {
    return &MODERN_SIZES[size_index - FIRST_MODERN_SIZE_INDEX];
}


// `get_start_width` returns the start width of 1024, limited to the largest width that the device
// chosen in the menu supports.
static int get_start_width(const void *settings) {
    int device_index = gc_read_int(settings, MENU_DEVICE_INDEX);
    int device_offset = DEVICE_TABLE + device_index * DEVICE_ENTRY_SIZE;
    int max_width = gc_read_int(settings, device_offset + DEVICE_MAX_WIDTH);
    return START_WIDTH < max_width ? START_WIDTH : max_width;
}


// `is_device_change` returns whether the menu chooses another Direct3D device or another window
// mode than the ones in use. A size change in place cannot apply such a change.
static bool is_device_change(const void *settings) {
    bool is_same_device =
        gc_read_int(settings, MENU_DEVICE_INDEX) == gc_read_int(settings, APPLIED_DEVICE_INDEX);
    bool is_fullscreen = gc_read_byte(settings, MENU_IS_FULLSCREEN) != 0;
    bool is_windowed = gc_read_byte(settings, APPLIED_IS_WINDOWED) != 0;

    // A fullscreen choice while the screen is windowed, or a windowed choice while it is
    // fullscreen, changes the window mode.
    return !is_same_device || is_fullscreen == is_windowed;
}


// `is_movie_playing` returns whether the application plays one of the start-up movies.
static bool is_movie_playing(void) {
    const void *app = gc_read_pointer((const void *)APP_POINTER_ADDRESS, 0);
    return app && gc_read_pointer(app, APP_MOVIE);
}


// `save_size` writes a modern size, or "off" for `NO_SIZE_INDEX`, to the `resolution` line in
// gcsd_settings.ini. It skips the write when the line already holds that size.
static void save_size(int size_index) {
    if (size_index == saved_size_index)
        return;
    char size_text[SIZE_TEXT_SIZE] = "off";
    if (size_index != NO_SIZE_INDEX) {
        const ModernSize *size = get_modern_size(size_index);
        snprintf(size_text, sizeof size_text, "%dx%d", size->width, size->height);
    }
    if (settings_save_config_line("resolution", size_text))
        saved_size_index = size_index;
}


// `run_game_change` lets the game apply the video menu. The game would find no width for a modern
// entry index. During its call, it sees the 1024x768 entry instead, and the menu gets the modern
// entry back after it.
static bool run_game_change(void *settings) {
    int size_index = gc_read_int(settings, MENU_SIZE_INDEX);
    bool is_modern_size = size_index >= FIRST_MODERN_SIZE_INDEX;
    if (is_modern_size)
        gc_write_int(settings, MENU_SIZE_INDEX, START_SIZE_INDEX);
    bool is_running = original_apply_video_menu();
    if (is_modern_size)
        gc_write_int(settings, MENU_SIZE_INDEX, size_index);
    return is_running;
}


// `recreate_screen` releases the D3DX context and creates it again at a new size, as the game's
// size change does. It returns whether Direct3D created the context.
static bool recreate_screen(void *renderer, int width, int height) {
    void *const *vtable = gc_read_vtable(renderer);
    ReleaseContextFunction release_context = (ReleaseContextFunction)vtable[RELEASE_CONTEXT_SLOT];
    SetSizeFunction set_size = (SetSizeFunction)vtable[SET_SIZE_SLOT];
    release_context(renderer);
    return SUCCEEDED(set_size(renderer, width, height, IS_SIZE_CHANGE));
}


// `reset_mouse_area` keeps the cursor inside the current layout size of the renderer.
static void reset_mouse_area(const void *renderer) {
    SetMouseAreaFunction set_mouse_area = (SetMouseAreaFunction)SET_MOUSE_AREA_ADDRESS;
    int layout_width = gc_read_int(renderer, RENDERER_WIDTH);
    int layout_height = gc_read_int(renderer, RENDERER_HEIGHT);
    void *mouse = gc_read_pointer((const void *)MOUSE_POINTER_ADDRESS, 0);
    set_mouse_area(mouse, 0, 0, layout_width, layout_height);
}


// `resize_renderer` changes the screen of the D3DX renderer to a modern size in place, and falls
// back to 1024x768 when Direct3D refuses that size. It returns whether Direct3D accepted it.
static bool resize_renderer(void *renderer, int size_index) {
    const ModernSize *size = get_modern_size(size_index);
    bool is_resized = recreate_screen(renderer, size->width, size->height);

    // Without a fallback, the game would show the error text of the failed context and go on
    // without a Direct3D device. Its next frame would then crash.
    if (!is_resized) {
        mod_write_log("resolution: Direct3D refused %s; back to %dx%d", size->label, START_WIDTH,
                      START_HEIGHT);
        recreate_screen(renderer, START_WIDTH, START_HEIGHT);
    }

    // `is_size_applied()` accepts the resulting screen size for this entry, even when it differs
    // from the target. Otherwise, each apply of the video menu would resize the screen again.
    resized_size_index = size_index;
    ui_scale_read_screen_size(renderer, &resized_width, &resized_height);

    // This resize bypasses the game's own size change. Without a new cursor area, the cursor would
    // stay inside the area of the old size.
    reset_mouse_area(renderer);
    mod_write_log("resolution: screen now %dx%d", resized_width, resized_height);
    return is_resized;
}


// `mark_window_mode` sets the windowed flag that slot 3 reads, and the window mode in the applied
// and menu fields of the video settings. With these fields opposite, the apply function (0x403f20)
// finds no window mode change. A window mode change would make it build a new renderer.
static void mark_window_mode(void *settings, void *renderer, bool is_windowed) {
    gc_write_byte(renderer, RENDERER_IS_WINDOWED, is_windowed);
    gc_write_byte(settings, APPLIED_IS_WINDOWED, is_windowed);
    gc_write_byte(settings, MENU_IS_FULLSCREEN, !is_windowed);
}


// `is_renderer_windowed` returns whether `renderer` has a windowed context. With the `borderless`
// setting, this is the borderless window.
static bool is_renderer_windowed(const void *renderer) {
    return gc_read_byte(renderer, RENDERER_IS_WINDOWED) != 0;
}


// `is_desktop_size` returns whether `width` x `height` is the desktop size.
static bool is_desktop_size(int width, int height) {
    return width == desktop_width && height == desktop_height;
}


// `note_borderless_refused` logs that Direct3D refused the borderless window, and sets
// `is_borderless_refused`.
static void note_borderless_refused(void) {
    mod_write_log("resolution: borderless: Direct3D refused a %dx%d window", desktop_width,
                  desktop_height);
    is_borderless_refused = true;
}


// `cover_desktop` moves the game window to the top left corner and gives it the desktop size.
// Slot 3 moves the window to the renderer's window position but keeps its size (SWP_NOSIZE).
// Without this resize, a context larger than the window would show shrunk into the window.
static void cover_desktop(void *renderer) {
    gc_write_int(renderer, RENDERER_WINDOW_X, 0);
    gc_write_int(renderer, RENDERER_WINDOW_Y, 0);
    HWND window = gc_read_pointer(renderer, RENDERER_WINDOW);
    SetWindowPos(window, HWND_TOP, 0, 0, desktop_width, desktop_height, SWP_SHOWWINDOW);
}


// `leave_borderless` turns the borderless window back into a full screen at 1024x768, in place.
// The next apply of the video menu then moves the screen on to the size chosen in the menu.
static void leave_borderless(void *settings, void *renderer) {
    mark_window_mode(settings, renderer, false);
    recreate_screen(renderer, START_WIDTH, START_HEIGHT);
    int width;
    int height;
    ui_scale_read_screen_size(renderer, &width, &height);

    // Without the new width, the applied width could still match the menu size from before the
    // window, and the game would find no size change. Without a cleared `resized_size_index`,
    // `is_size_applied()` could take this screen for the result of an earlier modern resize.
    gc_write_int(settings, APPLIED_WIDTH, width);
    resized_size_index = NO_SIZE_INDEX;
    reset_mouse_area(renderer);
    mod_write_log("resolution: borderless: off, full screen %dx%d", width, height);
}


// `enter_borderless` turns the screen into a borderless window of the desktop size, in place.
// When Direct3D refuses the window, it goes back to full screen.
static void enter_borderless(void *settings, void *renderer) {
    mark_window_mode(settings, renderer, true);
    cover_desktop(renderer);
    bool is_created = recreate_screen(renderer, desktop_width, desktop_height);

    // When the windowed context fails, slot 3 clears the windowed flag and creates a full-screen
    // context of the same size. Without `is_borderless_refused`, each apply of the video menu
    // would try the window again.
    if (!is_created || !is_renderer_windowed(renderer)) {
        note_borderless_refused();
        leave_borderless(settings, renderer);
        return;
    }
    resized_size_index = NO_SIZE_INDEX;
    reset_mouse_area(renderer);
    mod_write_log("resolution: borderless: window now %dx%d", desktop_width, desktop_height);
}


// `should_be_borderless` returns whether the screen should be a borderless window: the setting is
// on, and Direct3D has not refused the window since the setting last changed.
static bool should_be_borderless(void) {
    return current_config->is_borderless_on && !is_borderless_refused;
}


// `update_borderless` enters or leaves the borderless window to match the `borderless` setting,
// and returns whether the screen is a borderless window.
static bool update_borderless(void *settings, void *renderer) {
    // A window that Direct3D refused is tried again only after the setting changes at Accept.
    if (current_config->is_borderless_on != was_borderless_on) {
        was_borderless_on = current_config->is_borderless_on;
        is_borderless_refused = false;
    }

    // The screen changes when it should be a window but is full screen or has another size, or
    // when it is a window but should not be.
    int width;
    int height;
    ui_scale_read_screen_size(renderer, &width, &height);
    bool is_windowed = is_renderer_windowed(renderer);
    bool is_target_borderless = should_be_borderless();
    bool is_entering = is_target_borderless && (!is_windowed || !is_desktop_size(width, height));
    bool is_leaving = !is_target_borderless && is_windowed;
    if (!is_entering && !is_leaving)
        return is_windowed;

    // The movie draws with the DirectDraw surfaces of the D3DX context that existed when it
    // opened. After the change, it would draw with released surfaces.
    if (is_movie_playing())
        restart_movie();
    if (is_entering)
        enter_borderless(settings, renderer);
    else
        leave_borderless(settings, renderer);
    return is_renderer_windowed(renderer);
}


// `is_size_applied` returns whether the screen has the modern size of `size_index`, or the screen
// size that the last resize to this entry produced.
static bool is_size_applied(const void *renderer, int size_index) {
    const ModernSize *size = get_modern_size(size_index);
    int width;
    int height;
    ui_scale_read_screen_size(renderer, &width, &height);
    bool is_target = width == size->width && height == size->height;
    bool is_result_of_index = size_index == resized_size_index;
    bool is_result = is_result_of_index && width == resized_width && height == resized_height;
    return is_target || is_result;
}


// `is_modern_size_current` returns whether the screen already shows the modern size of
// `size_index` at the color depth chosen in the menu.
static bool is_modern_size_current(const void *settings, const void *renderer, int size_index) {
    uint8_t is_menu_32_bit = gc_read_byte(settings, MENU_IS_32_BIT);
    bool is_same_color = is_menu_32_bit == gc_read_byte(settings, APPLIED_IS_32_BIT);
    return is_same_color && is_size_applied(renderer, size_index);
}


// `apply_modern_size` resizes the screen to a modern size and saves that size in the settings
// file. When Direct3D refuses the size, the function removes it from the size row and chooses
// 1024x768.
static void apply_modern_size(void *settings, void *renderer, int size_index) {
    // The applied width stays 1024 at every modern size. The game saves it in data/gcvideo.dat,
    // and a width that is not one of its own would end its next start, before the core loads,
    // with the fatal error "Unsupported resolution". Once the hook is gone, the game also finds
    // no change in the applied width.
    gc_write_int(settings, APPLIED_WIDTH, get_start_width(settings));
    if (is_modern_size_current(settings, renderer, size_index))
        return;
    uint8_t is_menu_32_bit = gc_read_byte(settings, MENU_IS_32_BIT);

    gc_write_byte(settings, APPLIED_IS_32_BIT, is_menu_32_bit);
    if (resize_renderer(renderer, size_index)) {
        save_size(size_index);
        return;
    }

    // `resize_renderer()` fell back to 1024x768. The size row leaves the refused size out the next
    // time the game builds the video menu.
    is_size_offered[size_index - FIRST_MODERN_SIZE_INDEX] = false;
    gc_write_int(settings, MENU_SIZE_INDEX, START_SIZE_INDEX);
    gc_write_int(settings, APPLIED_WIDTH, gc_read_int(renderer, RENDERER_WIDTH));
    save_size(NO_SIZE_INDEX);
}


// `leave_modern_size` prepares the game to apply one of its own sizes after a modern size, and
// saves "off" in gcsd_settings.ini.
static void leave_modern_size(void *settings, const void *renderer) {
    int width;
    int height;
    ui_scale_read_screen_size(renderer, &width, &height);

    // At its own sizes, the game keeps the renderer width in `APPLIED_WIDTH`. A renderer of
    // another width has a modern size, and a cleared field makes the game apply its own size
    // again.
    if (width != gc_read_int(settings, APPLIED_WIDTH))
        gc_write_int(settings, APPLIED_WIDTH, 0);
    save_size(NO_SIZE_INDEX);
}


// `set_first_borderless_screen` creates the first screen of the D3DX renderer as a borderless
// window of the desktop size, with the set-size `flag` that the game passed.
static HRESULT set_first_borderless_screen(void *renderer, int flag) {
    void *settings = gc_read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    mark_window_mode(settings, renderer, true);
    cover_desktop(renderer);
    HRESULT result = original_set_renderer_size(renderer, desktop_width, desktop_height, flag);
    if (is_renderer_windowed(renderer)) {
        mod_write_log("resolution: borderless: window %dx%d", desktop_width, desktop_height);
        return result;
    }

    // Slot 3 then created a full-screen context of the desktop size instead. With a cleared
    // applied width, the next apply of the video menu finds a size change and applies the size
    // chosen in the menu.
    note_borderless_refused();
    mark_window_mode(settings, renderer, false);
    gc_write_int(settings, APPLIED_WIDTH, 0);
    return result;
}


// `hook_set_renderer_size` creates the first screen of the D3DX renderer as a borderless window,
// or else at the size saved in gcsd_settings.ini, since data/gcvideo.dat holds only the game's own
// sizes. Size changes after the first screen, and the other renderers, keep the game's size.
static HRESULT THISCALL hook_set_renderer_size(void *renderer, int width, int height, int flag) {
    bool is_d3dx_renderer = gc_read_pointer(renderer, 0) == (void *)D3DX_RENDERER_VTABLE;
    if (!is_d3dx_renderer || flag == IS_SIZE_CHANGE)
        return original_set_renderer_size(renderer, width, height, flag);
    if (should_be_borderless())
        return set_first_borderless_screen(renderer, flag);
    if (saved_size_index == NO_SIZE_INDEX)
        return original_set_renderer_size(renderer, width, height, flag);
    const ModernSize *size = get_modern_size(saved_size_index);
    return original_set_renderer_size(renderer, size->width, size->height, flag);
}


// `restart_movie` frees the open start-up movie, as the game does when the player skips it, and
// sets the application state back to the state that opens the same movie again.
static void restart_movie(void) {
    void *app = gc_read_pointer((const void *)APP_POINTER_ADDRESS, 0);
    void *movie = gc_read_pointer(app, APP_MOVIE);
    DestroyMovieFunction destroy_movie = (DestroyMovieFunction)DESTROY_MOVIE_ADDRESS;
    GameDeleteFunction game_delete = (GameDeleteFunction)GAME_DELETE_ADDRESS;
    destroy_movie(movie);
    game_delete(movie);
    gc_write_pointer(app, APP_MOVIE, NULL);

    // States 0, 1 and 2 open the movies sierra, massive and intro, with the next state set to 1, 2
    // or 3. State 7 plays the open movie, then goes to the next state. The next state minus 1 is
    // therefore the state that opened this movie.
    gc_write_int(app, APP_STATE, gc_read_int(app, APP_NEXT_STATE) - 1);
    mod_write_log("resolution: intro movie restarted at the new size");
}


// `hook_apply_video_menu` enters or leaves the borderless window, applies a modern size in place
// when the D3DX renderer can resize without a device change, and lets the game apply every other
// choice of the video menu.
static bool hook_apply_video_menu(void) {
    void *settings = gc_read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    void *renderer = gc_read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);

    // At start-up, the game chose its size from data/gcvideo.dat. The first call replaces that
    // choice with the modern size saved in gcsd_settings.ini.
    if (is_restore_pending) {
        gc_write_int(settings, MENU_SIZE_INDEX, saved_size_index);
        is_restore_pending = false;
    }

    int size_index = gc_read_int(settings, MENU_SIZE_INDEX);
    bool is_d3dx_renderer = gc_read_pointer(renderer, 0) == (void *)D3DX_RENDERER_VTABLE;

    // The borderless window keeps the desktop size, and the size chosen in the menu applies once
    // the setting is off. Otherwise, the game or `apply_modern_size()` could resize the window.
    if (is_d3dx_renderer && update_borderless(settings, renderer))
        return true;

    bool can_resize = is_d3dx_renderer && !is_device_change(settings);
    bool is_modern_size = size_index >= FIRST_MODERN_SIZE_INDEX;
    bool is_modern_change = is_modern_size && can_resize;

    // Before it applies a modern size, the hook restarts the open movie. The movie draws with the
    // DirectDraw surfaces of the D3DX context that existed when it opened. After the resize, it
    // would draw with released surfaces.
    if (is_movie_playing()) {
        bool is_modern_pending =
            is_modern_change && !is_modern_size_current(settings, renderer, size_index);
        if (!is_modern_pending)
            return run_game_change(settings);
        restart_movie();
    }

    // Apply a modern size in place, or let the game apply its own choice.
    if (is_modern_change) {
        apply_modern_size(settings, renderer, size_index);
        return true;
    }
    if (!is_modern_size && can_resize)
        leave_modern_size(settings, renderer);
    return run_game_change(settings);
}


// `make_modern_size_row` builds a second size row with the modern sizes that the display offers,
// or returns NULL when it offers none of them.
static void *make_modern_size_row(const void *game_row) {
    bool is_any_offered = false;
    for (int modern_index = 0; modern_index < MODERN_SIZE_COUNT; modern_index++)
        is_any_offered = is_any_offered || is_size_offered[modern_index];
    if (!is_any_offered)
        return NULL;

    // The row comes from the game's `operator new` and constructor, like the widgets that the
    // game builds. The page deletes it with its other widgets when it closes.
    GameNewFunction game_new = (GameNewFunction)GAME_NEW_ADDRESS;
    ConstructSizeRowFunction construct_size_row =
        (ConstructSizeRowFunction)CONSTRUCT_CHOICE_ROW_ADDRESS;
    void *size_row = construct_size_row(game_new(SIZE_ROW_BYTES), 0);

    // Both rows write the choice to the same menu size index.
    void *size_index_pointer = gc_read_pointer(game_row, SIZE_ROW_INDEX_POINTER);
    gc_write_pointer(size_row, SIZE_ROW_INDEX_POINTER, size_index_pointer);
    void *const *vtable = gc_read_vtable(size_row);
    SetAreaFunction set_area = (SetAreaFunction)vtable[SET_AREA_SLOT];
    set_area(size_row, 0, 0, AREA_FROM_CONTENT, AREA_FROM_CONTENT);

    for (int modern_index = 0; modern_index < MODERN_SIZE_COUNT; modern_index++) {
        if (!is_size_offered[modern_index])
            continue;
        const char *modern_label = MODERN_SIZES[modern_index].label;
        original_add_size_entry(size_row, modern_label, FIRST_MODERN_SIZE_INDEX + modern_index);
    }
    return size_row;
}


// `hook_add_size_entry` builds the modern size row once the game adds its 1024x768 entry. That
// entry marks the row as the game size row.
static void THISCALL hook_add_size_entry(void *size_row, const char *label, int size_index) {
    original_add_size_entry(size_row, label, size_index);
    if (size_index != START_SIZE_INDEX)
        return;
    game_size_row = size_row;
    modern_size_row = make_modern_size_row(size_row);
}


// `place_desktop_cursor` moves the Windows cursor to the desktop point under the game cursor. The
// game parks the hidden Windows cursor at the layout center. While the interface is scaled, the
// layout center is not the screen center. Without the move, the cursor would show up there on the
// desktop.
static void place_desktop_cursor(void) {
    const void *mouse = gc_read_pointer((const void *)MOUSE_POINTER_ADDRESS, 0);
    const void *renderer = gc_read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    if (!mouse || !renderer)
        return;
    int x =
        gc_read_int(mouse, MOUSE_CURSOR_X) * desktop_width / gc_read_int(renderer, RENDERER_WIDTH);
    int y = gc_read_int(mouse, MOUSE_CURSOR_Y) * desktop_height /
            gc_read_int(renderer, RENDERER_HEIGHT);
    SetCursorPos(x, y);
}


// `hook_window_proc` gives the borderless window the cursor and Alt+Tab behavior of the full
// screen: a hidden Windows cursor, and a minimized window while the game is in the background.
// When the game loses the focus, it also places the Windows cursor under the game cursor.
static LRESULT CALLBACK hook_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    const void *renderer = gc_read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    bool is_borderless = renderer && is_renderer_windowed(renderer);
    bool is_activation_change = message == WM_ACTIVATEAPP;
    bool is_activated = is_activation_change && wparam;
    bool is_deactivated = is_activation_change && !wparam;

    // The game hides the Windows cursor only in full screen (its WM_SETCURSOR case, 0x40342d).
    // Without this, the Windows cursor would show over the borderless window.
    bool is_client_cursor = message == WM_SETCURSOR && LOWORD(lparam) == HTCLIENT;
    if (is_borderless && is_client_cursor) {
        SetCursor(NULL);
        return TRUE;
    }

    // At the activation, the game clips the cursor to the center of the client area. A minimized
    // window has no client area, and the cursor would stay in the top left corner.
    if (is_borderless && is_activated && IsIconic(window))
        ShowWindow(window, SW_RESTORE);
    LRESULT result = original_window_proc(window, message, wparam, lparam);
    if (is_deactivated)
        place_desktop_cursor();

    // DirectDraw minimizes a full-screen window when it loses the focus, but not a borderless
    // one. Without this, the borderless window would stay on screen after Alt+Tab.
    if (is_borderless && is_deactivated)
        ShowWindow(window, SW_MINIMIZE);
    return result;
}


// `hook_add_page_widget` adds the modern size row to the menu page right after the game size row,
// then the `borderless` check box.
static void THISCALL hook_add_page_widget(void *page, void *widget, int flag) {
    original_add_page_widget(page, widget, flag);
    if (widget != game_size_row)
        return;
    game_size_row = NULL;
    if (modern_size_row) {
        original_add_page_widget(page, modern_size_row, flag);
        modern_size_row = NULL;
    }

    // The `borderless` check box, a mod setting, goes below the size rows.
    void *borderless_box = mod_options_build_option_widget("borderless");
    if (borderless_box)
        original_add_page_widget(page, borderless_box, flag);
}


// `is_display_mode` returns whether the current display offers a mode of this size, at any color
// depth and refresh rate.
static bool is_display_mode(int width, int height) {
    DEVMODEA mode = {
        .dmSize = sizeof mode,
    };
    for (DWORD mode_index = 0; EnumDisplaySettingsA(NULL, mode_index, &mode); mode_index++) {
        bool is_same_width = (int)mode.dmPelsWidth == width;
        if (is_same_width && (int)mode.dmPelsHeight == height)
            return true;
    }
    return false;
}


// `find_desktop_size` reads the desktop size from the display settings saved in the registry,
// and returns whether Windows reported it. The current mode can already be the game's.
static bool find_desktop_size(void) {
    DEVMODEA desktop_mode = {
        .dmSize = sizeof desktop_mode,
    };
    if (!EnumDisplaySettingsA(NULL, ENUM_REGISTRY_SETTINGS, &desktop_mode)) {
        mod_write_log("resolution: no desktop size found; the game keeps its own sizes");
        return false;
    }
    desktop_width = (int)desktop_mode.dmPelsWidth;
    desktop_height = (int)desktop_mode.dmPelsHeight;
    return true;
}


// `find_offered_sizes` chooses the modern sizes that the size row shows, logs the reason for each
// size left out, and returns whether the row shows any of them.
static bool find_offered_sizes(void) {
    bool is_any_offered = false;
    for (int modern_index = 0; modern_index < MODERN_SIZE_COUNT; modern_index++) {
        const ModernSize *size = &MODERN_SIZES[modern_index];
        bool is_display_size = is_display_mode(size->width, size->height);

        // Displays can list modes larger than their panel, and the graphics card scales these
        // modes down. The game failed to start Direct3D in such a mode: 2560x1440 on a display
        // with a widest mode of 2880x1620.
        bool is_width_in_desktop = size->width <= desktop_width;
        bool is_in_desktop = is_width_in_desktop && size->height <= desktop_height;
        is_size_offered[modern_index] = is_display_size && is_in_desktop;
        is_any_offered = is_any_offered || is_size_offered[modern_index];

        const char *offer_text = "in the video menu";
        if (!is_in_desktop)
            offer_text = "larger than the desktop";
        else if (!is_display_size)
            offer_text = "not offered by the display";
        mod_write_log("resolution: modern resolution %s: %s (desktop %dx%d)", size->label,
                      offer_text, desktop_width, desktop_height);
    }
    return is_any_offered;
}


// `find_saved_size` finds the size entry of the `resolution` line in gcsd_settings.ini. The first
// apply of the video menu restores that size. A width of 0 stands for "off".
static void find_saved_size(const ModConfig *config) {
    saved_size_index = NO_SIZE_INDEX;
    is_restore_pending = false;
    if (!config->saved_resolution_width)
        return;
    for (int modern_index = 0; modern_index < MODERN_SIZE_COUNT; modern_index++) {
        const ModernSize *size = &MODERN_SIZES[modern_index];
        bool is_same_width = size->width == config->saved_resolution_width;
        if (!is_same_width || size->height != config->saved_resolution_height)
            continue;

        // `find_offered_sizes()` already logged why the row leaves this size out.
        if (!is_size_offered[modern_index])
            return;
        saved_size_index = FIRST_MODERN_SIZE_INDEX + modern_index;
        is_restore_pending = true;
        return;
    }
    mod_write_log("resolution: " CONFIG_FILE_NAME
                  ": resolution %dx%d is not a size of the video menu",
                  config->saved_resolution_width, config->saved_resolution_height);
}


// `resolution_is_modern_screen_size` compares the size with each entry of `MODERN_SIZES`, whether
// the size row shows it or not.
bool resolution_is_modern_screen_size(int width, int height) {
    for (int modern_index = 0; modern_index < MODERN_SIZE_COUNT; modern_index++) {
        const ModernSize *size = &MODERN_SIZES[modern_index];
        if (size->width == width && size->height == height)
            return true;
    }
    return false;
}


// `resolution_is_borderless_screen_size` returns whether the size is the desktop size while the
// `borderless` setting is on. It returns false before `resolution_install_hook()` runs.
bool resolution_is_borderless_screen_size(int width, int height) {
    bool is_on = current_config && current_config->is_borderless_on;
    return is_on && is_desktop_size(width, height);
}


// Keyboard at the start: `Key::Create` (0x41f7b0) asks for the keyboard in foreground mode
// (`DISCL_FOREGROUND`). When another window is in front of the game window at the start, as can
// happen to the borderless window, the Acquire call fails, and the game would quit. With the
// `jne` (0x75) after the call turned into a `jmp` (0xeb), the setup always takes the success
// path. The key poll (0x41fa50) acquires the keyboard later.
static const uint8_t GAME_ACQUIRE_CHECK[] = {0x75, 0x17};
static const uint8_t MOD_ACQUIRE_CHECK[] = {0xeb, 0x17};
static bool is_acquire_check_patched;


// `patch_acquire_check` writes the `jmp` over the keyboard Acquire check. It writes nothing when
// other bytes are there; otherwise, it could break the code of another gc.exe version.
static void patch_acquire_check(void) {
    const void *code = (const void *)KEY_CREATE_ACQUIRE_JUMP_ADDRESS;
    if (memcmp(code, GAME_ACQUIRE_CHECK, sizeof GAME_ACQUIRE_CHECK) != 0) {
        mod_write_log("resolution: keyboard: unexpected code at 0x%x; a keyboard refused at "
                      "the start still stops the game",
                      (unsigned)KEY_CREATE_ACQUIRE_JUMP_ADDRESS);
        return;
    }
    if (!core_write_game_code(KEY_CREATE_ACQUIRE_JUMP_ADDRESS, MOD_ACQUIRE_CHECK,
                              sizeof MOD_ACQUIRE_CHECK)) {
        mod_write_log("resolution: keyboard: could not write the code; a keyboard refused at the "
                      "start still stops the game");
        return;
    }
    is_acquire_check_patched = true;
}


// `restore_acquire_check` writes the game's `jne` back if `patch_acquire_check` replaced it.
static void restore_acquire_check(void) {
    if (!is_acquire_check_patched)
        return;
    core_write_game_code(KEY_CREATE_ACQUIRE_JUMP_ADDRESS, GAME_ACQUIRE_CHECK,
                         sizeof GAME_ACQUIRE_CHECK);
    is_acquire_check_patched = false;
}


// `resolution_install_hook` patches the keyboard Acquire check, then installs the hooks when
// Windows reports the desktop size. The video menu hook is required. The renderer size hook adds
// the borderless or saved size at the start, and the page and entry hooks add the modern size row
// and the check boxes to the video menu.
void resolution_install_hook(InstallHookFunction install_hook, const ModConfig *config) {
    current_config = config;
    was_borderless_on = config->is_borderless_on;
    patch_acquire_check();
    if (!find_desktop_size())
        return;
    find_offered_sizes();
    find_saved_size(config);
    original_apply_video_menu =
        install_hook(APPLY_VIDEO_MENU_ADDRESS, APPLY_VIDEO_MENU_STOLEN_BYTES,
                     (const void *)hook_apply_video_menu);
    if (!original_apply_video_menu) {
        mod_write_log("resolution: hook of the video menu failed: the game keeps its own sizes");
        return;
    }

    original_set_renderer_size =
        install_hook(SET_RENDERER_SIZE_ADDRESS, SET_RENDERER_SIZE_STOLEN_BYTES,
                     (const void *)hook_set_renderer_size);
    if (!original_set_renderer_size)
        mod_write_log(
            "resolution: hook of the renderer size failed: the game starts at its own size");
    original_window_proc = install_hook(WINDOW_PROC_ADDRESS, WINDOW_PROC_STOLEN_BYTES,
                                        (const void *)hook_window_proc);
    if (!original_window_proc)
        mod_write_log("resolution: hook of the window procedure failed: the borderless window "
                      "stays at Alt+Tab");

    // The size row and the check boxes need both hooks. Without the page hook, the entry hook
    // would build rows that no page shows.
    original_add_page_widget = install_hook(ADD_LIST_ITEM_ADDRESS, ADD_LIST_ITEM_STOLEN_BYTES,
                                            (const void *)hook_add_page_widget);
    if (!original_add_page_widget) {
        mod_write_log("resolution: hook of the menu pages failed: the video menu shows only the "
                      "sizes of the game");
        return;
    }
    original_add_size_entry = install_hook(ADD_CHOICE_ADDRESS, ADD_CHOICE_STOLEN_BYTES,
                                           (const void *)hook_add_size_entry);
    if (!original_add_size_entry)
        mod_write_log("resolution: hook of the size list failed: the video menu shows only the "
                      "sizes of the game");
}


// `resolution_stop` restores the keyboard Acquire check, and sets the menu back from a modern
// entry to 1024x768 before the core unloads.
// The game's own code can read that index in case the next core has no hook.
// The screen keeps its size until the next change in the video menu.
void resolution_stop(void) {
    restore_acquire_check();
    if (!original_apply_video_menu)
        return;
    void *settings = gc_read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    if (gc_read_int(settings, MENU_SIZE_INDEX) >= FIRST_MODERN_SIZE_INDEX)
        gc_write_int(settings, MENU_SIZE_INDEX, START_SIZE_INDEX);
}
