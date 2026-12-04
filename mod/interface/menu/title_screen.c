// Title screen: the start page gets the "Second Drop" logo picture, and the game version line
// gets the mod version. The 3D movies of the menu pages (the rotating planet, the turning stars)
// run slower than the game, and the planet shows from the start of the page fade-in. While a
// page fades out, the logo stays opaque, like the planet. These changes have no setting. The
// dialog parser hook also serves the Mod options page of mod_options.c. docs/game/drawing.md,
// section "Menu dialogs and the options window", describes the dialog parser, the picture
// widget, the version line and the movies.
//
// Addresses are code and data addresses in gc.exe, and the other numbers below are byte offsets
// in game objects or vtable slots. Each `*_STOLEN_BYTES` count is the length of the whole
// instructions that the hook overwrites at its address.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mod.h"
#include "game_entity.h"
#include "game_object.h"

// GitHub release number of the mod, shown after the game version. Change it at each release.
#define RELEASE_VERSION "1.4"

// The dialog parser (cdecl: page name, dialog) builds the widgets of a page from its text file.
#define DIALOG_PARSE_ADDRESS 0x4574a0
#define DIALOG_PARSE_STOLEN_BYTES 7
#define START_PAGE_NAME "STARTUP"

// The `ID_VERSIONTEXT` handler (cdecl: text widget) and the text setter (thiscall: widget, text).
#define VERSION_TEXT_SETUP_ADDRESS 0x47f080
#define VERSION_TEXT_SETUP_STOLEN_BYTES 7
#define SET_TEXT_ADDRESS 0x46abe0
#define SET_TEXT_STOLEN_BYTES 7
#define VERSION_TEXT_SIZE 256                 // buffer size, with the terminating zero

// Picture widget: its size in bytes, constructor, image setter, and area setter slot. The dialog
// widget adder takes the dialog and the widget. An area size of -1 is filled from the image.
#define PICTURE_SIZE 0x58
#define CONSTRUCT_PICTURE_ADDRESS 0x46bdc0
#define SET_PICTURE_IMAGE_ADDRESS 0x46c070
#define ADD_DIALOG_WIDGET_ADDRESS 0x4616b0
#define WIDGET_SET_AREA_SLOT 4
#define SIZE_FROM_IMAGE -1

// The video settings hold the top left corner of the 640x480 menu pages on the layout, the frame
// time in seconds, and the game time in seconds (both double).
#define SETTINGS_POINTER_ADDRESS 0x6a8094
#define MENU_ORIGIN_X 0x82c
#define MENU_ORIGIN_Y 0x830
#define SETTINGS_FRAME_SECONDS 0x1a0
#define SETTINGS_GAME_SECONDS 0x198

// The logo is centered above the planet, in page coordinates. The game logo, which is part of
// the planet movie, fills the space just above the buttons.
#define LOGO_FILE_NAME "gcsd_second_drop_logo.tga"
#define LOGO_WIDTH 256                        // image width set in tools/mod/make_logo.py
#define LOGO_HEIGHT 40                        // image height set in tools/mod/make_logo.py
#define LOGO_TOP 85

// The picture draw (slot 2 of vtable 0x611c70) tints the image with the widget alpha, which the
// page fade sets. Its first instructions are `push esi; mov esi, ecx; mov ecx, [esi + 0x44]`.
// The widget holds its width and height (int) at `+0xc` and `+0x10`.
#define PICTURE_DRAW_ADDRESS 0x46c030
#define PICTURE_DRAW_STOLEN_BYTES 6
#define WIDGET_WIDTH 0xc
#define WIDGET_HEIGHT 0x10
// The menu manager byte at `+0xcd` is 1 while a page fades out (docs/game/drawing.md).
#define MENU_MANAGER_POINTER_ADDRESS 0x6e5610
#define MANAGER_IS_FADING_OUT 0xcd
#define OPAQUE_ALPHA 1.0f                     // widget alpha of a fully shown widget
// The planet movie of dialogs/STARTUP.TXT covers x 12 to 640, and its center is right of the
// page center (320).
#define PLANET_CENTER_X 326

