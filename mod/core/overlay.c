// overlay.c draws mod text over the game picture, measures the frame rate, and opens device
// contexts on the render buffer for the screenshots. The text is drawn with the bitmap font of
// the game, as 2D items that the game draws at the end of the frame. GDI text on the render
// buffer would cost about 1 ms for each pair of `GetDC` and `ReleaseDC` calls.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "overlay.h"
#include "frame_dc.h"
#include "game_object.h"
#include "gc_drawing.h"
#include "gc_screen.h"
#include "gc_sessions.h"

// Offset of the render buffer pointer in the D3DX context (`CD3duContext`). The render buffer is
// the `IDirectDrawSurface7` of the frame that the context is about to show. The screenshots read
// it from a hook on `CD3duContext::UpdateFrame` (0x4085c4), with GDI on a DC of that surface, as
// the game's `CD3duContext::DrawDebugText` (0x407d4d) does.
#define CONTEXT_RENDER_BUFFER 0x94
// Vtable slots of `GetDC` (offset 0x44) and `ReleaseDC` (offset 0x68) in `IDirectDrawSurface7`,
// in the method order of ddraw.h.
#define SURFACE_GET_DC_SLOT 17
#define SURFACE_RELEASE_DC_SLOT 26
#define HUD_MARGIN_PIXELS 4                  // gap to the top and right frame edges
#define HUD_WIDTH_FRACTION 0.6               // HUD text width, as a fraction of frame width
#define FRAME_RATE_WINDOW_SECONDS 0.5        // shortest frame counting window
#define BADGE_MARGIN_FRACTION 0.06           // badge text inset, as a fraction of box height

// The game functions and data for the 2D items and fonts are described in docs/game/drawing.md
// ("Interface layout and 2D drawing" and "Fonts"). Slot 35 of the D3DX renderer
// (`DRAW_2D_ITEMS_ADDRESS`) draws the queued 2D items at the end of each frame, then empties
// their lists; `QUEUE_IMAGE_ADDRESS` queues one 2D image item.
//
// Pointer chain from the `SessionClient` to the in-game interface font: its `CL_Session`, the
// `IngameInterface` of the session (null outside a mission), and the font of the interface.
#define INTERFACE_FONT 0x19c
// Font fields. The glyph index table holds one 16-bit word per character code, -1 for a code
// without a glyph. The source corner and size tables hold two ints per character code: x and y
// of the glyph corner in the font image, and width and height of the glyph.
#define FONT_IMAGE 0
#define FONT_GLYPH_HEIGHT 4
#define FONT_SPACE_WIDTH 8        // byte
#define FONT_GLYPH_INDEXES 0xa
#define FONT_SOURCE_CORNERS 0x20c
#define FONT_GLYPH_SIZES 0xa0c
#define FONT_LETTER_SPACING 0x120c        // byte
#define GLYPH_INDEX_BYTES 2               // size of one glyph index entry
#define GLYPH_PAIR_BYTES 8                // size of one source corner or size entry
#define PAIR_SECOND_INT 4                 // offset of the y or height in such an entry
// Red, green and blue factors of a 2D image (floats). The image draw (0x431830) packs them into
// the color of each item that it queues.
#define IMAGE_RED 0
#define IMAGE_GREEN 4
#define IMAGE_BLUE 8
#define LAST_LAYER 1             // image draw list: 0 first layer, else last layer
#define OPAQUE_ALPHA 1.0f        // image draw alpha
#define MAX_HUD_ROWS 8
#define HUD_ROW_SIZE 160          // bytes per HUD row, with the final null
#define BADGE_TEXT_SIZE 16        // badge text bytes, with the final null
#define ELLIPSIS "..."            // end of HUD rows too wide for the text area

typedef HRESULT(STDMETHODCALLTYPE *GetDcFunction)(void *surface, HDC *dc);
typedef HRESULT(STDMETHODCALLTYPE *ReleaseDcFunction)(void *surface, HDC dc);
typedef void(THISCALL *Draw2dItemsFunction)(void *renderer);
typedef void(THISCALL *DrawImageFunction)(void *image, int x, int y, int width, int height,
                                          int source_x, int source_y, float alpha, int layer);
