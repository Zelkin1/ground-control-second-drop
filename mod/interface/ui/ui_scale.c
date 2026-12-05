// Interface scale: at the modern screen sizes of `resolution.c`, and at the desktop size of its
// borderless window, the game lays out its interface in a smaller "game screen", the screen size
// divided by the `ui_scale` factor. Each 2D drawing is stretched from game screen coordinates to
// screen pixels. The hooks below stretch image copies and movie frames. They also set up the
// device hooks in screen_scale.c, and these stretch screen-space vertices, viewports, and cleared
// rectangles. The 3D view is drawn through the scaled viewport and keeps every screen pixel. The
// grass draw stretches its screen-space vertices itself and draws them past the device hooks
// (`screen_scale_draw_prescaled_indexed_primitive`).
//
//   Both start at the top left corner, with y growing downward:
//
//   game screen                      screen pixels
//   (0, 0)                           (0, 0)
//     +-------------+                  +--------------------------+
//     |  * (x, y)   |   stretched      |    * (x * x_factor,      |
//     |             |   -------->      |       y * y_factor)      |
//     +-------------+                  |                          |
//          (game_width, game_height)   +--------------------------+
//                                           (screen_width, screen_height)
//
// Addresses are code and data addresses in gc.exe, and the other numbers below are byte offsets
// in game objects or vtable slots. Each `*_STOLEN_BYTES` count (gc_*.h) is the length of the
// whole instructions that the hook overwrites at its address.

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "interface.h"
#include "profiler.h"
#include "settings.h"
#include "screen_scale.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_input.h"
#include "gc_screen.h"
#include "gc_sessions.h"

// The gc.exe addresses and stolen byte counts are in the gc_*.h headers, with the offsets that
// other files also read. The drawing hooks wrap three game functions:
// - the context creation (`CREATE_CONTEXT_ADDRESS`): it creates the Direct3D context of the D3DX
//   renderer for its current screen size;
// - the image copy (`BLIT_IMAGE_ADDRESS`) from a texture surface to the render target;
// - the movie frame display (`SHOW_MOVIE_FRAME_ADDRESS`) on the movie's target surface.
#define MOVIE_TARGET_SURFACE 4        // DirectDraw surface that receives the frames

// D3DX renderer. `RENDERER_WIDTH` and `RENDERER_HEIGHT` (gc_screen.h) hold the layout size of the
// interface. While the interface is scaled, the layout size is the game screen size.
#define RENDERER_CONTEXT 0x48        // D3DX context

// Menu pages have a fixed size of 640x480. The video settings hold the position of their top left
// corner on the layout (`SETTINGS_MENU_ORIGIN_X` and `SETTINGS_MENU_ORIGIN_Y`, gc_application.h).
#define MENU_WIDTH 640
#define MENU_HEIGHT 480

// Image that `BLIT_IMAGE_ADDRESS` copies: its texture, its position on the layout, its size, and
// the top left corner of the copied area in the texture.
#define IMAGE_TEXTURE 0
#define IMAGE_X 4
#define IMAGE_Y 8
#define IMAGE_WIDTH 0xc
#define IMAGE_HEIGHT 0x10
#define IMAGE_SOURCE_X 0x14
#define IMAGE_SOURCE_Y 0x18
#define TEXTURE_SURFACE_OWNER 0x3c        // object that holds the texture's DirectDraw surface
#define OWNER_SURFACE 0x3c

// D3DX context method that returns its render target surface.
#define CONTEXT_TARGET_SURFACE_SLOT 8
#define TARGET_SURFACE_INDEX 0

// `CL_Session::Init` (0x4a0dd0) creates the in-game interface (0x4a9800) and stores it at
// session +0x38; the session teardown (0x4a49e0) destroys the session (0x4a0640). The game
// session client at 0x6e611c holds the session at +0xac (docs/game/sessions.md).
//
// The options menu copy (`MENU_COPY_POINTER_ADDRESS`, 0x69c018) exists while the options pages
// are open (0x420580 creates it, and 0x4205e0 frees it). At a core load, it tells whether the
// options are open.

