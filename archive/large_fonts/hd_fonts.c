// Large fonts: while the interface is scaled, the game text is drawn from font images 4 times
// larger than the game ones. tools/mod/make_hd_fonts.py draws these images in Orbitron
// SemiBold. The letters then stay sharp at the larger size. This change has no ini setting.
// docs/game/drawing.md, section "Fonts", describes the font load and the 2D image draw.
//
// Addresses are code and data addresses in gc.exe, and the other numbers below are byte offsets
// in game objects. Each `*_STOLEN_BYTES` count is the length of the whole instructions that the
// hook overwrites at its address.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "game_entity.h"
#include "game_object.h"

// `VSpace2D::LoadV2D_Font` (cdecl: file name, returns the font), the 2D image draw (renderer slot
// 40, thiscall: item), and the texture loader (cdecl: game string pointer, five flags).
#define LOAD_FONT_ADDRESS 0x431ac0
#define LOAD_FONT_STOLEN_BYTES 7
#define DRAW_IMAGE_ADDRESS 0x434ab0
#define DRAW_IMAGE_STOLEN_BYTES 8
#define LOAD_TEXTURE_ADDRESS 0x42b8b0

// The video settings hold the texel offset that the draw adds to the source coordinates (float).
// The font holds its 2D image at `+0`, and the image holds its texture at `+0x10`, like the 2D
// image item at `+0`. The texture holds its width and height (int) at `+0x10` and `+0x14`.
#define SETTINGS_POINTER_ADDRESS 0x6a8094
#define SETTINGS_TEXEL_OFFSET 0x7ec
#define FONT_IMAGE 0x0
#define IMAGE_TEXTURE 0x10
#define ITEM_TEXTURE 0x0
#define TEXTURE_WIDTH 0x10
#define TEXTURE_HEIGHT 0x14

// The large image of `gfx/font/font_mui.tga` is `gfx/font/gcmod_hd_font_mui.tga`.
#define HD_PREFIX "gcmod_hd_"
#define HD_FACTOR 4                           // size ratio set in tools/mod/make_hd_fonts.py
#define MAX_HD_FONTS 32                       // more than the game fonts
#define FONT_PATH_SIZE 260                    // the Windows path limit (`MAX_PATH`)
#define DIGIT_PREFIX "gcmod_digits_"
#define MAX_DIGIT_FONTS 8

typedef void *(*LoadFontFunction)(const char *file_name);
typedef void(THISCALL *DrawImageFunction)(void *renderer, void *item);
typedef void *(*LoadTextureFunction)(const GameString *file_name, uint32_t first_flag,
                                     uint32_t second_flag, uint32_t third_flag,
                                     uint32_t fourth_flag, uint32_t fifth_flag);

// A game font texture and its large copy.
typedef struct {
    const void *game_texture;
    void *hd_texture;
} HdFont;

typedef struct {
    const void *font;
    void *digit_font;
} DigitFont;

static LoadFontFunction original_load_font;
static DrawImageFunction original_draw_image;
static HdFont hd_fonts[MAX_HD_FONTS];         // fonts with a large image, in load order
static int hd_font_count;
static DigitFont digit_fonts[MAX_DIGIT_FONTS];
static int digit_font_count;


// `find_hd_texture` returns the large texture paired with `game_texture`, or NULL.
static void *find_hd_texture(const void *game_texture) {
    for (int font_index = 0; font_index < hd_font_count; font_index++) {
        if (hd_fonts[font_index].game_texture == game_texture)
            return hd_fonts[font_index].hd_texture;
    }
    return NULL;
}


// `make_hd_file_name` writes the large image name of the font file `file_name` into `hd_name`:
// the same folder, with `HD_PREFIX` before the file name. It returns false when the name would
// not fit in `hd_name_size` bytes.
// STALE: `make_prefixed_name` now takes the prefix, for the large images and the digit fonts.
static size_t find_folder_length(const char *file_name) {
    const char *slash = strrchr(file_name, '/');
    const char *backslash = strrchr(file_name, '\\');
    const char *separator = slash > backslash ? slash : backslash;
    return separator ? (size_t)(separator - file_name + 1) : 0;
}


static bool make_prefixed_name(const char *file_name, const char *prefix, char *name,
                               size_t name_size) {
    size_t folder_length = find_folder_length(file_name);
    int length = snprintf(name, name_size, "%.*s%s%s", (int)folder_length, file_name, prefix,
                          &file_name[folder_length]);
    return length > 0 && (size_t)length < name_size;
}


// `add_hd_font` loads the large image next to the font file `file_name`, when that file exists,
// and pairs it with the texture of `font`. A font without a large image keeps the game one, and
// so does a font whose large image has the wrong size.
static void add_hd_font(const void *font, const char *file_name) {
    // The name is relative to the game working folder (data/), where loose files are used before
    // the archives.
    char hd_name[FONT_PATH_SIZE];
    if (hd_font_count == MAX_HD_FONTS ||
        !make_prefixed_name(file_name, HD_PREFIX, hd_name, sizeof hd_name))
        return;
    if (GetFileAttributesA(hd_name) == INVALID_FILE_ATTRIBUTES)
        return;
    const void *image = read_pointer(font, FONT_IMAGE);
    const void *game_texture = image ? read_pointer(image, IMAGE_TEXTURE) : NULL;
    if (!game_texture || find_hd_texture(game_texture))
        return;

    // The texture loader gets the same flags as in the font load. It takes the name by pointer
    // and leaves the string to the caller.
    GameString name;
    make_game_string(&name, hd_name);
    void *hd_texture = ((LoadTextureFunction)LOAD_TEXTURE_ADDRESS)(&name, 1, 0, 0, 1, 0);
    free_game_string(&name);
    if (!hd_texture) {
        write_log("large fonts: %s did not load", hd_name);
        return;
    }

    // `hook_draw_image` keeps the glyph boxes of the game image, which match the large image only
    // when it is exactly `HD_FACTOR` times as wide and as high.
    bool is_width_matching = read_int(hd_texture, TEXTURE_WIDTH) ==
                             HD_FACTOR * read_int(game_texture, TEXTURE_WIDTH);
    bool is_height_matching = read_int(hd_texture, TEXTURE_HEIGHT) ==
                              HD_FACTOR * read_int(game_texture, TEXTURE_HEIGHT);
    if (!is_width_matching || !is_height_matching) {
        write_log("large fonts: %s is not 4 times the size of %s", hd_name, file_name);
        return;
    }
    hd_fonts[hd_font_count] = (HdFont){
        .game_texture = game_texture,
        .hd_texture = hd_texture,
    };
    hd_font_count++;
    write_log("large fonts: %s for %s", hd_name, file_name);
}