// The 3D movie player update, draw, and load (thiscall: player), and the movie widget draw
// (thiscall: widget), which the mod replaces. The widget holds its player at `+0x34` and its
// alpha (float, the page fade) at `+0x14`, and the player holds its movie file name at `+0xa0`.
#define MOVIE_UPDATE_ADDRESS 0x49d340
#define MOVIE_UPDATE_STOLEN_BYTES 6
#define MOVIE_DRAW_ADDRESS 0x49da70
#define MOVIE_DRAW_STOLEN_BYTES 9
#define MOVIE_LOAD_ADDRESS 0x49e230
#define MOVIE_LOAD_STOLEN_BYTES 7
#define MOVIE_WIDGET_DRAW_ADDRESS 0x4697a0
#define MOVIE_WIDGET_DRAW_STOLEN_BYTES 9
#define MOVIE_WIDGET_PLAYER 0x34
#define MOVIE_FILE_NAME 0xa0
#define CAMERA_FLIGHT_MOVIE "mngm_main"       // part of the camera flight file name
#define WIDGET_ALPHA 0x14
// The menu movies that `find_menu_seconds_field` selects run at this share of the game speed,
// a value chosen by eye in game.
#define MENU_MOVIE_SPEED 0.3

typedef void (*DialogParseFunction)(const char *name, void *dialog);
typedef void (*VersionTextSetupFunction)(void *text_widget);
typedef void(THISCALL *SetTextFunction)(void *text_widget, const char *text);
typedef void *(THISCALL *ConstructPictureFunction)(void *picture);
typedef void(THISCALL *SetPictureImageFunction)(void *picture, const char *file_name,
                                                uint8_t is_full_path, uint8_t is_faction_color);
typedef void(THISCALL *AddDialogWidgetFunction)(void *dialog, void *widget);
typedef void(THISCALL *SetWidgetAreaFunction)(void *widget, int x, int y, int width, int height);
typedef void(THISCALL *PictureDrawFunction)(void *picture);
typedef void(THISCALL *MovieUpdateFunction)(void *movie);
typedef void(THISCALL *MovieDrawFunction)(void *movie);
typedef uint8_t(THISCALL *MovieLoadFunction)(void *movie, const char *file_name,
                                             uint32_t second_argument, uint32_t third_argument);

static DialogParseFunction original_dialog_parse;
static PictureDrawFunction original_picture_draw;
static void *logo_picture;                    // last logo built by `add_logo`; the game owns it
static MovieUpdateFunction original_movie_update;
static MovieDrawFunction original_movie_draw;
static MovieLoadFunction original_movie_load;

// The menu movie clock replaces the game time during the load, update, and draw of a menu movie.
// Its models evaluate their motions at the game time minus their start time, which they take
// from the game time at the load (docs/game/drawing.md, "Menu background movie").
static double menu_movie_seconds;             // menu movie clock
static double last_game_seconds;              // game time at the last clock update
static bool is_menu_clock_started;            // set once the clock holds a time

static VersionTextSetupFunction original_version_text_setup;
static SetTextFunction original_set_text;
static bool is_version_text_setup;            // set while the version line handler runs


// `find_menu_position` turns a page coordinate into a layout coordinate, with the menu origin
// field at `origin_offset` in the video settings.
static int find_menu_position(int page_position, int origin_offset) {
    const void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    return (int)(page_position + read_float(settings, origin_offset));
}


// `find_menu_x` turns an x coordinate on the 640x480 menu page into a layout coordinate.
int find_menu_x(int page_x) {
    return find_menu_position(page_x, MENU_ORIGIN_X);
}


// `find_menu_y` turns a y coordinate on the 640x480 menu page into a layout coordinate.
int find_menu_y(int page_y) {
    return find_menu_position(page_y, MENU_ORIGIN_Y);
}


