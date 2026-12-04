// Large fonts: while the interface is scaled, the game text is drawn from font images 4 times
// larger than the game ones. tools/mod/make_hd_font.py makes these images from upscaled copies
// of the game fonts. The letters then stay sharp at the larger size. This change has no setting.
// docs/game/drawing.md, sections "Fonts" and "Interface layout and 2D drawing", describes the
// font load and the 2D image draw.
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
#include "../fog/fog_of_war.h"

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

// The large image of `gfx/font/font_mui.tga` is `gfx/font/gcsd_hd_font_mui.tga`.
#define HD_PREFIX "gcsd_hd_"
#define HD_FACTOR 4                           // size ratio set in tools/mod/make_hd_font.py
#define MAX_HD_FONTS 16                       // more than the game font file names
#define FONT_PATH_SIZE 260                    // the Windows path limit (`MAX_PATH`)

typedef void *(*LoadFontFunction)(const char *file_name);
typedef void(THISCALL *DrawImageFunction)(void *renderer, void *item);
typedef void *(*LoadTextureFunction)(const GameString *file_name, uint32_t first_flag,
                                     uint32_t second_flag, uint32_t third_flag,
                                     uint32_t fourth_flag, uint32_t fifth_flag);

// A game font file, its large texture, and the game texture of the last load, or NULL when that
// load got no usable large image.
typedef struct {
    char file_name[FONT_PATH_SIZE];
    const void *game_texture;
    void *hd_texture;
} HdFont;

static LoadFontFunction original_load_font;
static DrawImageFunction original_draw_image;
static HdFont hd_fonts[MAX_HD_FONTS];         // one per font base file name, in first load order
static int hd_font_count;


// `find_hd_texture` returns the large texture paired with `game_texture`, or NULL.
static void *find_hd_texture(const void *game_texture) {
    for (int font_index = 0; font_index < hd_font_count; font_index++) {
        if (hd_fonts[font_index].game_texture == game_texture)
            return hd_fonts[font_index].hd_texture;
    }
    return NULL;
}


// `find_folder_length` returns the length of the folder part of `file_name`, up to and with its
// last slash or backslash, or 0 when `file_name` has no folder.
static size_t find_folder_length(const char *file_name) {
    const char *slash = strrchr(file_name, '/');
    const char *backslash = strrchr(file_name, '\\');
    const char *separator = slash > backslash ? slash : backslash;
    return separator ? (size_t)(separator - file_name + 1) : 0;
}


// `make_hd_file_name` writes the large image name of the font file `file_name` into `hd_name`:
// the same folder, with `HD_PREFIX` before the file name. It returns false when the name would
// not fit in `hd_name_size` bytes.
static bool make_hd_file_name(const char *file_name, char *hd_name, size_t hd_name_size) {
    size_t folder_length = find_folder_length(file_name);
    int length = snprintf(hd_name, hd_name_size, "%.*s%s%s", (int)folder_length, file_name,
                          HD_PREFIX, &file_name[folder_length]);
    return length > 0 && (size_t)length < hd_name_size;
}


// `find_named_entry` returns the entry with the base file name of `file_name`, in any letter case
// and folder, or NULL.
static HdFont *find_named_entry(const char *file_name) {
    // The in-game interface loads its font again at each mission start, from the folder of the
    // player faction. An entry per path would keep the texture of an earlier mission, and a later
    // texture at the same address would then be drawn from the wrong large image.
    const char *base_name = &file_name[find_folder_length(file_name)];
    for (int font_index = 0; font_index < hd_font_count; font_index++) {
        const char *entry_name = hd_fonts[font_index].file_name;
        if (!_stricmp(&entry_name[find_folder_length(entry_name)], base_name))
            return &hd_fonts[font_index];
    }
    return NULL;
}


// `find_font_entry` returns the entry that `find_named_entry` finds for `file_name`, or a new
// entry. It returns NULL when all `MAX_HD_FONTS` entries are taken.
static HdFont *find_font_entry(const char *file_name) {
    HdFont *entry = find_named_entry(file_name);
    if (entry)
        return entry;
    if (hd_font_count == MAX_HD_FONTS)
        return NULL;
    hd_font_count++;
    return &hd_fonts[hd_font_count - 1];
}


