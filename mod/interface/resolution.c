// Modern screen sizes: adds 1920x1080, 2560x1440 and 3840x2160 to the video menu, whose own sizes
// are 640x480, 800x600 and 1024x768. The mod resizes the D3DX renderer itself to a modern size,
// since the game's apply function would find no width for it, and saves the size in the
// `resolution` line of gcmod.ini. At the next start, `hook_set_renderer_size` creates the
// renderer at that saved size, and `hook_apply_video_menu` puts it into the menu choice.
//
// Addresses are code and data addresses in gc.exe, and the other numbers below are byte offsets
// in game objects or vtable slots. Each `*_STOLEN_BYTES` count is the length of the whole
// instructions that the hook overwrites at its address.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <windows.h>

#include "mod.h"
#include "game_object.h"

#define THISCALL __attribute__((thiscall))

// Applies the choices of the video menu. The main loop (in `WinMain`, 0x404210) calls it at each
// iteration while the renderer is active. It compares the menu choices with the settings applied
// last, and after a change, it releases the D3DX context and creates it again at the new size.
#define APPLY_VIDEO_MENU_ADDRESS 0x403f20
#define APPLY_VIDEO_MENU_STOLEN_BYTES 6

// Adds one labeled entry to a row of screen sizes in the video menu.
#define ADD_SIZE_ENTRY_ADDRESS 0x463200
#define ADD_SIZE_ENTRY_STOLEN_BYTES 6

// Adds a widget to a menu page.
#define ADD_PAGE_WIDGET_ADDRESS 0x467cc0
#define ADD_PAGE_WIDGET_STOLEN_BYTES 5

// Size row: the menu widget that lists screen sizes. Slot 4 of the widget vtable (0x4620c0) sets
// the widget area from its left, top, right and bottom edges.
#define GAME_NEW_ADDRESS 0x5e89be             // the game's `operator new`
#define CONSTRUCT_SIZE_ROW_ADDRESS 0x462d80   // size row constructor
#define SIZE_ROW_BYTES 0x60                   // byte count of a size row object
#define SIZE_ROW_INDEX_POINTER 0x34           // points to the size index that the row sets
#define SET_AREA_SLOT 4
#define AREA_FROM_CONTENT -1                  // edge that the widget takes from its content

// Global pointers to the game objects.
#define SETTINGS_POINTER_ADDRESS 0x6a8094     // video settings
#define RENDERER_POINTER_ADDRESS 0x6a8090
#define APP_POINTER_ADDRESS 0x6997cc          // application, which plays the start-up movies
#define MOUSE_POINTER_ADDRESS 0x69b694

// Video settings fields. `MENU_*` fields hold the choices of the menu, and `APPLIED_*` fields the
// settings in use.
#define MENU_DEVICE_INDEX 0x7c4               // index in `DEVICE_TABLE`
#define MENU_SIZE_INDEX 0x7c8                 // index of the chosen size entry
#define MENU_IS_FULLSCREEN 0x7cc
#define MENU_IS_32_BIT 0x818                  // color depth
#define DEVICE_TABLE 0x98c                    // array of Direct3D device entries
#define APPLIED_DEVICE_INDEX 0xd00
#define APPLIED_WIDTH 0xd08
#define APPLIED_IS_WINDOWED 0xd0c
#define APPLIED_IS_32_BIT 0xd0d

// Entries of `DEVICE_TABLE`.
#define DEVICE_ENTRY_SIZE 0x10
#define DEVICE_MAX_WIDTH 0xc                  // largest screen width that the device supports

// Size entry indices. The game's menu lists 640x480, 800x600 and 1024x768 as indices 0 to 2.
// Index 3 is 1600x1200, from the command line option -1600, which the menu never lists. The
// modern sizes take indices 4 to 6.
#define START_SIZE_INDEX 2
#define START_WIDTH 1024
#define START_HEIGHT 768
#define FIRST_MODERN_SIZE_INDEX 4
#define NO_SIZE_INDEX -1                      // no modern size

// D3DX renderer. `RENDERER_WIDTH` and `RENDERER_HEIGHT` hold the layout size, which `ui_scale.c`
// sets below the screen size while it scales the interface.
#define D3DX_RENDERER_VTABLE 0x611588
#define RENDERER_WIDTH 0x1c
#define RENDERER_HEIGHT 0x20
#define RELEASE_CONTEXT_SLOT 1                // vtable slot
#define SET_SIZE_SLOT 2                       // vtable slot
#define IS_SIZE_CHANGE 1                      // set-size flag of a change after the first screen