static void *hook_load_font(const char *file_name);


// WHY: the option sliders draw their numbers with the menu font, whose digits have the capital
// height; the user asked for the small capital height of the labels. tools/mod/make_hd_fonts.py
// makes a font of such digits next to each menu font, `gcmod_digits_<name>`.
static void add_digit_font(const void *font, const char *file_name) {
    char digit_name[FONT_PATH_SIZE];
    const char *base_name = &file_name[find_folder_length(file_name)];
    bool is_digit_font = !_strnicmp(base_name, DIGIT_PREFIX, strlen(DIGIT_PREFIX));
    if (digit_font_count == MAX_DIGIT_FONTS || is_digit_font ||
        !make_prefixed_name(file_name, DIGIT_PREFIX, digit_name, sizeof digit_name))
        return;
    if (GetFileAttributesA(digit_name) == INVALID_FILE_ATTRIBUTES)
        return;
    void *digit_font = hook_load_font(digit_name);
    if (!digit_font)
        return;
    digit_fonts[digit_font_count] = (DigitFont){
        .font = font,
        .digit_font = digit_font,
    };
    digit_font_count++;
    write_log("small digits: %s for %s", digit_name, file_name);
}


void *find_digit_font(const void *font) {
    for (int font_index = 0; font_index < digit_font_count; font_index++) {
        if (digit_fonts[font_index].font == font)
            return digit_fonts[font_index].digit_font;
    }
    return NULL;
}


// STALE: it also loads the small digit font that goes with the font.
// `hook_load_font` runs the game font load, then adds the large image of the font.
static void *hook_load_font(const char *file_name) {
    void *font = original_load_font(file_name);
    if (font && file_name) {
        add_hd_font(font, file_name);
        add_digit_font(font, file_name);
    }
    return font;
}


// `hook_draw_image` draws the 2D image items of a game font from its large image. The game draw
// divides the source coordinates by the texture size fields; with the game sizes written into
// the large texture for the call, the same coordinates sample the glyphs at 4 times the detail.
static void THISCALL hook_draw_image(void *renderer, void *item) {
    // At interface scale 1, the draw would shrink the large glyphs 4 times and lose letter
    // pixels. The original texture mode (F11) shows the game fonts for comparison.
    void *game_texture = read_pointer(item, ITEM_TEXTURE);
    void *hd_texture = game_texture ? find_hd_texture(game_texture) : NULL;
    void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    bool is_font_item = hd_texture && settings;
    bool is_scaled_view = is_interface_scaled() && !is_original_texture_mode();
    if (!is_font_item || !is_scaled_view) {
        original_draw_image(renderer, item);
        return;
    }

    // The texel offset in the settings is in game texels, and the large texture needs a
    // quarter of it.
    int hd_width = read_int(hd_texture, TEXTURE_WIDTH);
    int hd_height = read_int(hd_texture, TEXTURE_HEIGHT);
    float game_texel_offset = read_float(settings, SETTINGS_TEXEL_OFFSET);
    write_int(hd_texture, TEXTURE_WIDTH, read_int(game_texture, TEXTURE_WIDTH));
    write_int(hd_texture, TEXTURE_HEIGHT, read_int(game_texture, TEXTURE_HEIGHT));
    write_float(settings, SETTINGS_TEXEL_OFFSET, game_texel_offset / HD_FACTOR);
    write_pointer(item, ITEM_TEXTURE, hd_texture);
    original_draw_image(renderer, item);

    // All fields come back after the draw; otherwise, the game 2D item list and the large texture
    // would keep the changed values.
    write_pointer(item, ITEM_TEXTURE, game_texture);
    write_float(settings, SETTINGS_TEXEL_OFFSET, game_texel_offset);
    write_int(hd_texture, TEXTURE_WIDTH, hd_width);
    write_int(hd_texture, TEXTURE_HEIGHT, hd_height);
}


// `install_hd_font_hooks` installs the draw hook, then the font load hook; without the draw
// hook, the large images would load but never show. The game loads its fonts once at start;
// after a core reload during play, the large fonts show only from the next game start.
void install_hd_font_hooks(InstallHookFunction install_hook) {
    original_draw_image = install_hook(DRAW_IMAGE_ADDRESS, DRAW_IMAGE_STOLEN_BYTES,
                                       (const void *)hook_draw_image);
    if (!original_draw_image) {
        write_log("hook of the 2D image draw failed: no large fonts");
        return;
    }
    original_load_font = install_hook(LOAD_FONT_ADDRESS, LOAD_FONT_STOLEN_BYTES,
                                      (const void *)hook_load_font);
    if (!original_load_font)
        write_log("hook of the font load failed: no large fonts");
}