typedef int(THISCALL *TextWidthFunction)(void *font, const char *text);
typedef void *(THISCALL *FindMenuFontFunction)(void *menu_manager, const char *file_name);

// Text color, as the red, green and blue factors of a 2D image, from 0 to 1.
typedef struct {
    float red;
    float green;
    float blue;
} TextColor;

static const TextColor HUD_COLOR = {
    .red = 150 / 255.0f,
    .green = 150 / 255.0f,
    .blue = 150 / 255.0f,
};
static const TextColor BADGE_COLOR = {
    .red = 1,
    .green = 1,
    .blue = 1,
};
static const TextColor OUTLINE_COLOR = {
    .red = 0,
    .green = 0,
    .blue = 0,
};

// `hook_draw_2d_items` calls the game 2D item draw after it queues the mod text.
static Draw2dItemsFunction original_draw_2d_items;

// Text queued for the next 2D item draw: `hud_row_count` HUD rows, and the badge text and box
// while `has_badge` is set.
static char hud_rows[MAX_HUD_ROWS][HUD_ROW_SIZE];
static int hud_row_count;
static char badge_text[BADGE_TEXT_SIZE];
static InterfaceBox badge_box;
static bool has_badge;

// Frame counting window: performance counter value at its start, and frames counted since then.
// `frame_rate` holds the rate from the last complete window.
static LARGE_INTEGER window_start;
static int window_frame_count;
static int frame_rate;


// `overlay_count_frame` counts one shown frame and returns the frames per second measured over
// the last complete window of at least `FRAME_RATE_WINDOW_SECONDS`. It returns 0 until the first
// window ends, and must be called once per frame.
int overlay_count_frame(void) {
    LARGE_INTEGER now;
    LARGE_INTEGER frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    if (window_start.QuadPart == 0)
        window_start = now;
    window_frame_count++;

    // Once the window has lasted long enough, its rate is stored and a new window starts.
    double counter_difference = (double)(now.QuadPart - window_start.QuadPart);
    double elapsed_seconds = counter_difference / (double)frequency.QuadPart;
    if (elapsed_seconds >= FRAME_RATE_WINDOW_SECONDS) {
        frame_rate = (int)lround(window_frame_count / elapsed_seconds);
        window_frame_count = 0;
        window_start = now;
    }
    return frame_rate;
}


// `get_surface_method` returns the method in slot `slot_index` of the vtable of the COM object
// `surface`. A COM object starts with a pointer to its vtable.
static void *get_surface_method(void *surface, int slot_index) {
    void *const *vtable = gc_read_vtable(surface);
    return vtable[slot_index];
}


// `overlay_open_frame_dc` reads the render buffer from `context` and calls its `GetDC` method
// through the vtable.
bool overlay_open_frame_dc(void *context, FrameDc *frame) {
    frame->surface = gc_read_pointer(context, CONTEXT_RENDER_BUFFER);
    if (!frame->surface)
        return false;
    void *get_dc_method = get_surface_method(frame->surface, SURFACE_GET_DC_SLOT);
    return SUCCEEDED(((GetDcFunction)get_dc_method)(frame->surface, &frame->dc));
}


// `overlay_close_frame_dc` calls the `ReleaseDC` method of the render buffer through the vtable.
void overlay_close_frame_dc(const FrameDc *frame) {
    void *release_dc_method = get_surface_method(frame->surface, SURFACE_RELEASE_DC_SLOT);
    ((ReleaseDcFunction)release_dc_method)(frame->surface, frame->dc);
}


// `overlay_queue_hud_text` copies the lines that are not empty into the HUD rows. A row that no
// earlier call queued since the last clear is emptied first; otherwise, an empty line would leave
// the row text of an older frame.
void overlay_queue_hud_text(const char *const *lines, int line_count) {
    for (int row_index = 0; row_index < line_count && row_index < MAX_HUD_ROWS; row_index++) {
        if (row_index >= hud_row_count)
            hud_rows[row_index][0] = '\0';
        if (lines[row_index][0] != '\0')
            snprintf(hud_rows[row_index], HUD_ROW_SIZE, "%s", lines[row_index]);
    }
    if (line_count > hud_row_count)
        hud_row_count = line_count < MAX_HUD_ROWS ? line_count : MAX_HUD_ROWS;
}