// Sets the renderer screen size, also when the game creates its first screen.
#define SET_RENDERER_SIZE_ADDRESS 0x431eb0
#define SET_RENDERER_SIZE_STOLEN_BYTES 8

// Application fields, and the functions that free a movie when the player skips it.
#define APP_MOVIE 0                           // open start-up movie, or NULL
#define APP_STATE 4
#define APP_NEXT_STATE 8                      // state after the open movie
#define DESTROY_MOVIE_ADDRESS 0x418460        // movie destructor
#define GAME_DELETE_ADDRESS 0x5e89e7          // the game's `operator delete`

// Keeps the cursor inside a rectangle in layout pixels.
#define SET_MOUSE_AREA_ADDRESS 0x419330

#define SIZE_TEXT_SIZE 16                     // room for "3840x2160" or "off"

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

// Rows of the video menu page that the game is building: its own size row, and the row of
// modern sizes that goes right after it on the page.
static void *game_size_row;
static void *modern_size_row;

// Indexed like `MODERN_SIZES`: whether the size row shows each size.
static bool is_size_offered[MODERN_SIZE_COUNT];

// Size entry index of the `resolution` line in gcmod.ini. While `is_restore_pending` is set, the
// first apply of the video menu still has to choose that size.
static int saved_size_index = NO_SIZE_INDEX;
static bool is_restore_pending;

// Size entry index and resulting screen size of the last resize by `resize_renderer()`.
static int resized_size_index = NO_SIZE_INDEX;
static int resized_width;
static int resized_height;

static int desktop_width;
static int desktop_height;


// `get_modern_size` returns the modern size of a size entry index from `FIRST_MODERN_SIZE_INDEX`
// up.
static const ModernSize *get_modern_size(int size_index) {
    return &MODERN_SIZES[size_index - FIRST_MODERN_SIZE_INDEX];
}


// `get_start_width` returns the start width of 1024, limited to the largest width that the device
// chosen in the menu supports.
static int get_start_width(const void *settings) {
    int device_index = read_int(settings, MENU_DEVICE_INDEX);
    int device_offset = DEVICE_TABLE + device_index * DEVICE_ENTRY_SIZE;
    int max_width = read_int(settings, device_offset + DEVICE_MAX_WIDTH);
    return START_WIDTH < max_width ? START_WIDTH : max_width;
}


// `is_device_change` returns whether the menu chooses another Direct3D device or another window
// mode than the ones in use. A size change in place cannot apply such a change.
static bool is_device_change(const void *settings) {
    bool is_same_device =
        read_int(settings, MENU_DEVICE_INDEX) == read_int(settings, APPLIED_DEVICE_INDEX);
    bool is_fullscreen = read_byte(settings, MENU_IS_FULLSCREEN) != 0;
    bool is_windowed = read_byte(settings, APPLIED_IS_WINDOWED) != 0;

    // A fullscreen choice while the screen is windowed, or a windowed choice while it is
    // fullscreen, changes the window mode.
    return !is_same_device || is_fullscreen == is_windowed;
}


// `is_movie_playing` returns whether the application plays one of the start-up movies.
static bool is_movie_playing(void) {
    const void *app = read_pointer((const void *)APP_POINTER_ADDRESS, 0);
    return app && read_pointer(app, APP_MOVIE);
}


// `save_size` writes a modern size, or "off" for `NO_SIZE_INDEX`, to the `resolution` line in
// gcmod.ini. It skips the write when the line already holds that size.
static void save_size(int size_index) {
    if (size_index == saved_size_index)
        return;
    char size_text[SIZE_TEXT_SIZE] = "off";
    if (size_index != NO_SIZE_INDEX) {
        const ModernSize *size = get_modern_size(size_index);
        snprintf(size_text, sizeof size_text, "%dx%d", size->width, size->height);
    }
    if (save_config_line("resolution", size_text))
        saved_size_index = size_index;
}


// `run_game_change` lets the game apply the video menu. The game would find no width for a modern
// entry index. During its call, it sees the 1024x768 entry instead, and the menu gets the modern
// entry back after it.
static bool run_game_change(void *settings) {
    int size_index = read_int(settings, MENU_SIZE_INDEX);
    bool is_modern_size = size_index >= FIRST_MODERN_SIZE_INDEX;
    if (is_modern_size)
        write_int(settings, MENU_SIZE_INDEX, START_SIZE_INDEX);
    bool is_running = original_apply_video_menu();
    if (is_modern_size)
        write_int(settings, MENU_SIZE_INDEX, size_index);
    return is_running;
}


