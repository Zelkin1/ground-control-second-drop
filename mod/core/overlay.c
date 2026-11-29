// Draws mod text over the game picture and measures the frame rate. The text is drawn with GDI
// on the render buffer, a DirectDraw surface, before the game shows the frame.

#include <math.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "frame_dc.h"
#include "game_object.h"

// Offset of the render buffer pointer in the D3DX context (`CD3duContext`). The render buffer is
// the `IDirectDrawSurface7` of the frame that the context is about to show. The mod draws on it
// from a hook on `CD3duContext::UpdateFrame` (0x4085c4), with GDI on a DC of that surface, as the
// game's `CD3duContext::DrawDebugText` (0x407d4d) does.
#define CONTEXT_RENDER_BUFFER 0x94
// Vtable slots of `GetDC` (offset 0x44) and `ReleaseDC` (offset 0x68) in `IDirectDrawSurface7`,
// in the method order of ddraw.h.
#define SURFACE_GET_DC_SLOT 17
#define SURFACE_RELEASE_DC_SLOT 26
#define HUD_FONT_HEIGHT_PIXELS 12               // character height of the HUD text
#define HUD_MARGIN_PIXELS 4                     // gap to the top and right frame edges
#define HUD_GREY RGB(150, 150, 150)
#define HUD_WIDTH_FRACTION 0.6                  // HUD text width, as a fraction of frame width
#define FRAME_RATE_WINDOW_SECONDS 0.5           // shortest time over which frames are counted
#define BADGE_LETTER_FRACTION 0.45              // badge letter height, as a fraction of box height
#define BADGE_MARGIN_FRACTION 0.06              // badge text inset, as a fraction of box height
#define BADGE_TEXT_COLOR RGB(255, 255, 255)
#define BADGE_OUTLINE_COLOR RGB(0, 0, 0)

typedef HRESULT(STDMETHODCALLTYPE *GetDcFunction)(void *surface, HDC *dc);
typedef HRESULT(STDMETHODCALLTYPE *ReleaseDcFunction)(void *surface, HDC dc);

// Fonts are created on first use and kept between frames. `badge_letter_height` is the letter
// height that `badge_font` was created with.
static HFONT hud_font;
static HFONT badge_font;
static int badge_letter_height;

// Frame counting window: performance counter value at its start, and frames counted since then.
// `frame_rate` holds the rate from the last complete window.
static LARGE_INTEGER window_start;
static int window_frame_count;
static int frame_rate;


// `count_frame` counts one shown frame and returns the frames per second measured over the last
// complete window of at least `FRAME_RATE_WINDOW_SECONDS`. It returns 0 until the first window
// ends, and must be called once per frame.
int count_frame(void) {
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
    void *const *vtable = read_pointer(surface, 0);
    return vtable[slot_index];
}


// `open_frame_dc` reads the render buffer from `context` and calls its `GetDC` method through
// the vtable.
bool open_frame_dc(void *context, FrameDc *frame) {
    frame->surface = read_pointer(context, CONTEXT_RENDER_BUFFER);
    if (!frame->surface)
        return false;
    void *get_dc_method = get_surface_method(frame->surface, SURFACE_GET_DC_SLOT);
    return SUCCEEDED(((GetDcFunction)get_dc_method)(frame->surface, &frame->dc));
}


// `close_frame_dc` calls the `ReleaseDC` method of the render buffer through the vtable.
void close_frame_dc(const FrameDc *frame) {
    void *release_dc_method = get_surface_method(frame->surface, SURFACE_RELEASE_DC_SLOT);
    ((ReleaseDcFunction)release_dc_method)(frame->surface, frame->dc);
}