// `overlay_queue_badge_text` copies `text` and `box` for the next 2D item draw.
void overlay_queue_badge_text(const char *text, const InterfaceBox *box) {
    snprintf(badge_text, sizeof badge_text, "%s", text);
    badge_box = *box;
    has_badge = true;
}


// `overlay_clear_text` drops the badge and resets the row count. `overlay_queue_hud_text` empties
// each row text when it queues that row again.
void overlay_clear_text(void) {
    hud_row_count = 0;
    has_badge = false;
}


// `find_text_font` returns the font of the in-game interface during a mission, and the menu font
// otherwise. It returns NULL while neither exists. The game owns both fonts.
static void *find_text_font(void) {
    const void *client = gc_read_pointer((const void *)SESSION_CLIENT_POINTER_ADDRESS, 0);
    const void *session = client ? gc_read_pointer(client, CLIENT_SESSION) : NULL;
    const void *game_interface = session ? gc_read_pointer(session, SESSION_INTERFACE) : NULL;
    if (game_interface)
        return gc_read_pointer(game_interface, INTERFACE_FONT);

    // The menu font cache loads each font once and keeps it. A font that the core loaded itself
    // would add one more font at each core load.
    void *menu_manager = gc_read_pointer((const void *)MENU_MANAGER_POINTER_ADDRESS, 0);
    if (!menu_manager)
        return NULL;
    FindMenuFontFunction find_menu_font = (FindMenuFontFunction)FIND_MENU_FONT_ADDRESS;
    return find_menu_font(menu_manager, (const char *)MENU_FONT_NAME_ADDRESS);
}


// `measure_text_width` returns the width in pixels of `text` drawn in `font`, measured by the
// game text width function.
static int measure_text_width(void *font, const char *text) {
    return ((TextWidthFunction)TEXT_WIDTH_ADDRESS)(font, text);
}


// `fit_text_width` copies `text` into `shown`. When the text is wider than `max_width`, it drops
// the last characters one at a time, and ends the shorter text with an ellipsis, until it fits.
static void fit_text_width(void *font, const char *text, int max_width, char *shown,
                           size_t shown_size) {
    snprintf(shown, shown_size, "%s", text);
    size_t length = strlen(shown);
    while (length > 0 && measure_text_width(font, shown) > max_width) {
        length--;
        snprintf(shown, shown_size, "%.*s%s", (int)length, text, ELLIPSIS);
    }
}


// `set_image_color` sets the color factors of a 2D image.
static void set_image_color(void *image, TextColor color) {
    gc_write_float(image, IMAGE_RED, color.red);
    gc_write_float(image, IMAGE_GREEN, color.green);
    gc_write_float(image, IMAGE_BLUE, color.blue);
}


// `read_glyph_pair` reads the two ints of character `code` in the font table at `table_offset`:
// the source x and y, or the width and height.
static void read_glyph_pair(const void *font, int table_offset, int code, int *first,
                            int *second) {
    int entry_offset = table_offset + GLYPH_PAIR_BYTES * code;
    *first = gc_read_int(font, entry_offset);
    *second = gc_read_int(font, entry_offset + PAIR_SECOND_INT);
}


// `queue_text` queues `text` in `font` as one 2D image item per glyph, from the top left corner
// `x`, `y`, as the game text draw (0x431550) does. That draw queues in the first layer, and
// the game interface would cover the text there; `queue_text` queues in the last layer.
static void queue_text(void *font, const char *text, int x, int y, TextColor color) {
    // Each item takes its color from the image factors when it is queued. The game factors are
    // restored at the end; otherwise, the game texts in this font would take the mod color.
    void *image = gc_read_pointer(font, FONT_IMAGE);
    TextColor image_color = {
        .red = gc_read_float(image, IMAGE_RED),
        .green = gc_read_float(image, IMAGE_GREEN),
        .blue = gc_read_float(image, IMAGE_BLUE),
    };
    set_image_color(image, color);

    DrawImageFunction draw_image = (DrawImageFunction)QUEUE_IMAGE_ADDRESS;
    int spacing = gc_read_byte(font, FONT_LETTER_SPACING);
    for (const char *letter = text; *letter != '\0'; letter++) {
        int code = (uint8_t)*letter;
        if (code == ' ') {
            x += gc_read_byte(font, FONT_SPACE_WIDTH) + spacing;
            continue;
        }
        if (gc_read_i16(font, FONT_GLYPH_INDEXES + GLYPH_INDEX_BYTES * code) < 0)
            continue;
        int width;
        int height;
        int source_x;
        int source_y;
        read_glyph_pair(font, FONT_GLYPH_SIZES, code, &width, &height);
        read_glyph_pair(font, FONT_SOURCE_CORNERS, code, &source_x, &source_y);
        draw_image(image, x, y, width, height, source_x, source_y, OPAQUE_ALPHA, LAST_LAYER);
        x += width + spacing;
    }
    set_image_color(image, image_color);
}