// `resize_renderer` changes the screen of the D3DX renderer to a modern size in place, and falls
// back to 1024x768 when Direct3D refuses that size. It returns whether Direct3D accepted it.
static bool resize_renderer(void *renderer, int size_index) {
    const ModernSize *size = get_modern_size(size_index);
    void *const *vtable = read_pointer(renderer, 0);
    ReleaseContextFunction release_context = (ReleaseContextFunction)vtable[RELEASE_CONTEXT_SLOT];
    SetSizeFunction set_size = (SetSizeFunction)vtable[SET_SIZE_SLOT];
    release_context(renderer);
    bool is_resized = SUCCEEDED(set_size(renderer, size->width, size->height, IS_SIZE_CHANGE));

    // Without a fallback, the game would show the error text of the failed context and go on
    // without a Direct3D device, which would crash its next frame.
    if (!is_resized) {
        write_log("resolution: Direct3D refused %s; back to %dx%d", size->label, START_WIDTH,
                  START_HEIGHT);
        release_context(renderer);
        set_size(renderer, START_WIDTH, START_HEIGHT, IS_SIZE_CHANGE);
    }

    // `is_size_applied()` accepts the resulting screen size for this entry, even when it differs
    // from the target. Otherwise, each apply of the video menu would resize the screen again.
    resized_size_index = size_index;
    read_screen_size(renderer, &resized_width, &resized_height);

    // This resize bypasses the game's own size change. Without a new cursor area, the cursor would
    // stay inside the area of the old size.
    SetMouseAreaFunction set_mouse_area = (SetMouseAreaFunction)SET_MOUSE_AREA_ADDRESS;
    int layout_width = read_int(renderer, RENDERER_WIDTH);
    int layout_height = read_int(renderer, RENDERER_HEIGHT);
    void *mouse = read_pointer((const void *)MOUSE_POINTER_ADDRESS, 0);
    set_mouse_area(mouse, 0, 0, layout_width, layout_height);
    write_log("resolution: screen now %dx%d", resized_width, resized_height);
    return is_resized;
}


// `is_size_applied` returns whether the screen has the modern size of `size_index`, or the screen
// size that the last resize to this entry produced.
static bool is_size_applied(const void *renderer, int size_index) {
    const ModernSize *size = get_modern_size(size_index);
    int width;
    int height;
    read_screen_size(renderer, &width, &height);
    bool is_target = width == size->width && height == size->height;
    bool is_result_of_index = size_index == resized_size_index;
    bool is_result = is_result_of_index && width == resized_width && height == resized_height;
    return is_target || is_result;
}


// `is_modern_size_current` returns whether the screen already shows the modern size of
// `size_index` at the color depth chosen in the menu.
static bool is_modern_size_current(const void *settings, const void *renderer, int size_index) {
    uint8_t is_menu_32_bit = read_byte(settings, MENU_IS_32_BIT);
    bool is_same_color = is_menu_32_bit == read_byte(settings, APPLIED_IS_32_BIT);
    return is_same_color && is_size_applied(renderer, size_index);
}


// `apply_modern_size` resizes the screen to a modern size and saves that size in gcmod.ini. When
// Direct3D refuses the size, the function removes it from the size row and chooses 1024x768.
static void apply_modern_size(void *settings, void *renderer, int size_index) {
    // The applied width stays 1024 at every modern size. The game saves it in data/gcvideo.dat,
    // and a width that is not one of its own would end its next start, before the core loads,
    // with the fatal error "Unsupported resolution". Once the hook is gone, the game also finds
    // no change in the applied width.
    write_int(settings, APPLIED_WIDTH, get_start_width(settings));
    if (is_modern_size_current(settings, renderer, size_index))
        return;
    uint8_t is_menu_32_bit = read_byte(settings, MENU_IS_32_BIT);

    write_byte(settings, APPLIED_IS_32_BIT, is_menu_32_bit);
    if (resize_renderer(renderer, size_index)) {
        save_size(size_index);
        return;
    }

    // `resize_renderer()` fell back to 1024x768. The size row leaves the refused size out the next
    // time the game builds the video menu.
    is_size_offered[size_index - FIRST_MODERN_SIZE_INDEX] = false;
    write_int(settings, MENU_SIZE_INDEX, START_SIZE_INDEX);
    write_int(settings, APPLIED_WIDTH, read_int(renderer, RENDERER_WIDTH));
    save_size(NO_SIZE_INDEX);
}