// `add_logo` builds the logo picture and adds it to the start page `dialog`, the same way as the
// dialog parser builds a PICTURE line (0x457d95). The base widget constructor already sets the
// defaults that the parser writes for a line without options.
static void add_logo(void *dialog) {
    void *picture = ((GameNewFunction)GAME_NEW_ADDRESS)(PICTURE_SIZE);
    if (!picture)
        return;
    ((ConstructPictureFunction)CONSTRUCT_PICTURE_ADDRESS)(picture);

    // The area comes first, with the size left to the image; the image setter then fills in
    // that size.
    void **vtable = read_pointer(picture, 0);
    SetWidgetAreaFunction set_area = (SetWidgetAreaFunction)vtable[WIDGET_SET_AREA_SLOT];
    int x = find_menu_position(PLANET_CENTER_X - LOGO_WIDTH / 2, MENU_ORIGIN_X);
    int y = find_menu_position(LOGO_TOP, MENU_ORIGIN_Y);
    set_area(picture, x, y, SIZE_FROM_IMAGE, SIZE_FROM_IMAGE);
    ((SetPictureImageFunction)SET_PICTURE_IMAGE_ADDRESS)(picture, LOGO_FILE_NAME, false, false);
    ((AddDialogWidgetFunction)ADD_DIALOG_WIDGET_ADDRESS)(dialog, picture);
    logo_picture = picture;
}


// `is_logo_picture` tells whether `picture` is the logo that `add_logo` built last.
static bool is_logo_picture(const void *picture) {
    // The game frees the logo with its page, and could later build another picture at the same
    // address. The pointer alone would then match that picture; the logo size tells them apart.
    bool is_logo_size = read_int(picture, WIDGET_WIDTH) == LOGO_WIDTH
                        && read_int(picture, WIDGET_HEIGHT) == LOGO_HEIGHT;
    return picture == logo_picture && is_logo_size;
}


// `is_page_fading_out` tells whether the menu manager is fading out a page.
static bool is_page_fading_out(void) {
    const void *manager = read_pointer((const void *)MENU_MANAGER_POINTER_ADDRESS, 0);
    return manager && read_byte(manager, MANAGER_IS_FADING_OUT);
}


// `hook_picture_draw` draws the logo opaque while its page fades out, and every other picture
// unchanged. A 3D movie cannot fade, and `hook_movie_widget_draw` shows the planet at full
// strength until the page alpha reaches 0; a fading logo would disappear before the planet.
static void THISCALL hook_picture_draw(void *picture) {
    float alpha = read_float(picture, WIDGET_ALPHA);
    bool is_kept_opaque = alpha > 0 && is_page_fading_out() && is_logo_picture(picture);
    if (!is_kept_opaque) {
        original_picture_draw(picture);
        return;
    }

    // The page fade alpha comes back after the draw, and the other widget users see only it.
    // TODO: confirm which game code would read a changed alpha.
    write_float(picture, WIDGET_ALPHA, OPAQUE_ALPHA);
    original_picture_draw(picture);
    write_float(picture, WIDGET_ALPHA, alpha);
}


// `hook_dialog_parse` runs the dialog parser, then adds the logo when the page is the start page.
// mod_options.c may first replace the page name, as for the Reset command of the Mod page, and
// then adds the "second drop" tab to the options pages and the settings to the Mod page.
static void hook_dialog_parse(const char *name, void *dialog) {
    const char *page_name = start_options_page_parse(name);
    original_dialog_parse(page_name, dialog);
    if (!page_name || !dialog)
        return;
    if (!_stricmp(page_name, START_PAGE_NAME))
        add_logo(dialog);
    finish_options_page_parse(page_name, dialog);
}


// `hook_version_text_setup` runs the version line handler with `is_version_text_setup` set.
static void hook_version_text_setup(void *text_widget) {
    is_version_text_setup = true;
    original_version_text_setup(text_widget);
    is_version_text_setup = false;
}


// `hook_set_text` appends the mod version to the text that the version line handler sets, and
// passes every other text unchanged.
static void THISCALL hook_set_text(void *text_widget, const char *text) {
    if (!is_version_text_setup || !text) {
        original_set_text(text_widget, text);
        return;
    }
    char version_text[VERSION_TEXT_SIZE];
    snprintf(version_text, sizeof version_text, "%s - Second Drop v%s", text, RELEASE_VERSION);
    original_set_text(text_widget, version_text);
}