// The dialog change function (`Management::NewChangeDialogFunc`, 0x459bc0, cdecl: command name;
// stolen bytes `push -1; push imm32`) builds the options window (frame, title, Reset button)
// before the menu copy exists. Commands that start with "OPTIONS" open the options or one of
// their tabs, and "BACKFROMOPTIONS" leaves them (the Accept handler at 0x474db3).
#define OPTIONS_COMMAND_PREFIX "OPTIONS"
#define BACK_FROM_OPTIONS_COMMAND "BACKFROMOPTIONS"

// The menu manager update (0x456150, thiscall) runs the dialog fades and replaces the current
// dialog at the end of a fade (docs/game/drawing.md "Menu dialogs and the options window"). The
// dialog slots were seen at run time.
#define MANAGER_OVERLAY_DIALOG 0x70          // the options window during a mission
#define MANAGER_CURRENT_DIALOG 0x74          // menu page or options window; null in a mission
#define MANAGER_BACKGROUND_MOVIE 0xc8        // movie player of the turning stars

// Movie player file name (a game string) and the movie load (thiscall: file name, 0, 0), as in
// docs/game/drawing.md "Menu background movie", then the game string assign (thiscall: string,
// text). The copy of the file name has the Windows path size limit.
#define MOVIE_NAME_SIZE 260

// Dialog slots that `read_menu_dialogs()` reads: the overlay dialog, then the current dialog.
#define OVERLAY_DIALOG_INDEX 0
#define CURRENT_DIALOG_INDEX 1
#define MENU_DIALOG_COUNT 2

// The two option sliders reset to the defaults of the `ui_scale` and `menu_scale` settings
// (settings.c). The fallback limit is the 1080p limit, for a screen that the mod does not scale
// yet.
#define NO_SCALE 1.0f
#define FALLBACK_SCALE_LIMIT 2.25f
#define SCALE_TEXT_SIZE 16
#define FRENCH_KEYWORD "voix"
#define FRENCH_MISSION_LABEL "\xc9" "chelle interface"
#define FRENCH_MENU_LABEL "\xc9" "chelle menus"
#define ENGLISH_MISSION_LABEL "Interface scale"
#define ENGLISH_MENU_LABEL "Menu scale"

typedef HRESULT(THISCALL *CreateContextFunction)(void *renderer, int first_argument,
                                                 int second_argument);
typedef void(THISCALL *BlitImageFunction)(void *renderer, const void *image);
typedef bool(THISCALL *ShowMovieFrameFunction)(void *movie);
typedef HRESULT(WINAPI *SurfaceBltFunction)(IDirectDrawSurface7 *surface, RECT *target_area,
                                            IDirectDrawSurface7 *source, RECT *source_area,
                                            DWORD flags, DDBLTFX *effects);
typedef void(THISCALL *SetMouseAreaFunction)(void *mouse, int left, int top, int right,
                                             int bottom);
typedef IDirectDrawSurface7 *(WINAPI *GetTargetSurfaceFunction)(void *context, DWORD index);
typedef uint32_t(THISCALL *SessionInitFunction)(void *session, uint32_t argument_1,
                                                uint32_t argument_2, uint32_t argument_3,
                                                uint32_t argument_4, uint32_t argument_5,
                                                uint32_t argument_6, uint32_t argument_7,
                                                uint32_t argument_8);
typedef void(THISCALL *SessionDestroyFunction)(void *session);
typedef uint32_t (*ChangeDialogFunction)(const char *command);
typedef void(THISCALL *ManagerUpdateFunction)(void *manager);
typedef uint8_t(THISCALL *MovieLoadFunction)(void *movie, const char *file_name,
                                             uint32_t second_argument, uint32_t third_argument);
typedef void(THISCALL *AssignStringFunction)(void *string, const char *text);

// The `ui_scale` factor from gcsd_settings.ini, before `start_game_screen()` limits it.
static float configured_scale;
static float configured_menu_scale;
static bool is_mission_layout;
static bool is_options_open;
static SessionInitFunction original_session_init;
static SessionDestroyFunction original_session_destroy;
static ChangeDialogFunction original_change_dialog;
static ManagerUpdateFunction original_manager_update;

// `is_close_pending` is set from the close of the options until their fade-out ends, while
// `dialogs_at_close` holds the dialog slots read right after the close.
static bool is_close_pending;
static const void *dialogs_at_close[MENU_DIALOG_COUNT];

static CreateContextFunction original_create_context;
static BlitImageFunction original_blit_image;
static ShowMovieFrameFunction original_show_movie_frame;
static SurfaceBltFunction original_movie_blt;

