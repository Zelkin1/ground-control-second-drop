#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "game_object.h"
#include "../scene_view.h"
#include "fog_of_war.h"

// Fog of war on the minimap: while the `fog_of_war` setting is on, a grid of black quads darkens
// the minimap like the ground. Each grid corner takes the alpha 1 minus the minimap light
// (`find_cloudless_fog_light`, fog_of_war.c). This shade pass is then black over unexplored
// ground, dims ground that no unit sees, and is soft at the edges. A second grid of gray quads,
// the brightening pass, then brightens the seen ground. The cover is drawn right after the map
// image; the unit dots and the markers are drawn later and stay visible on top of it.
//
// The minimap draw (vtable slot 6, 0x4c92f0, thiscall: minimap; `ret`) draws only the map image
// of the minimap state (the image at `+4` for the small map, and at `+0x11c` for the large one),
// at the widget position (`+8`, `+0xc`, ints). Its first instructions,
// `mov eax, [ecx+0x40]; mov edx, [ecx+8]`, are 6 bytes long.
// The minimap shows a square of the map: the corner of smallest x and y at `+0x24`, `+0x28`, and
// the side at `+0x2c` (floats, meters). The state at `+0x40` is 0 for the small map and 1 for
// the large one (docs/game/interface.md, section "Minimap").
#define DRAW_MINIMAP_ADDRESS 0x4c92f0
#define DRAW_MINIMAP_STOLEN_BYTES 6
#define MINIMAP_SMALL_IMAGE 4
#define MINIMAP_LARGE_IMAGE 0x11c
#define SMALL_MINIMAP_STATE 0
#define MINIMAP_X 8
#define MINIMAP_Y 0xc
#define MINIMAP_LEFT 0x24
#define MINIMAP_BOTTOM 0x28
#define MINIMAP_SIDE 0x2c
#define MINIMAP_STATE 0x40

// Table of the map square sizes in pixels, filled by 0x4c8820, 8 bytes for each minimap state:
// the width and the height (floats: 128 for the small map, 352 for the large one). The pixel to
// map conversion (0x4c9b90) reads it; the pixel rows go down the screen while the map y rises.
#define MINIMAP_SIZES_ADDRESS 0x6eb028
#define MINIMAP_SIZE_BYTES 8
#define SIZE_WIDTH 0
#define SIZE_HEIGHT 4

// The 2D image draw (0x431780) passes the map image to the queue function (0x44ccf0). An image
// whose byte `+0x1c` is set is copied to the screen at once (renderer slot 36, 0x434870). Any
// other image, such as the large map image, becomes a 2D item of the first layer: renderer slot
// 35 (0x434630) draws these items at the end of the frame, each with slot 40 (0x434ab0,
// thiscall: renderer, item; `ret 4`), and the item holds its texture at `+0`
// (docs/game/drawing.md).
// A cover drawn in the minimap draw would lie under such a queued image; it is drawn after the
// slot 40 call for the item instead. The slot 40 hook belongs to hd_fonts.c, which calls
// `begin_minimap_image_draw` before the item draw and `cover_minimap_after_image` after it: a
// second hook on that address would copy the jump of the first hook into its trampoline and crash
// the game.
#define IMAGE_TEXTURE 0x10
#define IMAGE_IS_COPIED_AT_ONCE 0x1c
#define ITEM_TEXTURE 0

#define MAX_QUADS 1024                        // quads per draw call; more take several calls
#define QUAD_VERTICES 6                       // two triangles of a triangle list

// The cover grid splits the minimap into squares of `GRID_STEP_PIXELS`, and the vertex colors
// blend across each square. Squares of 4 pixels keep the large map to 88 x 88 squares.
// `MAX_GRID_VERTICES` holds one row of grid corners on the widest map square: the map squares
// are 128 and 352 pixels wide (`MINIMAP_SIZES_ADDRESS`).
#define GRID_STEP_PIXELS 4
#define LARGE_MINIMAP_PIXELS 352
#define MAX_GRID_VERTICES (LARGE_MINIMAP_PIXELS / GRID_STEP_PIXELS + 1)
#define QUAD_CORNERS 4                        // top left, top right, bottom left, bottom right
#define MAX_ALPHA 255                         // alpha byte of an opaque color
#define ALPHA_SHIFT 24                        // `D3DCOLOR` bytes: alpha, red, green, blue
// The brightening pass multiplies the map image colors by 1 + `SEEN_BRIGHTENING` times the share
// of seen ground (blend: quad color times screen color, plus screen color), which keeps their
// hues. Without it, seen ground would be hard to tell from unseen ground on the minimap.
#define SEEN_BRIGHTENING 0.75f
#define MAX_COLOR_BYTE 255                    // color byte of full brightness
#define RED_SHIFT 16                          // bit positions of the `D3DCOLOR` bytes
#define GREEN_SHIFT 8