// `contains_text` tells whether `text` contains `part`, ignoring letter case.
static bool contains_text(const char *text, const char *part) {
    size_t part_length = strlen(part);
    for (; *text; text++) {
        if (!_strnicmp(text, part, part_length))
            return true;
    }
    return false;
}


// `find_menu_seconds_field` returns the time field at `settings_offset` in the video settings
// when the movie file `movie_file` runs on the menu movie clock, or NULL when it keeps the game
// speed. Every 3D movie of the menu pages gets the clock, except the camera flight.
static double *find_menu_seconds_field(const char *movie_file, int settings_offset) {
    // The menu pages are those shown while no in-game interface exists (`CL_Session::Init`
    // builds it). Squads already run during the briefing pages.
    bool is_menu_movie = !has_ingame_interface();

    // `mngm_main.cut` (solo and multiplayer menus) flies the camera along paths of 15 to 35
    // seconds; slowed, it would look almost still. The planet (`Krig7b.cut`) and the stars
    // (`mngm_login.cut`) of the start page turn a model, and they get the clock.
    bool is_camera_flight = movie_file && contains_text(movie_file, CAMERA_FLIGHT_MOVIE);
    void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    if (!is_menu_movie || is_camera_flight || !settings)
        return NULL;
    return get_field_address(settings, settings_offset);
}


// `enter_menu_clock` writes the menu movie clock into the game time field `game_seconds`, and
// returns the game time for the caller to write back after the movie call. The clock advances by
// each change of the game time, times `MENU_MOVIE_SPEED`.
static double enter_menu_clock(double *game_seconds) {
    double real_game_seconds = *game_seconds;
    if (!is_menu_clock_started) {
        menu_movie_seconds = real_game_seconds;
        is_menu_clock_started = true;
    } else if (real_game_seconds > last_game_seconds) {
        // Several movies update each frame (two on the start page). Advancing in each update
        // would multiply the clock speed by the number of movies.
        menu_movie_seconds += (real_game_seconds - last_game_seconds) * MENU_MOVIE_SPEED;
    }
    last_game_seconds = real_game_seconds;
    *game_seconds = menu_movie_seconds;
    return real_game_seconds;
}


// `hook_movie_update` runs the update of a menu movie with the menu movie clock and a frame time
// slowed by `MENU_MOVIE_SPEED`. The frame time advances the movie time, which times the events
// of the `.cut` file.
static void THISCALL hook_movie_update(void *movie) {
    const char *movie_file = read_pointer(movie, MOVIE_FILE_NAME);
    double *game_seconds = find_menu_seconds_field(movie_file, SETTINGS_GAME_SECONDS);
    double *frame_seconds = find_menu_seconds_field(movie_file, SETTINGS_FRAME_SECONDS);
    if (!game_seconds || !frame_seconds) {
        original_movie_update(movie);
        return;
    }

    // Both times come back after the update; otherwise, the rest of the frame could run at the
    // slower speed.
    double game_frame_seconds = *frame_seconds;
    double real_game_seconds = enter_menu_clock(game_seconds);
    *frame_seconds = game_frame_seconds * MENU_MOVIE_SPEED;
    original_movie_update(movie);
    *frame_seconds = game_frame_seconds;
    *game_seconds = real_game_seconds;
}


// `hook_movie_draw` draws a menu movie with the menu movie clock in place of the game time.
static void THISCALL hook_movie_draw(void *movie) {
    const char *movie_file = read_pointer(movie, MOVIE_FILE_NAME);
    double *game_seconds = find_menu_seconds_field(movie_file, SETTINGS_GAME_SECONDS);
    if (!game_seconds) {
        original_movie_draw(movie);
        return;
    }
    double real_game_seconds = enter_menu_clock(game_seconds);
    original_movie_draw(movie);
    *game_seconds = real_game_seconds;
}