// screen_scale.c keeps the screen sizes, and whether the renderer holds the game screen size as
// its layout size (`screen_scale_get()`). `is_screen_started` is set from the device patch in
// `start_game_screen()` until the game creates a new context. While `is_load_check_pending` is
// set, the next frame still has to check whether a core that loaded during a game finds a modern
// screen.
static bool is_load_check_pending;
static bool is_screen_started;


// `set_menu_origin` centers the 640x480 menu pages on a layout of the given size.
static void set_menu_origin(int width, int height) {
    void *settings = gc_read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    int origin_x = width / 2 - MENU_WIDTH / 2;
    int origin_y = height / 2 - MENU_HEIGHT / 2;
    gc_write_float(settings, SETTINGS_MENU_ORIGIN_X, (float)origin_x);
    gc_write_float(settings, SETTINGS_MENU_ORIGIN_Y, (float)origin_y);
}


// `set_renderer_size` writes the renderer size that the game lays out the interface in.
static void set_renderer_size(void *renderer, int width, int height) {
    gc_write_int(renderer, RENDERER_WIDTH, width);
    gc_write_int(renderer, RENDERER_HEIGHT, height);
}


// `set_layout_size` gives the interface a layout size: the renderer size that the game lays out
// in, the centered position of the 640x480 menu pages, and the cursor area.
static void set_layout_size(void *renderer, int width, int height) {
    set_renderer_size(renderer, width, height);
    set_menu_origin(width, height);
    void *mouse = gc_read_pointer((const void *)MOUSE_POINTER_ADDRESS, 0);
    SetMouseAreaFunction set_mouse_area = (SetMouseAreaFunction)SET_MOUSE_AREA_ADDRESS;
    if (mouse)
        set_mouse_area(mouse, 0, 0, width, height);
}


static bool is_menu_layout(void) {
    return !is_mission_layout || is_options_open;
}


// `get_layout_scale` returns the configured scale factor of the present layout.
static float get_layout_scale(void) {
    // A menu scale of 0 means that none is set, and the menus then take the `ui_scale` factor.
    bool is_menu_scale = is_menu_layout() && configured_menu_scale;
    return is_menu_scale ? configured_menu_scale : configured_scale;
}


static float get_scale_limit(void) {
    if (!is_screen_started)
        return FALLBACK_SCALE_LIMIT;
    const ScreenScale *screen = screen_scale_get();
    float width_limit = (float)screen->screen_width / MENU_WIDTH;
    float height_limit = (float)screen->screen_height / MENU_HEIGHT;
    return fminf(width_limit, height_limit);
}


// `find_game_size` computes the game screen size for a scale factor, rounded to whole pixels.
static void find_game_size(float scale, int *width, int *height) {
    const ScreenScale *screen = screen_scale_get();
    *width = (int)lroundf((float)screen->screen_width / scale);
    *height = (int)lroundf((float)screen->screen_height / scale);
}


static void apply_game_screen(void *renderer) {
    // A larger factor would leave the game screen smaller than the 640x480 menu pages.
    const ScreenScale *screen = screen_scale_get();
    float scale = get_layout_scale();
    float scale_limit = get_scale_limit();
    if (scale > scale_limit) {
        mod_write_log("ui_scale: %.2f would leave less than 640x480 at %dx%d; %.2f instead", scale,
                      screen->screen_width, screen->screen_height, scale_limit);
        scale = scale_limit;
    }

    // The factors come from the rounded game screen size. The scaled interface then fills the
    // screen exactly, with a factor for each axis.
    int game_width;
    int game_height;
    find_game_size(scale, &game_width, &game_height);
    screen_scale_set_game_size(game_width, game_height);
    set_layout_size(renderer, game_width, game_height);
    mod_write_log("ui_scale: screen %dx%d, game screen %dx%d (scale %.2f, %s)",
                  screen->screen_width, screen->screen_height, game_width, game_height, scale,
                  is_menu_layout() ? "menus" : "mission");
}


static void switch_layout(bool is_mission);