// Screen-space vertex of the cover, in the layout of `COVER_VERTEX_FORMAT`.
typedef struct {
    float x;                                  // game screen position in pixels
    float y;
    float z;                                  // depth; the depth test always passes
    float rhw;
    D3DCOLOR color;
} CoverVertex;
#define COVER_VERTEX_FORMAT (D3DFVF_XYZRHW | D3DFVF_DIFFUSE)

typedef struct {
    D3DRENDERSTATETYPE state;
    DWORD value;
} CoverRenderState;

typedef struct {
    DWORD stage;
    D3DTEXTURESTAGESTATETYPE type;
    DWORD value;
} CoverStageState;

// Screen rectangle in game screen pixels, with the y axis pointing down the screen.
typedef struct {
    float left;
    float top;
    float right;
    float bottom;
} ScreenBox;

// Map square that a minimap shows, read by `read_minimap_square`.
typedef struct {
    float width;                              // size on the screen in pixels
    float height;
    float screen_left;                        // top left corner in game screen pixels
    float screen_top;
    float map_left;                           // map corner of smallest x and y, in meters
    float map_bottom;
    float map_side;
} MinimapSquare;

typedef void(THISCALL *DrawMinimapFunction)(void *minimap);
// Function that returns the cover color of one pass at the map position (`map_x`, `map_y`).
typedef D3DCOLOR (*CoverColorFunction)(float map_x, float map_y);

// Render and texture stage states of the cover draw, restored after it. The game's texture stays
// bound, and stage 0 ignores it: it takes the color and alpha from the vertices. Unbinding the
// texture with a direct `SetTexture` call would leave the game's record of the bound texture
// wrong (grass_draw.c).
static const CoverRenderState COVER_RENDER_STATES[] = {
    {
        .state = D3DRENDERSTATE_ZWRITEENABLE,
        .value = FALSE,
    },
    {
        .state = D3DRENDERSTATE_ZFUNC,
        .value = D3DCMP_ALWAYS,
    },
    {
        .state = D3DRENDERSTATE_ALPHABLENDENABLE,
        .value = TRUE,
    },
    {
        .state = D3DRENDERSTATE_SRCBLEND,
        .value = D3DBLEND_SRCALPHA,
    },
    {
        .state = D3DRENDERSTATE_DESTBLEND,
        .value = D3DBLEND_INVSRCALPHA,
    },
    {
        .state = D3DRENDERSTATE_SHADEMODE,
        .value = D3DSHADE_GOURAUD,
    },
    {
        .state = D3DRENDERSTATE_ALPHATESTENABLE,
        .value = FALSE,
    },
    {
        .state = D3DRENDERSTATE_FOGENABLE,
        .value = FALSE,
    },
    {
        .state = D3DRENDERSTATE_CULLMODE,
        .value = D3DCULL_NONE,
    },
};
#define COVER_RENDER_STATE_COUNT \
    ((int)(sizeof COVER_RENDER_STATES / sizeof COVER_RENDER_STATES[0]))

static const CoverStageState COVER_STAGE_STATES[] = {
    {
        .stage = 0,
        .type = D3DTSS_COLOROP,
        .value = D3DTOP_SELECTARG1,
    },
    {
        .stage = 0,
        .type = D3DTSS_COLORARG1,
        .value = D3DTA_DIFFUSE,
    },
    {
        .stage = 0,
        .type = D3DTSS_ALPHAOP,
        .value = D3DTOP_SELECTARG1,
    },
    {
        .stage = 0,
        .type = D3DTSS_ALPHAARG1,
        .value = D3DTA_DIFFUSE,
    },
    {
        .stage = 1,
        .type = D3DTSS_COLOROP,
        .value = D3DTOP_DISABLE,
    },
    {
        .stage = 1,
        .type = D3DTSS_ALPHAOP,
        .value = D3DTOP_DISABLE,
    },
};
#define COVER_STAGE_STATE_COUNT ((int)(sizeof COVER_STAGE_STATES / sizeof COVER_STAGE_STATES[0]))

static const ModConfig *minimap_config;
static DrawMinimapFunction original_draw_minimap;
// Stage 0 alpha states of the game, saved while the queued map image is drawn opaque.
static bool is_image_alpha_replaced;
static DWORD saved_alpha_operation;
static DWORD saved_alpha_argument;
static const void *pending_minimap;           // its cover waits for its queued map image, or NULL
static const void *pending_texture;           // texture of that image, found in its 2D item
static CoverVertex cover_vertices[MAX_QUADS * QUAD_VERTICES];  // quads not drawn yet
static int cover_quad_count;