// `hook_movie_widget_draw` replaces the movie widget draw (slot 2 of vtable 0x611b58), which
// draws the movie only while the widget alpha is above 0.5. A 3D movie cannot fade, and the
// planet would appear halfway through the start page fade-in; it now shows above alpha 0.
static void THISCALL hook_movie_widget_draw(void *widget) {
    void *movie = read_pointer(widget, MOVIE_WIDGET_PLAYER);
    if (movie && read_float(widget, WIDGET_ALPHA) > 0)
        ((MovieDrawFunction)MOVIE_DRAW_ADDRESS)(movie);
}


// `hook_movie_load` loads a menu movie with the menu movie clock in place of the game time, which
// sets the start times of its models. It tests the `file_name` argument, since the load sets
// the file name in the player.
static uint8_t THISCALL hook_movie_load(void *movie, const char *file_name,
                                        uint32_t second_argument, uint32_t third_argument) {
    double *game_seconds = find_menu_seconds_field(file_name, SETTINGS_GAME_SECONDS);
    if (!game_seconds)
        return original_movie_load(movie, file_name, second_argument, third_argument);
    double real_game_seconds = enter_menu_clock(game_seconds);
    uint8_t result = original_movie_load(movie, file_name, second_argument, third_argument);
    *game_seconds = real_game_seconds;
    return result;
}


// `install_title_screen_hooks` installs the movie, dialog parser, picture draw, and version line
// hooks, and logs each failed hook with the change that it loses.
void install_title_screen_hooks(InstallHookFunction install_hook) {
    original_movie_update = install_hook(MOVIE_UPDATE_ADDRESS, MOVIE_UPDATE_STOLEN_BYTES,
                                         (const void *)hook_movie_update);
    if (!original_movie_update)
        write_log("hook of the movie update failed: the menu movie keeps the game speed");
    original_movie_draw = install_hook(MOVIE_DRAW_ADDRESS, MOVIE_DRAW_STOLEN_BYTES,
                                       (const void *)hook_movie_draw);
    if (!original_movie_draw)
        write_log("hook of the movie draw failed: the menu movie models keep the game speed");
    original_movie_load = install_hook(MOVIE_LOAD_ADDRESS, MOVIE_LOAD_STOLEN_BYTES,
                                       (const void *)hook_movie_load);
    if (!original_movie_load)
        write_log("hook of the movie load failed: the menu movie models keep the game speed");
    if (!install_hook(MOVIE_WIDGET_DRAW_ADDRESS, MOVIE_WIDGET_DRAW_STOLEN_BYTES,
                      (const void *)hook_movie_widget_draw))
        write_log("hook of the movie widget draw failed: the planet shows halfway through the "
                  "page fade-in");

    original_dialog_parse = install_hook(DIALOG_PARSE_ADDRESS, DIALOG_PARSE_STOLEN_BYTES,
                                         (const void *)hook_dialog_parse);
    if (!original_dialog_parse)
        write_log("hook of the dialog parser failed: no Second Drop logo on the title screen");
    original_picture_draw = install_hook(PICTURE_DRAW_ADDRESS, PICTURE_DRAW_STOLEN_BYTES,
                                         (const void *)hook_picture_draw);
    if (!original_picture_draw)
        write_log("hook of the picture draw failed: the logo fades out before the planet");

    // The version line handler sets its text only through the text setter. The setter hook
    // changes a text only while that handler runs; otherwise, it would also change the texts that
    // other callers set.
    original_set_text = install_hook(SET_TEXT_ADDRESS, SET_TEXT_STOLEN_BYTES,
                                     (const void *)hook_set_text);
    if (!original_set_text) {
        write_log("hook of the text setter failed: no mod version on the title screen");
        return;
    }
    original_version_text_setup = install_hook(VERSION_TEXT_SETUP_ADDRESS,
                                               VERSION_TEXT_SETUP_STOLEN_BYTES,
                                               (const void *)hook_version_text_setup);
    if (!original_version_text_setup)
        write_log("hook of the version line failed: no mod version on the title screen");
}