// `start_game_screen` records the screen size of a renderer at a modern size, patches its device
// methods, and lays out the game screen for the menus or the mission that runs.
static void start_game_screen(void *renderer) {
    screen_scale_set_size(gc_read_int(renderer, RENDERER_WIDTH),
                          gc_read_int(renderer, RENDERER_HEIGHT));

    // Without the device hooks, the game would draw the smaller layout unscaled.
    if (!screen_scale_patch_device(gc_read_pointer(renderer, RENDERER_DEVICE)))
        return;
    is_screen_started = true;
    switch_layout(is_mission_layout);
}


// `find_ingame_interface` returns the in-game interface of the client session, or NULL while
// no mission runs.
static void *find_ingame_interface(void) {
    const void *client = gc_read_pointer((const void *)SESSION_CLIENT_POINTER_ADDRESS, 0);
    const void *session = client ? gc_read_pointer(client, CLIENT_SESSION) : NULL;
    return session ? gc_read_pointer(session, SESSION_INTERFACE) : NULL;
}


// `ui_scale_has_ingame_interface` returns whether a mission runs, with its in-game interface.
bool ui_scale_has_ingame_interface(void) {
    return find_ingame_interface() != NULL;
}


// `reload_menu_movie` loads the menu background movie (the turning stars) again to rebuild it at
// the present renderer size. The movie then starts over.
static void reload_menu_movie(void) {
    const void *manager = gc_read_pointer((const void *)MENU_MANAGER_POINTER_ADDRESS, 0);
    void *movie = manager ? gc_read_pointer(manager, MANAGER_BACKGROUND_MOVIE) : NULL;
    const char *loaded_name = movie ? gc_read_pointer(movie, MOVIE_FILE_NAME) : NULL;
    if (!loaded_name || !loaded_name[0])
        return;

    // The load takes the renderer size in several places: the camera viewport of the reset and
    // the default view areas of the .cut file events. It skips an unchanged file name, as on a
    // return from the options (docs/game/drawing.md "Menu background movie"), and a viewport
    // change alone left the movie off center (seen in game). The name is cleared to force the
    // load, and copied first: the assign could free the buffer of `loaded_name`.
    char file_name[MOVIE_NAME_SIZE];
    snprintf(file_name, sizeof file_name, "%s", loaded_name);
    AssignStringFunction assign_string = (AssignStringFunction)STRING_ASSIGN_ADDRESS;
    assign_string(gc_get_field_address(movie, MOVIE_FILE_NAME), "");
    ((MovieLoadFunction)MOVIE_LOAD_ADDRESS)(movie, file_name, 0, 0);
}


// `switch_layout` selects the menu or the mission scale, and computes the game screen for it once
// a modern screen has started. Outside a mission, a new game screen size reloads the menu
// background movie, and during a mission, the in-game interface is placed again.
static void switch_layout(bool is_mission) {
    is_mission_layout = is_mission;
    void *renderer = gc_read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    if (!is_screen_started || !renderer)
        return;
    const ScreenScale *screen = screen_scale_get();
    int old_width = screen->game_width;
    int old_height = screen->game_height;
    apply_game_screen(renderer);
    bool is_size_changed = screen->game_width != old_width || screen->game_height != old_height;
    if (!is_mission && is_size_changed)
        reload_menu_movie();

    // The in-game interface keeps the places that it got at its creation. Without new places, a
    // scale change during a mission would leave its widgets away from the screen edges.
    void *game_interface = find_ingame_interface();
    if (is_mission && game_interface)
        ingame_layout_relayout_interface(game_interface, screen->game_width, screen->game_height);
}


static uint32_t THISCALL hook_session_init(void *session, uint32_t argument_1, uint32_t argument_2,
                                           uint32_t argument_3, uint32_t argument_4,
                                           uint32_t argument_5, uint32_t argument_6,
                                           uint32_t argument_7, uint32_t argument_8) {
    switch_layout(true);
    return original_session_init(session, argument_1, argument_2, argument_3, argument_4,
                                 argument_5, argument_6, argument_7, argument_8);
}


static void THISCALL hook_session_destroy(void *session) {
    original_session_destroy(session);
    switch_layout(false);
}


static void set_options_open(bool is_open) {
    if (is_options_open == is_open)
        return;
    is_options_open = is_open;
    switch_layout(is_mission_layout);
}