// `flush_cover_quads` draws the cover quads collected in `cover_vertices`, and empties the list.
static void flush_cover_quads(IDirect3DDevice7 *device) {
    if (cover_quad_count == 0)
        return;
    // The draw goes through the `ui_scale` vertex hook (ui_scale.c), which stretches the cover
    // like the game's own 2D draws. The vertices are therefore in game screen pixels.
    device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLELIST, COVER_VERTEX_FORMAT, cover_vertices,
                                  (DWORD)(cover_quad_count * QUAD_VERTICES), 0);
    cover_quad_count = 0;
}


// `add_cover_quad` adds a quad over `box` to the cover list, with the vertex colors
// `corner_colors` in the order of `QUAD_CORNERS`, and draws the list first when it is full.
static void add_cover_quad(IDirect3DDevice7 *device, ScreenBox box,
                           const D3DCOLOR corner_colors[QUAD_CORNERS]) {
    if (cover_quad_count == MAX_QUADS)
        flush_cover_quads(device);
    // Corners of the two triangles: top left, top right, bottom left, then top right, bottom
    // right, bottom left.
    static const bool CORNER_IS_RIGHT[QUAD_VERTICES] = {false, true, false, true, true, false};
    static const bool CORNER_IS_BOTTOM[QUAD_VERTICES] = {false, false, true, false, true, true};
    CoverVertex *quad = &cover_vertices[cover_quad_count * QUAD_VERTICES];
    for (int corner_index = 0; corner_index < QUAD_VERTICES; corner_index++) {
        bool is_right = CORNER_IS_RIGHT[corner_index];
        bool is_bottom = CORNER_IS_BOTTOM[corner_index];
        int color_index = (is_bottom ? 2 : 0) + (is_right ? 1 : 0);
        quad[corner_index] = (CoverVertex){
            .x = is_right ? box.right : box.left,
            .y = is_bottom ? box.bottom : box.top,
            .z = 0,
            .rhw = 1,
            .color = corner_colors[color_index],
        };
    }
    cover_quad_count++;
}


// `find_minimap_size_entry` returns the entry of the minimap state `state` in the game's table of
// map square sizes (`MINIMAP_SIZES_ADDRESS`).
static const void *find_minimap_size_entry(int state) {
    return (const void *)(MINIMAP_SIZES_ADDRESS + state * MINIMAP_SIZE_BYTES);
}


// `read_minimap_square` reads the size and the screen position of the map square that `minimap`
// shows in its current state, and the map square itself.
static MinimapSquare read_minimap_square(const void *minimap) {
    int state = read_int(minimap, MINIMAP_STATE);
    const void *sizes = find_minimap_size_entry(state);
    return (MinimapSquare){
        .width = read_float(sizes, SIZE_WIDTH),
        .height = read_float(sizes, SIZE_HEIGHT),
        .screen_left = (float)read_int(minimap, MINIMAP_X),
        .screen_top = (float)read_int(minimap, MINIMAP_Y),
        .map_left = read_float(minimap, MINIMAP_LEFT),
        .map_bottom = read_float(minimap, MINIMAP_BOTTOM),
        .map_side = read_float(minimap, MINIMAP_SIDE),
    };
}


// `find_grid_pixel` returns the pixel distance of grid line `grid_index` from the left or top
// edge of the map square. A side of `length_pixels` that is not a multiple of the grid step would
// end in a narrower square: the last grid line is clamped to the side.
static float find_grid_pixel(int grid_index, float length_pixels) {
    return fminf((float)(grid_index * GRID_STEP_PIXELS), length_pixels);
}


// `make_cover_color` returns the black cover color over ground with the light factor
// `light_factor` (0 dark, 1 fully lit): its alpha is 1 minus the factor, rounded to a byte.
static D3DCOLOR make_cover_color(float light_factor) {
    float alpha = 1 - light_factor;
    return (D3DCOLOR)(alpha * MAX_ALPHA + 0.5f) << ALPHA_SHIFT;
}


// `make_shade_color` returns the black color of the shade pass at the map position (`map_x`,
// `map_y`), with the alpha 1 minus the minimap light there.
static D3DCOLOR make_shade_color(float map_x, float map_y) {
    return make_cover_color(find_cloudless_fog_light(map_x, map_y));
}