// `draw_hud_text` draws `lines` in small grey text in the top-right frame corner, one line per
// row and right-aligned. Lines too long for the text area end with an ellipsis.
//
//   frame, as seen on screen:
//   +-----------------------------------------------+
//   |                   [           first line text]|   <- `HUD_MARGIN_PIXELS` below the top
//   |                   [          second line text]|      and left of the right edge
//   |                   |<---- 0.6 frame width ---->|
//   |                                               |
//
void draw_hud_text(void *context, const char *const *lines, int line_count) {
    FrameDc frame;
    if (!open_frame_dc(context, &frame))
        return;
    HDC dc = frame.dc;

    // A negative height in `CreateFontA` gives the character height, without internal leading.
    // Antialiasing is off for this font. TODO: confirm the reason.
    if (!hud_font) {
        hud_font = CreateFontA(-HUD_FONT_HEIGHT_PIXELS, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
    }
    HGDIOBJ old_font = SelectObject(dc, hud_font);
    SetTextColor(dc, HUD_GREY);
    SetBkMode(dc, TRANSPARENT);
    TEXTMETRICA metrics;
    GetTextMetricsA(dc, &metrics);

    // The clip box of the render buffer DC covers the whole frame. The first row starts at the
    // top margin, and each next row lies one text height lower.
    RECT frame_area;
    GetClipBox(dc, &frame_area);
    int frame_width = frame_area.right - frame_area.left;
    RECT row = {
        .left = frame_area.right - (int)(HUD_WIDTH_FRACTION * frame_width),
        .top = frame_area.top + HUD_MARGIN_PIXELS,
        .right = frame_area.right - HUD_MARGIN_PIXELS,
        .bottom = frame_area.top + HUD_MARGIN_PIXELS + metrics.tmHeight,
    };
    UINT format = DT_RIGHT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX;
    for (int line_index = 0; line_index < line_count; line_index++) {
        DrawTextA(dc, lines[line_index], -1, &row, format);
        row.top += metrics.tmHeight;
        row.bottom += metrics.tmHeight;
    }
    SelectObject(dc, old_font);
    close_frame_dc(&frame);
}


// `draw_badge_text` draws `text` in the bottom-right corner of `box`, in bold white letters with
// a black outline. The letter height follows the box height.
void draw_badge_text(void *context, const char *text, const ScreenBox *box) {
    FrameDc frame;
    if (!open_frame_dc(context, &frame))
        return;
    HDC dc = frame.dc;

    // The font is recreated only when the letter height changes.
    int box_height = box->bottom - box->top;
    int letter_height = (int)lround(BADGE_LETTER_FRACTION * box_height);
    if (!badge_font || letter_height != badge_letter_height) {
        if (badge_font)
            DeleteObject(badge_font);
        badge_font = CreateFontA(-letter_height, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        badge_letter_height = letter_height;
    }
    HGDIOBJ old_font = SelectObject(dc, badge_font);
    SetBkMode(dc, TRANSPARENT);

    // The text is aligned to the box corner, inset by the margin. With `DT_NOCLIP`, text wider
    // than the box extends past its left edge instead of being cut.
    int margin = (int)lround(BADGE_MARGIN_FRACTION * box_height);
    RECT area = {
        .left = box->left,
        .top = box->top,
        .right = box->right - margin,
        .bottom = box->bottom - margin,
    };
    UINT format = DT_RIGHT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP;

    // The outline is the text drawn in black four times, shifted by one pixel in each diagonal
    // direction. The white text is then drawn on top of it.
    SetTextColor(dc, BADGE_OUTLINE_COLOR);
    const int offsets[][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    int offset_count = sizeof offsets / sizeof offsets[0];
    for (int offset_index = 0; offset_index < offset_count; offset_index++) {
        RECT moved = area;
        OffsetRect(&moved, offsets[offset_index][0], offsets[offset_index][1]);
        DrawTextA(dc, text, -1, &moved, format);
    }
    SetTextColor(dc, BADGE_TEXT_COLOR);
    DrawTextA(dc, text, -1, &area, format);
    SelectObject(dc, old_font);
    close_frame_dc(&frame);
}


// `release_overlay_fonts` deletes the cached fonts. `stop_core` calls it before the loader
// unloads the core; otherwise, each core reload would leak the GDI fonts.
void release_overlay_fonts(void) {
    if (hud_font)
        DeleteObject(hud_font);
    hud_font = NULL;
    if (badge_font)
        DeleteObject(badge_font);
    badge_font = NULL;
}