// `read_menu_dialogs` reads the two menu manager slots that can hold the options window: the
// overlay dialog holds it during a mission, and the current dialog in the menus (both seen at
// run time).
static void read_menu_dialogs(const void **dialogs) {
    const void *manager = gc_read_pointer((const void *)MENU_MANAGER_POINTER_ADDRESS, 0);
    dialogs[OVERLAY_DIALOG_INDEX] =
        manager ? gc_read_pointer(manager, MANAGER_OVERLAY_DIALOG) : NULL;
    dialogs[CURRENT_DIALOG_INDEX] =
        manager ? gc_read_pointer(manager, MANAGER_CURRENT_DIALOG) : NULL;
}


// `apply_pending_close` switches away from the options layout once the options have faded out
// after their close. The end of the fade changes a dialog slot: during a mission, the dialog
// change with a null command clears the overlay, and in the menus, the next page replaces them.
static void apply_pending_close(void) {
    if (!is_close_pending)
        return;
    const void *dialogs[MENU_DIALOG_COUNT];
    read_menu_dialogs(dialogs);
    bool is_overlay_same = dialogs[OVERLAY_DIALOG_INDEX] == dialogs_at_close[OVERLAY_DIALOG_INDEX];
    bool is_current_same = dialogs[CURRENT_DIALOG_INDEX] == dialogs_at_close[CURRENT_DIALOG_INDEX];
    if (is_overlay_same && is_current_same)
        return;
    is_close_pending = false;
    set_options_open(false);
}


// `hook_change_dialog` switches to the menu layout when the options open, and waits for the end
// of their fade-out when they close.
static uint32_t hook_change_dialog(const char *command) {
    size_t prefix_length = strlen(OPTIONS_COMMAND_PREFIX);
    bool is_options_command = command && !strncmp(command, OPTIONS_COMMAND_PREFIX, prefix_length);
    bool is_closing = command && is_options_open && !strcmp(command, BACK_FROM_OPTIONS_COMMAND);

    // The switch comes before the original call. The original call builds the options window and
    // starts its fade-in at the menu scale. An open during the fade-out of a close ends the wait;
    // otherwise, the next slot change would switch away while the options show.
    if (is_options_command) {
        is_close_pending = false;
        set_options_open(true);
    }

    // After a close, the game builds the next page in the dialog change with a null command at
    // the end of the fade-out, where the fade value is 0. A test log showed the start page movies
    // loading there, with the renderer size of that moment. The switch therefore comes before the
    // original call; otherwise, the page would be built at the options layout.
    if (!command && is_close_pending) {
        is_close_pending = false;
        set_options_open(false);
    }
    uint32_t result = original_change_dialog(command);
    if (is_closing) {
        is_close_pending = true;
        read_menu_dialogs(dialogs_at_close);
    } else {
        apply_pending_close();
    }
    return result;
}


// `hook_manager_update` runs the manager update, and then checks whether the options have faded
// out. The manager update ends the fade-out of a dialog and replaces the current dialog in the
// menus.
static void THISCALL hook_manager_update(void *manager) {
    original_manager_update(manager);
    apply_pending_close();
}


static bool is_french_label(const char *voice_label) {
    if (!voice_label)
        return false;
    char lower_label[OPTIONS_LABEL_SIZE];
    int length = 0;
    for (; voice_label[length] && length < OPTIONS_LABEL_SIZE - 1; length++)
        lower_label[length] = (char)tolower((unsigned char)voice_label[length]);
    lower_label[length] = '\0';
    return strstr(lower_label, FRENCH_KEYWORD) != NULL;
}


static void set_scale_slider(OptionsSlider *slider, const char *label) {
    snprintf(slider->label, sizeof slider->label, "%s", label);
    slider->min_value = NO_SCALE;
    slider->max_value = get_scale_limit();
}


static void prepare_mission_slider(OptionsSlider *slider, const char *voice_label) {
    bool is_french = is_french_label(voice_label);
    set_scale_slider(slider, is_french ? FRENCH_MISSION_LABEL : ENGLISH_MISSION_LABEL);
}


static void prepare_menu_slider(OptionsSlider *slider, const char *voice_label) {
    bool is_french = is_french_label(voice_label);
    set_scale_slider(slider, is_french ? FRENCH_MENU_LABEL : ENGLISH_MENU_LABEL);
}


static float get_mission_scale(void) {
    return configured_scale;
}


static float get_menu_scale(void) {
    return configured_menu_scale ? configured_menu_scale : configured_scale;
}