// `make_brightening_color` returns the gray of the brightening pass at the map position (`map_x`,
// `map_y`). It grows with the share of seen ground there, and is black on unseen ground.
static D3DCOLOR make_brightening_color(float map_x, float map_y) {
    float share = find_fog_seen_share(map_x, map_y) * SEEN_BRIGHTENING;
    D3DCOLOR level = (D3DCOLOR)(share * MAX_COLOR_BYTE + 0.5f);
    return (level << RED_SHIFT) | (level << GREEN_SHIFT) | level;
}


// `find_row_colors` fills `colors` with the cover colors of the first `vertex_count` grid corners
// on grid line `grid_row`, as `make_color` returns them for the shade or the brightening pass.
static void find_row_colors(const MinimapSquare *square, int grid_row, int vertex_count,
                            CoverColorFunction make_color, D3DCOLOR colors[MAX_GRID_VERTICES]) {
    // The top pixel row shows the largest map y.
    float pixel_y = find_grid_pixel(grid_row, square->height);
    float map_y = square->map_bottom + (1 - pixel_y / square->height) * square->map_side;
    for (int grid_column = 0; grid_column < vertex_count; grid_column++) {
        float pixel_x = find_grid_pixel(grid_column, square->width);
        float map_x = square->map_left + pixel_x / square->width * square->map_side;
        colors[grid_column] = make_color(map_x, map_y);
    }
}


// `add_fog_quads` adds one cover quad to the cover list for each grid square of `minimap`, with
// the corner colors from `make_color`. A black corner leaves the screen unchanged in either pass,
// and squares that are black at all four corners are left out.
static void add_fog_quads(IDirect3DDevice7 *device, const void *minimap,
                          CoverColorFunction make_color) {
    MinimapSquare square = read_minimap_square(minimap);
    int column_count = (int)ceilf(square.width / GRID_STEP_PIXELS);
    int row_count = (int)ceilf(square.height / GRID_STEP_PIXELS);

    // `row_colors` holds the corner colors of two grid lines, which take turns as the top and the
    // bottom of a square row. Each line is computed once.
    D3DCOLOR row_colors[2][MAX_GRID_VERTICES];
    find_row_colors(&square, 0, column_count + 1, make_color, row_colors[0]);
    for (int grid_row = 0; grid_row < row_count; grid_row++) {
        const D3DCOLOR *top_colors = row_colors[grid_row % 2];
        D3DCOLOR *bottom_colors = row_colors[(grid_row + 1) % 2];
        find_row_colors(&square, grid_row + 1, column_count + 1, make_color, bottom_colors);
        for (int grid_column = 0; grid_column < column_count; grid_column++) {
            D3DCOLOR corner_colors[QUAD_CORNERS] = {
                top_colors[grid_column],
                top_colors[grid_column + 1],
                bottom_colors[grid_column],
                bottom_colors[grid_column + 1],
            };
            bool is_clear = (corner_colors[0] | corner_colors[1] | corner_colors[2] |
                             corner_colors[3]) == 0;
            if (is_clear)
                continue;
            ScreenBox box = {
                .left = square.screen_left + find_grid_pixel(grid_column, square.width),
                .top = square.screen_top + find_grid_pixel(grid_row, square.height),
                .right = square.screen_left + find_grid_pixel(grid_column + 1, square.width),
                .bottom = square.screen_top + find_grid_pixel(grid_row + 1, square.height),
            };
            add_cover_quad(device, box, corner_colors);
        }
    }
}


// `draw_minimap_cover` draws the shade pass and then the brightening pass of the cover over
// `minimap`, blended onto its map image with the device states of the cover draw, and then
// restores the game's states.
static void draw_minimap_cover(const void *minimap) {
    IDirect3DDevice7 *device = find_scene_device();
    if (!device)
        return;

    // The game's states are saved while the cover states are set.
    DWORD saved_render_states[COVER_RENDER_STATE_COUNT];
    DWORD saved_stage_states[COVER_STAGE_STATE_COUNT];
    for (int state_index = 0; state_index < COVER_RENDER_STATE_COUNT; state_index++) {
        const CoverRenderState *setting = &COVER_RENDER_STATES[state_index];
        device->lpVtbl->GetRenderState(device, setting->state, &saved_render_states[state_index]);
        device->lpVtbl->SetRenderState(device, setting->state, setting->value);
    }
    for (int state_index = 0; state_index < COVER_STAGE_STATE_COUNT; state_index++) {
        const CoverStageState *setting = &COVER_STAGE_STATES[state_index];
        device->lpVtbl->GetTextureStageState(device, setting->stage, setting->type,
                                             &saved_stage_states[state_index]);
        device->lpVtbl->SetTextureStageState(device, setting->stage, setting->type,
                                             setting->value);
    }

    // The shade pass blends its black quads by their alpha. The brightening pass multiplies the
    // screen color by 1 plus the quad color (`SEEN_BRIGHTENING`).
    add_fog_quads(device, minimap, make_shade_color);
    flush_cover_quads(device);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_SRCBLEND, D3DBLEND_DESTCOLOR);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
    add_fog_quads(device, minimap, make_brightening_color);
    flush_cover_quads(device);

    // The saved states go back in the reverse order.
    for (int state_index = COVER_STAGE_STATE_COUNT - 1; state_index >= 0; state_index--) {
        const CoverStageState *setting = &COVER_STAGE_STATES[state_index];
        device->lpVtbl->SetTextureStageState(device, setting->stage, setting->type,
                                             saved_stage_states[state_index]);
    }
    for (int state_index = COVER_RENDER_STATE_COUNT - 1; state_index >= 0; state_index--) {
        device->lpVtbl->SetRenderState(device, COVER_RENDER_STATES[state_index].state,
                                       saved_render_states[state_index]);
    }
}