// `is_hd_size_matching` returns whether `hd_texture` is exactly `HD_FACTOR` times as wide and as
// high as `game_texture`. Only then do the glyph boxes of the game image, which
// `hook_draw_image` keeps, match the large image.
static bool is_hd_size_matching(const void *hd_texture, const void *game_texture) {
    bool is_width_matching = read_int(hd_texture, TEXTURE_WIDTH) ==
                             HD_FACTOR * read_int(game_texture, TEXTURE_WIDTH);
    bool is_height_matching = read_int(hd_texture, TEXTURE_HEIGHT) ==
                              HD_FACTOR * read_int(game_texture, TEXTURE_HEIGHT);
    return is_width_matching && is_height_matching;
}


// `add_hd_font` loads the large image next to the font file `file_name`, when that file exists,
// and pairs it with the texture of `font`. A font without a large image keeps the game one, and
// so does a font whose large image has the wrong size.
static void add_hd_font(const void *font, const char *file_name) {
    // The name is relative to the game working folder (data/), where loose files are used before
    // the archives. A font file name too long for `HdFont` gets no large image.
    char hd_name[FONT_PATH_SIZE];
    if (strlen(file_name) >= FONT_PATH_SIZE ||
        !make_hd_file_name(file_name, hd_name, sizeof hd_name))
        return;

    // The pairing of an earlier load of this font ends here. When this load gets no usable large
    // image, the earlier game texture, or a later texture at its address, would otherwise still
    // be drawn from the earlier large image.
    HdFont *earlier_entry = find_named_entry(file_name);
    if (earlier_entry)
        earlier_entry->game_texture = NULL;
    if (GetFileAttributesA(hd_name) == INVALID_FILE_ATTRIBUTES)
        return;
    const void *image = read_pointer(font, FONT_IMAGE);
    const void *game_texture = image ? read_pointer(image, IMAGE_TEXTURE) : NULL;
    if (!game_texture)
        return;

    // The texture loader gets the same flags as in the font load. It takes the name by pointer
    // and leaves the string to the caller.
    GameString name;
    make_game_string(&name, hd_name);
    void *hd_texture = ((LoadTextureFunction)LOAD_TEXTURE_ADDRESS)(&name, 1, 0, 0, 1, 0);
    free_game_string(&name);
    if (!hd_texture) {
        write_log("large font: %s did not load", hd_name);
        return;
    }
    if (!is_hd_size_matching(hd_texture, game_texture)) {
        write_log("large font: %s is not %d times the size of %s", hd_name, HD_FACTOR, file_name);
        return;
    }

    HdFont *entry = find_font_entry(file_name);
    if (!entry)
        return;
    snprintf(entry->file_name, sizeof entry->file_name, "%s", file_name);
    entry->game_texture = game_texture;
    entry->hd_texture = hd_texture;
    write_log("large font: %s for %s", hd_name, file_name);
}


// `hook_load_font` runs the game font load, then adds the large image of the font.
static void *hook_load_font(const char *file_name) {
    void *font = original_load_font(file_name);
    if (font && file_name)
        add_hd_font(font, file_name);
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
        // The minimap (fog_minimap.c) draws its queued map image opaque and lays the fog of war
        // cover over it, and this hook offers it each drawn image before and after the draw. A
        // second hook on this draw would copy the jump of this hook into its trampoline.
        begin_minimap_image_draw(item);
        original_draw_image(renderer, item);
        cover_minimap_after_image(item);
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
    cover_minimap_after_image(item);
}


// `install_hd_font_hooks` installs the draw hook, then the font load hook; without the draw
// hook, the large images would load but never show. After a core reload, the menu fonts show
// large only from the next game start, and the in-game font from the next mission start.
void install_hd_font_hooks(InstallHookFunction install_hook) {
    original_draw_image = install_hook(DRAW_IMAGE_ADDRESS, DRAW_IMAGE_STOLEN_BYTES,
                                       (const void *)hook_draw_image);
    if (!original_draw_image) {
        write_log("hook of the 2D image draw failed: no large font");
        return;
    }
    original_load_font = install_hook(LOAD_FONT_ADDRESS, LOAD_FONT_STOLEN_BYTES,
                                      (const void *)hook_load_font);
    if (!original_load_font)
        write_log("hook of the font load failed: no large font");
}