static void save_scale_line(const char *name, float scale) {
    char scale_text[SCALE_TEXT_SIZE];
    snprintf(scale_text, sizeof scale_text, "%.2f", scale);
    settings_save_config_line(name, scale_text);
}


// `apply_scale_change` lays out the game screen again after a scale change, unless the options
// are open: then the switch after their fade-out applies the new scale.
static void apply_scale_change(void) {
    // Accept saves the options while their page still shows. A switch at that moment would draw
    // the page off center for a few frames.
    if (!is_options_open)
        switch_layout(is_mission_layout);
}


static void apply_mission_scale(float scale) {
    configured_scale = scale;
    save_scale_line("ui_scale", scale);
    apply_scale_change();
}


static void apply_menu_scale(float scale) {
    configured_menu_scale = scale;
    save_scale_line("menu_scale", scale);
    apply_scale_change();
}


static OptionsSlider mission_slider;
static OptionsSlider menu_slider;


static void register_scale_sliders(void) {
    mission_slider = (OptionsSlider){
        .place = SLIDER_PAGE_END,
        .default_value = settings_find_setting_default_number("ui_scale"),
        .get_value = get_mission_scale,
        .apply = apply_mission_scale,
        .prepare = prepare_mission_slider,
    };
    menu_slider = (OptionsSlider){
        .place = SLIDER_PAGE_END,
        .default_value = settings_find_setting_default_number("menu_scale"),
        .get_value = get_menu_scale,
        .apply = apply_menu_scale,
        .prepare = prepare_menu_slider,
    };
    options_page_register_slider(&mission_slider);
    options_page_register_slider(&menu_slider);
}


// `is_scaled_screen_size` returns whether the interface is scaled at `width` x `height`: a modern
// size, or the desktop size of the borderless window.
static bool is_scaled_screen_size(int width, int height) {
    return resolution_is_modern_screen_size(width, height) ||
           resolution_is_borderless_screen_size(width, height);
}


// `hook_create_context` stops the scaling while the game creates the Direct3D context, and starts
// it again on the new context when it has a scaled screen size (`is_scaled_screen_size`).
static HRESULT THISCALL hook_create_context(void *renderer, int first_argument,
                                            int second_argument) {
    // The renderer gets the screen size back first. Otherwise, the game would create the context
    // at the smaller game screen size. A size that the game set itself stays as it is.
    const ScreenScale *screen = screen_scale_get();
    bool is_game_width = gc_read_int(renderer, RENDERER_WIDTH) == screen->game_width;
    bool is_game_height = gc_read_int(renderer, RENDERER_HEIGHT) == screen->game_height;
    if (screen->is_scaled && is_game_width && is_game_height)
        set_renderer_size(renderer, screen->screen_width, screen->screen_height);
    screen_scale_clear();
    is_screen_started = false;

    HRESULT result = original_create_context(renderer, first_argument, second_argument);
    int width = gc_read_int(renderer, RENDERER_WIDTH);
    int height = gc_read_int(renderer, RENDERER_HEIGHT);
    if (SUCCEEDED(result) && is_scaled_screen_size(width, height))
        start_game_screen(renderer);
    return result;
}