// `hook_draw_minimap` draws the map image of `minimap`, and while the `fog_of_war` setting is on,
// the cover follows the image: at once for an image copied at once, and otherwise after the draw
// of its queued 2D item (`cover_minimap_after_image`).
static void THISCALL hook_draw_minimap(void *minimap) {
    original_draw_minimap(minimap);
    if (!minimap_config->is_fog_of_war_on)
        return;

    // The image of the current minimap state, as in the minimap draw.
    bool is_small = read_int(minimap, MINIMAP_STATE) == SMALL_MINIMAP_STATE;
    const void *image = read_pointer(minimap, is_small ? MINIMAP_SMALL_IMAGE : MINIMAP_LARGE_IMAGE);
    if (!image)
        return;
    if (read_byte(image, IMAGE_IS_COPIED_AT_ONCE)) {
        draw_minimap_cover(minimap);
        return;
    }

    // The 2D item of a queued image holds the image texture, which identifies it.
    pending_minimap = minimap;
    pending_texture = read_pointer(image, IMAGE_TEXTURE);
}


// `is_pending_minimap_item` tells whether the 2D item `item` holds the queued map image of
// `pending_minimap`.
static bool is_pending_minimap_item(const void *item) {
    return pending_minimap && read_pointer(item, ITEM_TEXTURE) == pending_texture;
}


// `begin_minimap_image_draw` makes the queued map image opaque when the 2D item `item` holds it,
// and does nothing for other items. hd_fonts.c calls it before each item draw, and
// `cover_minimap_after_image` restores the alpha states after the draw.
void begin_minimap_image_draw(const void *item) {
    if (!is_pending_minimap_item(item))
        return;
    IDirect3DDevice7 *device = find_scene_device();
    if (!device)
        return;
    // The 2D item draw (0x434630) takes the texture alpha times the vertex alpha (stage 0 alpha
    // operation MODULATE). The minimap texture alpha would show the scene through the map; the
    // item takes the vertex alpha alone instead.
    device->lpVtbl->GetTextureStageState(device, 0, D3DTSS_ALPHAOP, &saved_alpha_operation);
    device->lpVtbl->GetTextureStageState(device, 0, D3DTSS_ALPHAARG2, &saved_alpha_argument);
    device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    is_image_alpha_replaced = true;
}


// `cover_minimap_after_image` restores the alpha states that `begin_minimap_image_draw` changed,
// and draws the cover of the minimap whose map image the 2D item `item` has just drawn. It does
// nothing for other items. hd_fonts.c calls it after each item draw.
void cover_minimap_after_image(const void *item) {
    if (!is_pending_minimap_item(item))
        return;
    IDirect3DDevice7 *device = find_scene_device();
    if (is_image_alpha_replaced && device) {
        device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAOP, saved_alpha_operation);
        device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAARG2, saved_alpha_argument);
    }
    is_image_alpha_replaced = false;
    draw_minimap_cover(pending_minimap);
    pending_minimap = NULL;
}


// `install_fog_minimap_hook` hooks the minimap draw, and keeps `config` for the `fog_of_war`
// setting.
void install_fog_minimap_hook(InstallHookFunction install_hook, const ModConfig *config) {
    minimap_config = config;
    pending_minimap = NULL;
    original_draw_minimap = install_hook(DRAW_MINIMAP_ADDRESS, DRAW_MINIMAP_STOLEN_BYTES,
                                         (const void *)hook_draw_minimap);
    if (!original_draw_minimap)
        write_log("hook of the minimap draw failed: the minimap shows unexplored ground");
}