// `leave_modern_size` prepares the game to apply one of its own sizes after a modern size, and
// saves "off" in gcmod.ini.
static void leave_modern_size(void *settings, const void *renderer) {
    int width;
    int height;
    read_screen_size(renderer, &width, &height);

    // At its own sizes, the game keeps the renderer width in `APPLIED_WIDTH`. A renderer of
    // another width has a modern size, and a cleared field makes the game apply its own size
    // again.
    if (width != read_int(settings, APPLIED_WIDTH))
        write_int(settings, APPLIED_WIDTH, 0);
    save_size(NO_SIZE_INDEX);
}


// `hook_set_renderer_size` gives the first screen of the D3DX renderer the size saved in
// gcmod.ini, since data/gcvideo.dat holds only the game's own sizes. Size changes after the first
// screen, and the other renderers, keep the size that the game asks for.
static HRESULT THISCALL hook_set_renderer_size(void *renderer, int width, int height, int flag) {
    bool is_d3dx_renderer = read_pointer(renderer, 0) == (void *)D3DX_RENDERER_VTABLE;
    if (!is_d3dx_renderer || flag == IS_SIZE_CHANGE)
        return original_set_renderer_size(renderer, width, height, flag);
    if (saved_size_index == NO_SIZE_INDEX)
        return original_set_renderer_size(renderer, width, height, flag);
    const ModernSize *size = get_modern_size(saved_size_index);
    return original_set_renderer_size(renderer, size->width, size->height, flag);
}


// `restart_movie` frees the open start-up movie, as the game does when the player skips it, and
// sets the application state back to the state that opens the same movie again.
static void restart_movie(void) {
    void *app = read_pointer((const void *)APP_POINTER_ADDRESS, 0);
    void *movie = read_pointer(app, APP_MOVIE);
    DestroyMovieFunction destroy_movie = (DestroyMovieFunction)DESTROY_MOVIE_ADDRESS;
    GameDeleteFunction game_delete = (GameDeleteFunction)GAME_DELETE_ADDRESS;
    destroy_movie(movie);
    game_delete(movie);
    write_pointer(app, APP_MOVIE, NULL);

    // States 0, 1 and 2 open the movies sierra, massive and intro, with the next state set to 1, 2
    // or 3. State 7 plays the open movie, then goes to the next state. The next state minus 1 is
    // therefore the state that opened this movie.
    write_int(app, APP_STATE, read_int(app, APP_NEXT_STATE) - 1);
    write_log("resolution: intro movie restarted at the new size");
}


// `hook_apply_video_menu` applies a modern size in place when the D3DX renderer can resize without
// a device change, and lets the game apply every other choice of the video menu.
static bool hook_apply_video_menu(void) {
    void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    void *renderer = read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);

    // At start-up, the game chose its size from data/gcvideo.dat. The first call replaces that
    // choice with the modern size saved in gcmod.ini.
    if (is_restore_pending) {
        write_int(settings, MENU_SIZE_INDEX, saved_size_index);
        is_restore_pending = false;
    }

    int size_index = read_int(settings, MENU_SIZE_INDEX);
    bool is_d3dx_renderer = read_pointer(renderer, 0) == (void *)D3DX_RENDERER_VTABLE;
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
        (ConstructSizeRowFunction)CONSTRUCT_SIZE_ROW_ADDRESS;
    void *size_row = construct_size_row(game_new(SIZE_ROW_BYTES), 0);

    // Both rows write the choice to the same menu size index.
    void *size_index_pointer = read_pointer(game_row, SIZE_ROW_INDEX_POINTER);
    write_pointer(size_row, SIZE_ROW_INDEX_POINTER, size_index_pointer);
    void *const *vtable = read_pointer(size_row, 0);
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


// `hook_add_size_entry` builds the modern size row once the game adds its 1024x768 entry, which
// marks the row as the game size row.
static void THISCALL hook_add_size_entry(void *size_row, const char *label, int size_index) {
    original_add_size_entry(size_row, label, size_index);
    if (size_index != START_SIZE_INDEX)
        return;
    game_size_row = size_row;
    modern_size_row = make_modern_size_row(size_row);
}