// `hook_blit_image` replaces the game's image copy with a DirectDraw copy that stretches the image
// from its game screen area to the matching screen area.
static void THISCALL hook_blit_image(void *renderer, const void *image) {
    const ScreenScale *screen = screen_scale_get();
    if (!screen->is_scaled) {
        original_blit_image(renderer, image);
        return;
    }

    // Find the render target and the texture surface of the image.
    void *context = gc_read_pointer(renderer, RENDERER_CONTEXT);
    void *const *context_vtable = gc_read_vtable(context);
    GetTargetSurfaceFunction get_target_surface =
        (GetTargetSurfaceFunction)context_vtable[CONTEXT_TARGET_SURFACE_SLOT];
    IDirectDrawSurface7 *target = get_target_surface(context, TARGET_SURFACE_INDEX);
    const void *texture = gc_read_pointer(image, IMAGE_TEXTURE);
    const void *surface_owner = gc_read_pointer(texture, TEXTURE_SURFACE_OWNER);
    IDirectDrawSurface7 *source = gc_read_pointer(surface_owner, OWNER_SURFACE);

    // The bottom edge of the copied texture area stops one row above the game screen height.
    // TODO: confirm why the texture area is limited by the game screen height.
    int source_x = gc_read_int(image, IMAGE_SOURCE_X);
    int source_y = gc_read_int(image, IMAGE_SOURCE_Y);
    RECT source_area = {
        .left = source_x,
        .top = source_y,
        .right = source_x + gc_read_int(image, IMAGE_WIDTH),
        .bottom = source_y + gc_read_int(image, IMAGE_HEIGHT),
    };
    if (source_area.bottom > screen->game_height - 1)
        source_area.bottom = screen->game_height - 1;

    // The target area has the size of the copied area, scaled with its position on the layout.
    LONG left = gc_read_int(image, IMAGE_X);
    LONG top = gc_read_int(image, IMAGE_Y);
    RECT target_area = {
        .left = screen_scale_convert_x(left),
        .top = screen_scale_convert_y(top),
        .right = screen_scale_convert_x(left + source_area.right - source_area.left),
        .bottom = screen_scale_convert_y(top + source_area.bottom - source_area.top),
    };
    HRESULT result =
        target->lpVtbl->Blt(target, &target_area, source, &source_area, DDBLT_WAIT, NULL);
    if (FAILED(result))
        mod_write_log("ui_scale: image copy failed (0x%08lx)", (unsigned long)result);
}


// `hook_movie_blt` stretches a movie frame copy from its game screen area to the matching screen
// area. It replaces the `Blt` method of the movie's target surface only during
// `hook_show_movie_frame()`.
static HRESULT WINAPI hook_movie_blt(IDirectDrawSurface7 *surface, RECT *target_area,
                                     IDirectDrawSurface7 *source, RECT *source_area, DWORD flags,
                                     DDBLTFX *effects) {
    RECT screen_area;
    bool is_game_area =
        target_area && screen_scale_is_in_game_screen(target_area->left, target_area->top,
                                                      target_area->right, target_area->bottom);
    if (is_game_area) {
        screen_area.left = screen_scale_convert_x(target_area->left);
        screen_area.top = screen_scale_convert_y(target_area->top);
        screen_area.right = screen_scale_convert_x(target_area->right);
        screen_area.bottom = screen_scale_convert_y(target_area->bottom);
        target_area = &screen_area;
    }
    return original_movie_blt(surface, target_area, source, source_area, flags, effects);
}


// `write_method` overwrites one vtable entry, and returns whether the write worked.
static bool write_method(void **entry, void *method) {
    return screen_scale_write_protected((void *)entry, (const void *)&method, sizeof *entry);
}


// `hook_show_movie_frame` shows a movie frame with `hook_movie_blt()` in place of the target
// surface's `Blt` method. The vtable is shared by other surfaces of the same class. Left in place,
// the hook would also scale copies that are not movie frames.
static bool THISCALL hook_show_movie_frame(void *movie) {
    if (!screen_scale_get()->is_scaled)
        return original_show_movie_frame(movie);
    IDirectDrawSurface7 *target = gc_read_pointer(movie, MOVIE_TARGET_SURFACE);
    void **blt_entry = (void **)&target->lpVtbl->Blt;
    original_movie_blt = (SurfaceBltFunction)*blt_entry;
    if (!write_method(blt_entry, (void *)hook_movie_blt))
        return original_show_movie_frame(movie);
    bool result = original_show_movie_frame(movie);
    write_method(blt_entry, (void *)original_movie_blt);
    return result;
}


// `is_scaled_screen_renderer` returns whether `renderer` is a D3DX renderer with a scaled screen
// size (`is_scaled_screen_size`).
static bool is_scaled_screen_renderer(const void *renderer) {
    if (!renderer || gc_read_pointer(renderer, 0) != (void *)D3DX_RENDERER_VTABLE)
        return false;
    int width = gc_read_int(renderer, RENDERER_WIDTH);
    return is_scaled_screen_size(width, gc_read_int(renderer, RENDERER_HEIGHT));
}