// `queue_hud_rows` queues the HUD rows in grey in the top right frame corner, one per row and
// right-aligned. Rows too wide for the text area end with an ellipsis.
//
//   frame, as seen on screen:
//   +-----------------------------------------------+
//   |                   [            first row text]|   <- `HUD_MARGIN_PIXELS` below the top
//   |                   [           second row text]|      and left of the right edge
//   |                   |<---- 0.6 frame width ---->|
//   |                                               |
//
static void queue_hud_rows(void *renderer, void *font) {
    int frame_width = gc_read_int(renderer, RENDERER_WIDTH);
    int max_width = (int)(HUD_WIDTH_FRACTION * frame_width);
    int row_height = gc_read_int(font, FONT_GLYPH_HEIGHT);
    int y = HUD_MARGIN_PIXELS;
    for (int row_index = 0; row_index < hud_row_count; row_index++) {
        char shown[HUD_ROW_SIZE];
        fit_text_width(font, hud_rows[row_index], max_width, shown, sizeof shown);
        int x = frame_width - HUD_MARGIN_PIXELS - measure_text_width(font, shown);
        queue_text(font, shown, x, y, HUD_COLOR);
        y += row_height;
    }
}


// `queue_badge` queues the badge text in the bottom right corner of the badge box, inset by a
// margin that follows the box height, in white letters with a black outline.
static void queue_badge(void *font) {
    int box_height = badge_box.bottom - badge_box.top;
    int margin = (int)lround(BADGE_MARGIN_FRACTION * box_height);
    int x = badge_box.right - margin - measure_text_width(font, badge_text);
    int y = badge_box.bottom - margin - gc_read_int(font, FONT_GLYPH_HEIGHT);

    // The outline is the text drawn in black four times, shifted by one pixel in each diagonal
    // direction. The white text is then drawn on top of it.
    const int offsets[][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    int offset_count = sizeof offsets / sizeof offsets[0];
    for (int offset_index = 0; offset_index < offset_count; offset_index++) {
        int moved_x = x + offsets[offset_index][0];
        int moved_y = y + offsets[offset_index][1];
        queue_text(font, badge_text, moved_x, moved_y, OUTLINE_COLOR);
    }
    queue_text(font, badge_text, x, y, BADGE_COLOR);
}


// `hook_draw_2d_items` runs at the start of the game 2D item draw. It adds the queued mod text to
// the item lists and clears the queue, and the game draw then empties the lists. Text queued after
// this draw in a frame therefore shows in the next frame.
static void THISCALL hook_draw_2d_items(void *renderer) {
    void *font = find_text_font();
    if (font) {
        queue_hud_rows(renderer, font);
        if (has_badge)
            queue_badge(font);
    }
    overlay_clear_text();
    original_draw_2d_items(renderer);
}


// `overlay_install_hook` hooks slot 35 of the D3DX renderer, and logs a failed hook.
void overlay_install_hook(InstallHookFunction install_hook) {
    original_draw_2d_items = install_hook(DRAW_2D_ITEMS_ADDRESS, DRAW_2D_ITEMS_STOLEN_BYTES,
                                          (const void *)hook_draw_2d_items);
    if (!original_draw_2d_items)
        mod_write_log("overlay: hook of the 2D item draw failed: no mod HUD text and no dropship "
                      "call badge");
}