// `hook_add_page_widget` adds the modern size row to the menu page right after the game size row.
static void THISCALL hook_add_page_widget(void *page, void *widget, int flag) {
    original_add_page_widget(page, widget, flag);
    if (widget != game_size_row)
        return;
    game_size_row = NULL;
    if (!modern_size_row)
        return;
    original_add_page_widget(page, modern_size_row, flag);
    modern_size_row = NULL;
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
        write_log("resolution: no desktop size found; the game keeps its own sizes");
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

        // Displays can list modes larger than their panel, which the graphics card scales down.
        // The game failed to start Direct3D in such a mode: 2560x1440 on a display whose widest
        // mode was 2880x1620.
        bool is_width_in_desktop = size->width <= desktop_width;
        bool is_in_desktop = is_width_in_desktop && size->height <= desktop_height;
        is_size_offered[modern_index] = is_display_size && is_in_desktop;
        is_any_offered = is_any_offered || is_size_offered[modern_index];

        const char *offer_text = "in the video menu";
        if (!is_in_desktop)
            offer_text = "larger than the desktop";
        else if (!is_display_size)
            offer_text = "not offered by the display";
        write_log("modern resolution %s: %s (desktop %dx%d)", size->label, offer_text,
                  desktop_width, desktop_height);
    }
    return is_any_offered;
}


// `find_saved_size` finds the size entry of the `resolution` line in gcmod.ini, which the first
// apply of the video menu restores. A width of 0 stands for "off".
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
    write_log("gcmod.ini: resolution %dx%d is not a size of the video menu",
              config->saved_resolution_width, config->saved_resolution_height);
}


// `is_modern_screen_size` compares the size with each entry of `MODERN_SIZES`, whether the size
// row shows it or not.
bool is_modern_screen_size(int width, int height) {
    for (int modern_index = 0; modern_index < MODERN_SIZE_COUNT; modern_index++) {
        const ModernSize *size = &MODERN_SIZES[modern_index];
        if (size->width == width && size->height == height)
            return true;
    }
    return false;
}


// `install_resolution_hook` installs the hooks when the display offers at least one modern size.
// The video menu hook is required. Each of the others adds one part: the saved size at the start,
// or the modern size row.
void install_resolution_hook(InstallHookFunction install_hook, const ModConfig *config) {
    if (!config->is_modern_resolution_on || !find_desktop_size() || !find_offered_sizes())
        return;
    find_saved_size(config);
    original_apply_video_menu = install_hook(APPLY_VIDEO_MENU_ADDRESS,
                                             APPLY_VIDEO_MENU_STOLEN_BYTES,
                                             (const void *)hook_apply_video_menu);
    if (!original_apply_video_menu) {
        write_log("hook of the video menu failed: the game keeps its own sizes");
        return;
    }

    original_set_renderer_size = install_hook(SET_RENDERER_SIZE_ADDRESS,
                                              SET_RENDERER_SIZE_STOLEN_BYTES,
                                              (const void *)hook_set_renderer_size);
    if (!original_set_renderer_size)
        write_log("hook of the renderer size failed: the game starts at its own size");

    // The size row needs both hooks. Without the page hook, the entry hook would build rows that
    // no page shows.
    original_add_page_widget = install_hook(ADD_PAGE_WIDGET_ADDRESS, ADD_PAGE_WIDGET_STOLEN_BYTES,
                                            (const void *)hook_add_page_widget);
    if (!original_add_page_widget) {
        write_log("hook of the menu pages failed: "
                  "the video menu shows only the sizes of the game");
        return;
    }
    original_add_size_entry = install_hook(ADD_SIZE_ENTRY_ADDRESS, ADD_SIZE_ENTRY_STOLEN_BYTES,
                                           (const void *)hook_add_size_entry);
    if (!original_add_size_entry)
        write_log("hook of the size list failed: the video menu shows only the sizes of the game");
}


// `stop_resolution` sets the menu back from a modern entry to 1024x768 before the core unloads,
// which gives the game's own code an index that it can read in case the next core has no hook.
// The screen keeps its size until the next change in the video menu.
void stop_resolution(void) {
    if (!original_apply_video_menu)
        return;
    void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    if (read_int(settings, MENU_SIZE_INDEX) >= FIRST_MODERN_SIZE_INDEX)
        write_int(settings, MENU_SIZE_INDEX, START_SIZE_INDEX);
}