// `ui_scale_install_hook` installs the hooks that scale the interface. The context hook is
// required; the image and movie hooks each scale one kind of drawing. A `ui_scale_factor` of 0
// stands for "off".
void ui_scale_install_hook(InstallHookFunction install_hook, const ModConfig *config) {
    // Only the modern sizes that `resolution.c` offers, and the desktop size of its borderless
    // window, are scaled (`is_scaled_screen_renderer`).
    configured_scale = config->ui_scale_factor ? config->ui_scale_factor : NO_SCALE;
    configured_menu_scale = config->menu_scale_factor;

    // A core that loads during a mission would miss the session init hook for it, but finds the
    // in-game interface already created.
    is_mission_layout = find_ingame_interface() != NULL;
    original_create_context = install_hook(CREATE_CONTEXT_ADDRESS, CREATE_CONTEXT_STOLEN_BYTES,
                                           (const void *)hook_create_context);
    if (!original_create_context) {
        mod_write_log("ui_scale: hook of the D3DX context failed: the interface keeps its size");
        return;
    }
    original_blit_image =
        install_hook(BLIT_IMAGE_ADDRESS, BLIT_IMAGE_STOLEN_BYTES, (const void *)hook_blit_image);
    if (!original_blit_image)
        mod_write_log("ui_scale: hook of the image copy failed: copied images keep their size");
    original_show_movie_frame =
        install_hook(SHOW_MOVIE_FRAME_ADDRESS, SHOW_MOVIE_FRAME_STOLEN_BYTES,
                     (const void *)hook_show_movie_frame);
    if (!original_show_movie_frame)
        mod_write_log("ui_scale: hook of the movie frames failed: movies keep their size");
    original_session_init = install_hook(SESSION_INIT_ADDRESS, SESSION_INIT_STOLEN_BYTES,
                                         (const void *)hook_session_init);
    original_session_destroy = install_hook(SESSION_DESTROY_ADDRESS, SESSION_DESTROY_STOLEN_BYTES,
                                            (const void *)hook_session_destroy);
    if (original_session_init && original_session_destroy) {
        register_scale_sliders();
    } else {
        configured_menu_scale = 0;
        mod_write_log("ui_scale: hook of the client session failed: menus keep the ui_scale size, "
                      "and the options have no scale sliders");
    }
    is_options_open = gc_read_pointer((const void *)MENU_COPY_POINTER_ADDRESS, 0) != NULL;
    is_close_pending = false;
    original_change_dialog = install_hook(CHANGE_DIALOG_ADDRESS, CHANGE_DIALOG_STOLEN_BYTES,
                                          (const void *)hook_change_dialog);
    original_manager_update = install_hook(MANAGER_UPDATE_ADDRESS, MANAGER_UPDATE_STOLEN_BYTES,
                                           (const void *)hook_manager_update);
    if (!original_change_dialog || !original_manager_update)
        mod_write_log("ui_scale: hook of the dialog change or the menu update failed: the options "
                      "during a mission keep the ui_scale size");

    // A core that loads during a game finds the context already created. The context hook would
    // not start the scaling before the game creates a new context.
    is_load_check_pending = true;
}


// `ui_scale_note_frame` starts the scaling at the first frame after the core loads, when the
// screen already has a modern size.
void ui_scale_note_frame(void) {
    if (!is_load_check_pending)
        return;
    is_load_check_pending = false;

    void *renderer = gc_read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    if (!is_screen_started && is_scaled_screen_renderer(renderer))
        start_game_screen(renderer);
}


// `ui_scale_read_screen_size` reads the screen size in pixels. While the interface is scaled, the
// renderer holds the game screen size instead.
void ui_scale_read_screen_size(const void *renderer, int *width, int *height) {
    const ScreenScale *screen = screen_scale_get();
    if (screen->is_scaled) {
        *width = screen->screen_width;
        *height = screen->screen_height;
        return;
    }
    *width = gc_read_int(renderer, RENDERER_WIDTH);
    *height = gc_read_int(renderer, RENDERER_HEIGHT);
}


// `ui_scale_stop` gives the renderer and the in-game interface the screen size back, and restores
// the device methods before the core unloads. Otherwise, the device vtable would point to hooks
// in the unloaded core, and the in-game interface would keep the places of the scaled layout.
void ui_scale_stop(void) {
    void *renderer = gc_read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    void *game_interface = find_ingame_interface();
    const ScreenScale *screen = screen_scale_get();
    if (screen->is_scaled && renderer) {
        set_layout_size(renderer, screen->screen_width, screen->screen_height);
        if (game_interface)
            ingame_layout_relayout_interface(game_interface, screen->screen_width,
                                             screen->screen_height);
    }
    screen_scale_clear();
    screen_scale_unpatch_device();
}
