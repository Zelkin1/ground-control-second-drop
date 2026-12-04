// Interface scale: at the modern screen sizes of `resolution.c`, and at the desktop size of its
// borderless window, the game lays out its interface in a smaller "game screen", the screen size
// divided by the `ui_scale` factor. The hooks below stretch each 2D drawing from game screen
// coordinates to screen pixels: screen-space vertices, viewports, cleared rectangles, image copies
// and movie frames. The 3D view is drawn through the scaled viewport and keeps every screen pixel.
// The grass draw stretches its screen-space vertices itself and draws them past the hooks
// (`draw_prescaled_indexed_primitive`).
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
// in game objects or vtable slots. Each `*_STOLEN_BYTES` count is the length of the whole
// instructions that the hook overwrites at its address.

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
#include "ui_scale.h"
#include "game_object.h"

// Creates the Direct3D context of the D3DX renderer for its current screen size.
#define CREATE_CONTEXT_ADDRESS 0x431ed0
#define CREATE_CONTEXT_STOLEN_BYTES 6

// Copies an image from a texture surface to the render target.
#define BLIT_IMAGE_ADDRESS 0x434870
#define BLIT_IMAGE_STOLEN_BYTES 5

// Shows one frame of a movie on the movie's target surface.
#define SHOW_MOVIE_FRAME_ADDRESS 0x4189c0
#define SHOW_MOVIE_FRAME_STOLEN_BYTES 6
#define MOVIE_TARGET_SURFACE 4                // DirectDraw surface that receives the frames

// Global pointers to the game objects.
#define RENDERER_POINTER_ADDRESS 0x6a8090
#define SETTINGS_POINTER_ADDRESS 0x6a8094     // video settings
#define MOUSE_POINTER_ADDRESS 0x69b694

// D3DX renderer. `RENDERER_WIDTH` and `RENDERER_HEIGHT` hold the layout size of the interface,
// which is the game screen size while the interface is scaled.
#define D3DX_RENDERER_VTABLE 0x611588
#define RENDERER_WIDTH 0x1c
#define RENDERER_HEIGHT 0x20
#define RENDERER_DEVICE 0x40                  // `IDirect3DDevice7`
#define RENDERER_CONTEXT 0x48                 // D3DX context

// Menu pages have a fixed size of 640x480. The video settings hold the position of their top left
// corner on the layout.
#define MENU_ORIGIN_X 0x82c
#define MENU_ORIGIN_Y 0x830
#define MENU_WIDTH 640
#define MENU_HEIGHT 480

// Keeps the cursor inside a rectangle in layout pixels.
#define SET_MOUSE_AREA_ADDRESS 0x419330

// Image that `BLIT_IMAGE_ADDRESS` copies: its texture, its position on the layout, its size, and
// the top left corner of the copied area in the texture.
#define IMAGE_TEXTURE 0
#define IMAGE_X 4
#define IMAGE_Y 8
#define IMAGE_WIDTH 0xc
#define IMAGE_HEIGHT 0x10
#define IMAGE_SOURCE_X 0x14
#define IMAGE_SOURCE_Y 0x18
#define TEXTURE_SURFACE_OWNER 0x3c            // object that holds the texture's DirectDraw surface
#define OWNER_SURFACE 0x3c

// D3DX context method that returns its render target surface.
#define CONTEXT_TARGET_SURFACE_SLOT 8
#define TARGET_SURFACE_INDEX 0

// Screen position in a vertex with the `D3DFVF_XYZRHW` format.
#define VERTEX_X 0
#define VERTEX_Y 4

#define MAX_CLEAR_RECTS 16                    // size of the stack copy in `hook_clear()`

// `CL_Session::Init` (0x4a0dd0) creates the in-game interface (0x4a9800) and stores it at
// session +0x38; the session teardown (0x4a49e0) destroys the session (0x4a0640). The game
// session client at 0x6e611c holds the session at +0xac (docs/game/sessions.md).
#define SESSION_INIT_ADDRESS 0x4a0dd0
#define SESSION_INIT_STOLEN_BYTES 7
#define SESSION_DESTROY_ADDRESS 0x4a0640
#define SESSION_DESTROY_STOLEN_BYTES 7
#define SESSION_CLIENT_POINTER_ADDRESS 0x6e611c
#define CLIENT_SESSION 0xac
#define SESSION_INTERFACE 0x38

// The options menu copy at 0x69c018 exists while the options pages are open (0x420580 creates
// it, and 0x4205e0 frees it). At a core load, it tells whether the options are open.
#define MENU_COPY_POINTER_ADDRESS 0x69c018

// The dialog change function (`Management::NewChangeDialogFunc`, 0x459bc0, cdecl: command name;
// stolen bytes `push -1; push imm32`) builds the options window (frame, title, Reset button)
// before the menu copy exists. Commands that start with "OPTIONS" open the options or one of
// their tabs, and "BACKFROMOPTIONS" leaves them (the Accept handler at 0x474db3).
#define CHANGE_DIALOG_ADDRESS 0x459bc0
#define CHANGE_DIALOG_STOLEN_BYTES 7
#define OPTIONS_COMMAND_PREFIX "OPTIONS"
#define BACK_FROM_OPTIONS_COMMAND "BACKFROMOPTIONS"

// Menu manager and its update (0x456150, thiscall), which runs the dialog fades and replaces the
// current dialog at the end of a fade (docs/game/drawing.md "Menu dialogs and the options
// window"). The dialog slots were seen at run time.
#define MANAGER_UPDATE_ADDRESS 0x456150
#define MANAGER_UPDATE_STOLEN_BYTES 6
#define MENU_MANAGER_POINTER_ADDRESS 0x6e5610
#define MANAGER_OVERLAY_DIALOG 0x70            // the options window during a mission
#define MANAGER_CURRENT_DIALOG 0x74            // menu page or options window; null in a mission
#define MANAGER_BACKGROUND_MOVIE 0xc8          // movie player of the turning stars

// Movie player file name (a game string) and the movie load (thiscall: file name, 0, 0), as in
// docs/game/drawing.md "Menu background movie", then the game string assign (thiscall: string,
// text). The copy of the file name has the Windows path size limit.
#define MOVIE_FILE_NAME 0xa0
#define MOVIE_LOAD_ADDRESS 0x49e230
#define STRING_ASSIGN_ADDRESS 0x5e8668
#define MOVIE_NAME_SIZE 260

// Dialog slots that `read_menu_dialogs()` reads: the overlay dialog, then the current dialog.
#define OVERLAY_DIALOG_INDEX 0
#define CURRENT_DIALOG_INDEX 1
#define MENU_DIALOG_COUNT 2

// The two option sliders reset to `DEFAULT_UI_SCALE` and `DEFAULT_MENU_SCALE` (mod.h). The
// fallback limit is the 1080p limit, for a screen that the mod does not scale yet.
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
typedef HRESULT(WINAPI *DrawPrimitiveFunction)(IDirect3DDevice7 *device,
                                               D3DPRIMITIVETYPE primitive_type, DWORD fvf,
                                               void *vertices, DWORD vertex_count, DWORD flags);
typedef HRESULT(WINAPI *DrawIndexedPrimitiveFunction)(IDirect3DDevice7 *device,
                                                      D3DPRIMITIVETYPE primitive_type, DWORD fvf,
                                                      void *vertices, DWORD vertex_count,
                                                      WORD *indices, DWORD index_count,
                                                      DWORD flags);
typedef HRESULT(WINAPI *SetViewportFunction)(IDirect3DDevice7 *device, D3DVIEWPORT7 *viewport);
typedef HRESULT(WINAPI *ClearFunction)(IDirect3DDevice7 *device, DWORD rect_count, D3DRECT *rects,
                                       DWORD flags, D3DCOLOR color, D3DVALUE z, DWORD stencil);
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

// `is_scaled` is set while the renderer holds the game screen size as its layout size. While
// `is_load_check_pending` is set, the next frame still has to check whether a core that loaded
// during a game finds a modern screen.
static bool is_scaled;
static bool is_load_check_pending;
static bool is_screen_started;

// Screen size in pixels, game screen size, and screen pixels per game screen pixel.
static int screen_width;
static int screen_height;
static int game_width;
static int game_height;
static float x_factor;
static float y_factor;

// Buffer that receives the scaled copies of screen-space vertices, and its capacity in bytes.
static uint8_t *scaled_vertices;
static size_t scaled_vertices_size;

// Direct3D device vtable whose methods the hooks below replace, and the methods that they call.
static IDirect3DDevice7Vtbl *patched_vtable;
static DrawPrimitiveFunction original_draw_primitive;
static DrawIndexedPrimitiveFunction original_draw_indexed_primitive;
static SetViewportFunction original_set_viewport;
static ClearFunction original_clear;


// `scale_x` converts a game screen x coordinate to screen pixels.
static LONG scale_x(LONG x) {
    return MulDiv(x, screen_width, game_width);
}


// `scale_y` converts a game screen y coordinate to screen pixels.
static LONG scale_y(LONG y) {
    return MulDiv(y, screen_height, game_height);
}


// `is_in_game_screen` returns whether a rectangle lies inside the game screen. The hooks scale
// only such rectangles. The D3DX context sets its own viewport and clears in screen pixels, and
// these larger rectangles stay as they are.
static bool is_in_game_screen(LONG left, LONG top, LONG right, LONG bottom) {
    bool is_x_inside = left >= 0 && right <= game_width;
    return is_x_inside && top >= 0 && bottom <= game_height;
}


// `get_vertex_size` returns the byte count of one vertex in the flexible vertex format `fvf`, from
// the fields that the format flags turn on, in Direct3D 7 order.
static int get_vertex_size(DWORD fvf) {
    // Position bytes, indexed by the `D3DFVF_POSITION_MASK` bits: none, `D3DFVF_XYZ`,
    // `D3DFVF_XYZRHW`, then `D3DFVF_XYZB1` to `D3DFVF_XYZB5` with 1 to 5 blend weights.
    static const int POSITION_SIZES[] = {0, 12, 16, 16, 20, 24, 28, 32};
    int size = POSITION_SIZES[(fvf & D3DFVF_POSITION_MASK) >> 1];
    if (fvf & D3DFVF_NORMAL)
        size += 3 * sizeof(float);
    if (fvf & D3DFVF_RESERVED1)
        size += sizeof(DWORD);
    if (fvf & D3DFVF_DIFFUSE)
        size += sizeof(D3DCOLOR);
    if (fvf & D3DFVF_SPECULAR)
        size += sizeof(D3DCOLOR);

    // Texture coordinates: from bit 16 up, 2 bits per texture stage give the format of its
    // coordinates, as in `D3DFVF_TEXCOORDSIZE*`. Format 0 has 2 floats, 1 has 3, 2 has 4, 3 has 1.
    static const int COORDINATE_SIZES[] = {8, 12, 16, 4};
    const int COORDINATE_FORMAT_SHIFT = 16;
    const int COORDINATE_FORMAT_BITS = 2;
    const DWORD COORDINATE_FORMAT_MASK = 3;
    int texture_count = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    for (int stage_index = 0; stage_index < texture_count; stage_index++) {
        int field_shift = COORDINATE_FORMAT_SHIFT + COORDINATE_FORMAT_BITS * stage_index;
        int format = (int)((fvf >> field_shift) & COORDINATE_FORMAT_MASK);
        size += COORDINATE_SIZES[format];
    }
    return size;
}


// `scale_screen_vertices` returns a copy of screen-space (`D3DFVF_XYZRHW`) vertices with their
// positions scaled to screen pixels, or NULL when the vertices need no scaling or the copy fails.
// Other vertices go through the scaled viewport. The game's vertex array stays unchanged.
static void *scale_screen_vertices(DWORD fvf, const void *vertices, DWORD vertex_count) {
    bool is_screen_position = (fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW;
    if (!is_scaled || !is_screen_position || !vertices)
        return NULL;

    // The copy buffer only grows. It is reused for each draw call.
    int vertex_size = get_vertex_size(fvf);
    size_t vertices_size = (size_t)vertex_size * vertex_count;
    if (vertices_size > scaled_vertices_size) {
        uint8_t *larger_copy = realloc(scaled_vertices, vertices_size);
        if (!larger_copy)
            return NULL;
        scaled_vertices = larger_copy;
        scaled_vertices_size = vertices_size;
    }

    // The vertex array holds `vertex_count` vertices of `vertex_size` bytes, each starting with
    // its screen x and y.
    memcpy(scaled_vertices, vertices, vertices_size);
    for (DWORD vertex_index = 0; vertex_index < vertex_count; vertex_index++) {
        uint8_t *vertex = &scaled_vertices[vertex_index * vertex_size];
        write_float(vertex, VERTEX_X, read_float(vertex, VERTEX_X) * x_factor);
        write_float(vertex, VERTEX_Y, read_float(vertex, VERTEX_Y) * y_factor);
    }
    return scaled_vertices;
}


// `hook_draw_primitive` draws screen-space vertices at screen pixel positions.
static HRESULT WINAPI hook_draw_primitive(IDirect3DDevice7 *device,
                                          D3DPRIMITIVETYPE primitive_type, DWORD fvf,
                                          void *vertices, DWORD vertex_count, DWORD flags) {
    double profile_start = profile_now_debug();
    void *screen_vertices = scale_screen_vertices(fvf, vertices, vertex_count);
    if (screen_vertices)
        vertices = screen_vertices;
    HRESULT result =
        original_draw_primitive(device, primitive_type, fvf, vertices, vertex_count, flags);
    keep_device_hooks();
    profile_add_debug(PROFILE_DRAW_CALLS, profile_start);
    return result;
}


// `hook_draw_indexed_primitive` draws indexed screen-space vertices at screen pixel positions.
static HRESULT WINAPI hook_draw_indexed_primitive(IDirect3DDevice7 *device,
                                                  D3DPRIMITIVETYPE primitive_type, DWORD fvf,
                                                  void *vertices, DWORD vertex_count,
                                                  WORD *indices, DWORD index_count, DWORD flags) {
    double profile_start = profile_now_debug();
    void *screen_vertices = scale_screen_vertices(fvf, vertices, vertex_count);
    if (screen_vertices)
        vertices = screen_vertices;
    HRESULT result = original_draw_indexed_primitive(device, primitive_type, fvf, vertices,
                                                     vertex_count, indices, index_count, flags);
    keep_device_hooks();
    profile_add_debug(PROFILE_DRAW_CALLS, profile_start);
    return result;
}


// `find_screen_vertex_scale` writes the factors from game screen coordinates to screen pixels,
// 1 while the interface is not scaled. The grass draw sends about 90000 screen-space vertices per
// frame and applies the factors when it builds them; it then skips `scale_screen_vertices`.
void find_screen_vertex_scale(float *x_scale, float *y_scale) {
    *x_scale = is_scaled ? x_factor : 1;
    *y_scale = is_scaled ? y_factor : 1;
}


// `draw_prescaled_indexed_primitive` draws vertices that are already in screen pixels past the
// `DrawIndexedPrimitive` hook, which would copy them and stretch them again. On W_MISSION8, the
// grass draw took 0.27 ms this way and 0.48 ms through the hook.
HRESULT draw_prescaled_indexed_primitive(IDirect3DDevice7 *device, D3DPRIMITIVETYPE primitive_type,
                                      DWORD fvf, void *vertices, DWORD vertex_count, WORD *indices,
                                      DWORD index_count, DWORD flags) {
    // A device without the hooks draws the vertices unchanged through its own vtable.
    bool is_hooked = device->lpVtbl == patched_vtable && original_draw_indexed_primitive;
    if (!is_hooked)
        return device->lpVtbl->DrawIndexedPrimitive(device, primitive_type, fvf, vertices,
                                                    vertex_count, indices, index_count, flags);
    double profile_start = profile_now_debug();
    HRESULT result = original_draw_indexed_primitive(device, primitive_type, fvf, vertices,
                                                     vertex_count, indices, index_count, flags);
    keep_device_hooks();
    profile_add_debug(PROFILE_DRAW_CALLS, profile_start);
    return result;
}


// `hook_set_viewport` stretches a viewport inside the game screen to the matching screen area.
// The 3D view then fills it at the full screen resolution.
static HRESULT WINAPI hook_set_viewport(IDirect3DDevice7 *device, D3DVIEWPORT7 *viewport) {
    D3DVIEWPORT7 screen_viewport;
    D3DVIEWPORT7 *used_viewport = viewport;
    if (is_scaled && viewport) {
        LONG left = (LONG)viewport->dwX;
        LONG top = (LONG)viewport->dwY;
        LONG right = left + (LONG)viewport->dwWidth;
        LONG bottom = top + (LONG)viewport->dwHeight;

        if (is_in_game_screen(left, top, right, bottom)) {
            LONG screen_left = scale_x(left);
            LONG screen_top = scale_y(top);
            LONG screen_right = scale_x(right);
            LONG screen_bottom = scale_y(bottom);
            screen_viewport = *viewport;
            screen_viewport.dwX = (DWORD)screen_left;
            screen_viewport.dwY = (DWORD)screen_top;
            screen_viewport.dwWidth = (DWORD)(screen_right - screen_left);
            screen_viewport.dwHeight = (DWORD)(screen_bottom - screen_top);
            used_viewport = &screen_viewport;
        }
    }
    HRESULT result = original_set_viewport(device, used_viewport);
    keep_device_hooks();
    return result;
}


// `hook_clear` clears the screen areas that match the game screen rectangles. A clear without
// rectangles covers the whole target and needs no scaling.
static HRESULT WINAPI hook_clear(IDirect3DDevice7 *device, DWORD rect_count, D3DRECT *rects,
                                 DWORD flags, D3DCOLOR color, D3DVALUE z, DWORD stencil) {
    // The game clears at the start of each frame. This call puts the hooks back once per frame.
    keep_device_hooks();
    double profile_start = profile_now_debug();

    // More rectangles than the stack copy holds stay unscaled.
    bool has_rects = rects && rect_count > 0;
    if (!is_scaled || !has_rects || rect_count > MAX_CLEAR_RECTS) {
        HRESULT result = original_clear(device, rect_count, rects, flags, color, z, stencil);
        profile_add_debug(PROFILE_CLEAR, profile_start);
        return result;
    }

    D3DRECT screen_rects[MAX_CLEAR_RECTS];
    for (DWORD rect_index = 0; rect_index < rect_count; rect_index++) {
        const D3DRECT *rect = &rects[rect_index];
        D3DRECT *screen_rect = &screen_rects[rect_index];
        *screen_rect = *rect;
        if (!is_in_game_screen(rect->x1, rect->y1, rect->x2, rect->y2))
            continue;
        screen_rect->x1 = scale_x(rect->x1);
        screen_rect->y1 = scale_y(rect->y1);
        screen_rect->x2 = scale_x(rect->x2);
        screen_rect->y2 = scale_y(rect->y2);
    }
    HRESULT result = original_clear(device, rect_count, screen_rects, flags, color, z, stencil);
    profile_add_debug(PROFILE_CLEAR, profile_start);
    return result;
}


// `write_protected` copies `byte_count` bytes into memory that is not writable by default, such
// as a vtable, then restores its page protection. It returns whether the protection change worked.
static bool write_protected(void *target, const void *source, size_t byte_count) {
    DWORD old_protection;
    if (!VirtualProtect(target, byte_count, PAGE_READWRITE, &old_protection))
        return false;
    memcpy(target, source, byte_count);
    VirtualProtect(target, byte_count, old_protection, &old_protection);
    return true;
}


// `write_vtable` overwrites a whole device vtable, and returns whether the write worked.
static bool write_vtable(IDirect3DDevice7Vtbl *vtable, const IDirect3DDevice7Vtbl *methods) {
    return write_protected(vtable, methods, sizeof *vtable);
}


// `set_hook_methods` puts the four device hooks into a copy of the device vtable.
static void set_hook_methods(IDirect3DDevice7Vtbl *methods) {
    methods->DrawPrimitive = hook_draw_primitive;
    methods->DrawIndexedPrimitive = hook_draw_indexed_primitive;
    methods->SetViewport = hook_set_viewport;
    methods->Clear = hook_clear;
}


// `keep_device_hooks` puts the hooks back into the device vtable when other code replaced some of
// its methods, and calls the replacing methods from then on. In game, the Direct3D runtime
// replaced `DrawPrimitive` right after the first draw, which ended the scaling.
void keep_device_hooks(void) {
    if (!patched_vtable)
        return;

    // Find the methods that are no longer the hooks. TODO: confirm that the runtime binds the
    // method code at its first call, the likely reason for the replacement.
    IDirect3DDevice7Vtbl methods = *patched_vtable;
    bool is_draw_replaced = methods.DrawPrimitive != hook_draw_primitive;
    bool is_indexed_draw_replaced = methods.DrawIndexedPrimitive != hook_draw_indexed_primitive;
    bool is_viewport_replaced = methods.SetViewport != hook_set_viewport;
    bool is_clear_replaced = methods.Clear != hook_clear;
    bool is_any_draw_replaced = is_draw_replaced || is_indexed_draw_replaced;
    if (!is_any_draw_replaced && !is_viewport_replaced && !is_clear_replaced)
        return;

    // Keep the new methods as the ones that the hooks call, then write the hooks back.
    if (is_draw_replaced)
        original_draw_primitive = methods.DrawPrimitive;
    if (is_indexed_draw_replaced)
        original_draw_indexed_primitive = methods.DrawIndexedPrimitive;
    if (is_viewport_replaced)
        original_set_viewport = methods.SetViewport;
    if (is_clear_replaced)
        original_clear = methods.Clear;

    set_hook_methods(&methods);
    write_vtable(patched_vtable, &methods);
}


// `unpatch_device` writes the original methods back into the device vtable. When the write fails,
// `patched_vtable` stays set and a later call can try again.
static void unpatch_device(void) {
    if (!patched_vtable)
        return;
    IDirect3DDevice7Vtbl methods = *patched_vtable;
    methods.DrawPrimitive = original_draw_primitive;
    methods.DrawIndexedPrimitive = original_draw_indexed_primitive;
    methods.SetViewport = original_set_viewport;
    methods.Clear = original_clear;
    if (!write_vtable(patched_vtable, &methods)) {
        write_log("ui scale: cannot restore the methods of the Direct3D device");
        return;
    }
    patched_vtable = NULL;
}


// `patch_device` replaces the draw, viewport and clear methods in the vtable of `device`. The
// vtable is shared by every device object of its class, which keeps the hooks in place for each
// one. A vtable patched earlier gets its original methods back first.
static void patch_device(IDirect3DDevice7 *device) {
    if (device->lpVtbl == patched_vtable)
        return;
    unpatch_device();

    IDirect3DDevice7Vtbl methods = *device->lpVtbl;
    original_draw_primitive = methods.DrawPrimitive;
    original_draw_indexed_primitive = methods.DrawIndexedPrimitive;
    original_set_viewport = methods.SetViewport;
    original_clear = methods.Clear;
    set_hook_methods(&methods);
    if (!write_vtable(device->lpVtbl, &methods)) {
        write_log("ui scale: cannot change the methods of the Direct3D device");
        return;
    }
    patched_vtable = device->lpVtbl;
}


// `set_menu_origin` centers the 640x480 menu pages on a layout of the given size.
static void set_menu_origin(int width, int height) {
    void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    write_float(settings, MENU_ORIGIN_X, (float)(width / 2 - MENU_WIDTH / 2));
    write_float(settings, MENU_ORIGIN_Y, (float)(height / 2 - MENU_HEIGHT / 2));
}


// `set_renderer_size` writes the renderer size that the game lays out the interface in.
static void set_renderer_size(void *renderer, int width, int height) {
    write_int(renderer, RENDERER_WIDTH, width);
    write_int(renderer, RENDERER_HEIGHT, height);
}


// `set_layout_size` gives the interface a layout size: the renderer size that the game lays out
// in, the centered position of the 640x480 menu pages, and the cursor area.
static void set_layout_size(void *renderer, int width, int height) {
    set_renderer_size(renderer, width, height);
    set_menu_origin(width, height);
    void *mouse = read_pointer((const void *)MOUSE_POINTER_ADDRESS, 0);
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
    float width_limit = (float)screen_width / MENU_WIDTH;
    float height_limit = (float)screen_height / MENU_HEIGHT;
    return fminf(width_limit, height_limit);
}


// `find_game_size` computes the game screen size for a scale factor, rounded to whole pixels.
static void find_game_size(float scale, int *width, int *height) {
    *width = (int)lroundf(screen_width / scale);
    *height = (int)lroundf(screen_height / scale);
}


static void apply_game_screen(void *renderer) {
    // A larger factor would leave the game screen smaller than the 640x480 menu pages.
    float scale = get_layout_scale();
    float scale_limit = get_scale_limit();
    if (scale > scale_limit) {
        write_log("ui scale: %.2f would leave less than 640x480 at %dx%d; %.2f instead", scale,
                  screen_width, screen_height, scale_limit);
        scale = scale_limit;
    }

    // The factors come from the rounded game screen size. The scaled interface then fills the
    // screen exactly, with a factor for each axis.
    find_game_size(scale, &game_width, &game_height);
    x_factor = (float)screen_width / game_width;
    y_factor = (float)screen_height / game_height;
    set_layout_size(renderer, game_width, game_height);
    is_scaled = game_width != screen_width || game_height != screen_height;
    write_log("ui scale: screen %dx%d, game screen %dx%d (scale %.2f, %s)", screen_width,
              screen_height, game_width, game_height, scale,
              is_menu_layout() ? "menus" : "mission");
}


static void switch_layout(bool is_mission);


// `start_game_screen` records the screen size of a renderer at a modern size, patches its device
// methods, and lays out the game screen for the menus or the mission that runs.
static void start_game_screen(void *renderer) {
    screen_width = read_int(renderer, RENDERER_WIDTH);
    screen_height = read_int(renderer, RENDERER_HEIGHT);

    // Without the device hooks, the game would draw the smaller layout unscaled.
    patch_device(read_pointer(renderer, RENDERER_DEVICE));
    if (!patched_vtable)
        return;
    is_screen_started = true;
    switch_layout(is_mission_layout);
}


// `find_ingame_interface` returns the in-game interface of the client session, or NULL while
// no mission runs.
static void *find_ingame_interface(void) {
    const void *client = read_pointer((const void *)SESSION_CLIENT_POINTER_ADDRESS, 0);
    const void *session = client ? read_pointer(client, CLIENT_SESSION) : NULL;
    return session ? read_pointer(session, SESSION_INTERFACE) : NULL;
}


// `has_ingame_interface` returns whether a mission runs, with its in-game interface.
bool has_ingame_interface(void) {
    return find_ingame_interface() != NULL;
}


// `is_interface_scaled` returns whether the renderer holds a game screen size other than the
// screen size as its layout size.
bool is_interface_scaled(void) {
    return is_scaled;
}


// `reload_menu_movie` loads the menu background movie (the turning stars) again, which rebuilds
// it at the present renderer size. The movie then starts over.
static void reload_menu_movie(void) {
    const void *manager = read_pointer((const void *)MENU_MANAGER_POINTER_ADDRESS, 0);
    void *movie = manager ? read_pointer(manager, MANAGER_BACKGROUND_MOVIE) : NULL;
    const char *loaded_name = movie ? read_pointer(movie, MOVIE_FILE_NAME) : NULL;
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
    assign_string(get_field_address(movie, MOVIE_FILE_NAME), "");
    ((MovieLoadFunction)MOVIE_LOAD_ADDRESS)(movie, file_name, 0, 0);
}


// `switch_layout` selects the menu or the mission scale, and computes the game screen for it once
// a modern screen has started. Outside a mission, a new game screen size reloads the menu
// background movie, and during a mission, the in-game interface is placed again.
static void switch_layout(bool is_mission) {
    is_mission_layout = is_mission;
    void *renderer = read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    if (!is_screen_started || !renderer)
        return;
    int old_width = game_width;
    int old_height = game_height;
    apply_game_screen(renderer);
    bool is_size_changed = game_width != old_width || game_height != old_height;
    if (!is_mission && is_size_changed)
        reload_menu_movie();

    // The in-game interface keeps the places that it got at its creation. Without new places, a
    // scale change during a mission would leave its widgets away from the screen edges.
    void *game_interface = find_ingame_interface();
    if (is_mission && game_interface)
        relayout_ingame_interface(game_interface, game_width, game_height);
}


static uint32_t THISCALL hook_session_init(void *session, uint32_t argument_1,
                                           uint32_t argument_2, uint32_t argument_3,
                                           uint32_t argument_4, uint32_t argument_5,
                                           uint32_t argument_6, uint32_t argument_7,
                                           uint32_t argument_8) {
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
    const void *manager = read_pointer((const void *)MENU_MANAGER_POINTER_ADDRESS, 0);
    dialogs[OVERLAY_DIALOG_INDEX] = manager ? read_pointer(manager, MANAGER_OVERLAY_DIALOG) : NULL;
    dialogs[CURRENT_DIALOG_INDEX] = manager ? read_pointer(manager, MANAGER_CURRENT_DIALOG) : NULL;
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

    // The switch comes before the original call, which builds the options window and starts its
    // fade-in at the menu scale. An open during the fade-out of a close ends the wait; otherwise,
    // the next slot change would switch away while the options show.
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


// `hook_manager_update` runs the manager update, which ends the fade-out of a dialog and replaces
// the current dialog in the menus, then checks whether the options have faded out.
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
    save_config_line(name, scale_text);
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
        .default_value = DEFAULT_UI_SCALE,
        .get_value = get_mission_scale,
        .apply = apply_mission_scale,
        .prepare = prepare_mission_slider,
    };
    menu_slider = (OptionsSlider){
        .place = SLIDER_PAGE_END,
        .default_value = DEFAULT_MENU_SCALE,
        .get_value = get_menu_scale,
        .apply = apply_menu_scale,
        .prepare = prepare_menu_slider,
    };
    register_options_slider(&mission_slider);
    register_options_slider(&menu_slider);
}


// `is_scaled_screen_size` returns whether the interface is scaled at `width` x `height`: a modern
// size, or the desktop size of the borderless window.
static bool is_scaled_screen_size(int width, int height) {
    return is_modern_screen_size(width, height) || is_borderless_screen_size(width, height);
}


// `hook_create_context` stops the scaling while the game creates the Direct3D context, and starts
// it again on the new context when it has a scaled screen size (`is_scaled_screen_size`).
static HRESULT THISCALL hook_create_context(void *renderer, int first_argument,
                                            int second_argument) {
    // The renderer gets the screen size back first. Otherwise, the game would create the context
    // at the smaller game screen size. A size that the game set itself stays as it is.
    bool is_game_width = read_int(renderer, RENDERER_WIDTH) == game_width;
    bool is_game_screen = is_game_width && read_int(renderer, RENDERER_HEIGHT) == game_height;
    if (is_scaled && is_game_screen)
        set_renderer_size(renderer, screen_width, screen_height);
    is_scaled = false;
    is_screen_started = false;

    HRESULT result = original_create_context(renderer, first_argument, second_argument);
    int width = read_int(renderer, RENDERER_WIDTH);
    int height = read_int(renderer, RENDERER_HEIGHT);
    if (SUCCEEDED(result) && is_scaled_screen_size(width, height))
        start_game_screen(renderer);
    return result;
}


// `hook_blit_image` replaces the game's image copy with a DirectDraw copy that stretches the image
// from its game screen area to the matching screen area.
static void THISCALL hook_blit_image(void *renderer, const void *image) {
    if (!is_scaled) {
        original_blit_image(renderer, image);
        return;
    }

    // Find the render target and the texture surface of the image.
    void *context = read_pointer(renderer, RENDERER_CONTEXT);
    void *const *context_vtable = read_pointer(context, 0);
    GetTargetSurfaceFunction get_target_surface =
        (GetTargetSurfaceFunction)context_vtable[CONTEXT_TARGET_SURFACE_SLOT];
    IDirectDrawSurface7 *target = get_target_surface(context, TARGET_SURFACE_INDEX);
    const void *texture = read_pointer(image, IMAGE_TEXTURE);
    const void *surface_owner = read_pointer(texture, TEXTURE_SURFACE_OWNER);
    IDirectDrawSurface7 *source = read_pointer(surface_owner, OWNER_SURFACE);

    // The bottom edge of the copied texture area stops one row above the game screen height.
    // TODO: confirm why the texture area is limited by the game screen height.
    int source_x = read_int(image, IMAGE_SOURCE_X);
    int source_y = read_int(image, IMAGE_SOURCE_Y);
    RECT source_area = {
        .left = source_x,
        .top = source_y,
        .right = source_x + read_int(image, IMAGE_WIDTH),
        .bottom = source_y + read_int(image, IMAGE_HEIGHT),
    };
    if (source_area.bottom > game_height - 1)
        source_area.bottom = game_height - 1;

    // The target area has the size of the copied area, scaled with its position on the layout.
    LONG left = read_int(image, IMAGE_X);
    LONG top = read_int(image, IMAGE_Y);
    RECT target_area = {
        .left = scale_x(left),
        .top = scale_y(top),
        .right = scale_x(left + source_area.right - source_area.left),
        .bottom = scale_y(top + source_area.bottom - source_area.top),
    };
    HRESULT result =
        target->lpVtbl->Blt(target, &target_area, source, &source_area, DDBLT_WAIT, NULL);
    if (FAILED(result))
        write_log("ui scale: image copy failed (0x%08lx)", (unsigned long)result);
}


// `hook_movie_blt` stretches a movie frame copy from its game screen area to the matching screen
// area. It replaces the `Blt` method of the movie's target surface only during
// `hook_show_movie_frame()`.
static HRESULT WINAPI hook_movie_blt(IDirectDrawSurface7 *surface, RECT *target_area,
                                     IDirectDrawSurface7 *source, RECT *source_area,
                                     DWORD flags, DDBLTFX *effects) {
    RECT screen_area;
    bool is_game_area = target_area && is_in_game_screen(target_area->left, target_area->top,
                                                         target_area->right, target_area->bottom);
    if (is_game_area) {
        screen_area.left = scale_x(target_area->left);
        screen_area.top = scale_y(target_area->top);
        screen_area.right = scale_x(target_area->right);
        screen_area.bottom = scale_y(target_area->bottom);
        target_area = &screen_area;
    }
    return original_movie_blt(surface, target_area, source, source_area, flags, effects);
}


// `write_method` overwrites one vtable entry, and returns whether the write worked.
static bool write_method(void **entry, void *method) {
    return write_protected(entry, &method, sizeof *entry);
}


// `hook_show_movie_frame` shows a movie frame with `hook_movie_blt()` in place of the target
// surface's `Blt` method. The vtable is shared by other surfaces of the same class. Left in place,
// the hook would also scale copies that are not movie frames.
static bool THISCALL hook_show_movie_frame(void *movie) {
    if (!is_scaled)
        return original_show_movie_frame(movie);
    IDirectDrawSurface7 *target = read_pointer(movie, MOVIE_TARGET_SURFACE);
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
    if (!renderer || read_pointer(renderer, 0) != (void *)D3DX_RENDERER_VTABLE)
        return false;
    int width = read_int(renderer, RENDERER_WIDTH);
    return is_scaled_screen_size(width, read_int(renderer, RENDERER_HEIGHT));
}


// `install_ui_scale_hook` installs the hooks that scale the interface. The context hook is
// required; the image and movie hooks each scale one kind of drawing. A `ui_scale_factor` of 0
// stands for "off".
void install_ui_scale_hook(InstallHookFunction install_hook, const ModConfig *config) {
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
        write_log("hook of the D3DX context failed: the interface keeps its size");
        return;
    }
    original_blit_image = install_hook(BLIT_IMAGE_ADDRESS, BLIT_IMAGE_STOLEN_BYTES,
                                       (const void *)hook_blit_image);
    if (!original_blit_image)
        write_log("hook of the image copy failed: copied images keep their size");
    original_show_movie_frame = install_hook(SHOW_MOVIE_FRAME_ADDRESS,
                                             SHOW_MOVIE_FRAME_STOLEN_BYTES,
                                             (const void *)hook_show_movie_frame);
    if (!original_show_movie_frame)
        write_log("hook of the movie frames failed: movies keep their size");
    original_session_init = install_hook(SESSION_INIT_ADDRESS, SESSION_INIT_STOLEN_BYTES,
                                         (const void *)hook_session_init);
    original_session_destroy = install_hook(SESSION_DESTROY_ADDRESS, SESSION_DESTROY_STOLEN_BYTES,
                                            (const void *)hook_session_destroy);
    if (original_session_init && original_session_destroy) {
        register_scale_sliders();
    } else {
        configured_menu_scale = 0;
        write_log("hook of the client session failed: menus keep the ui_scale size, and the "
                  "options have no scale sliders");
    }
    is_options_open = read_pointer((const void *)MENU_COPY_POINTER_ADDRESS, 0) != NULL;
    is_close_pending = false;
    original_change_dialog = install_hook(CHANGE_DIALOG_ADDRESS, CHANGE_DIALOG_STOLEN_BYTES,
                                          (const void *)hook_change_dialog);
    original_manager_update = install_hook(MANAGER_UPDATE_ADDRESS, MANAGER_UPDATE_STOLEN_BYTES,
                                           (const void *)hook_manager_update);
    if (!original_change_dialog || !original_manager_update)
        write_log("hook of the dialog change or the menu update failed: the options during a "
                  "mission keep the ui_scale size");

    // A core that loads during a game finds the context already created. The context hook would
    // not start the scaling before the game creates a new context.
    is_load_check_pending = true;
}


// `note_ui_scale_frame` starts the scaling at the first frame after the core loads, when the
// screen already has a modern size.
void note_ui_scale_frame(void) {
    if (!is_load_check_pending)
        return;
    is_load_check_pending = false;

    void *renderer = read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    if (!is_screen_started && is_scaled_screen_renderer(renderer))
        start_game_screen(renderer);
}


// `read_screen_size` reads the screen size in pixels. While the interface is scaled, the renderer
// holds the game screen size instead.
void read_screen_size(const void *renderer, int *width, int *height) {
    if (is_scaled) {
        *width = screen_width;
        *height = screen_height;
        return;
    }
    *width = read_int(renderer, RENDERER_WIDTH);
    *height = read_int(renderer, RENDERER_HEIGHT);
}


// `stop_ui_scale` gives the renderer and the in-game interface the screen size back, and restores
// the device methods before the core unloads. Otherwise, the device vtable would point to hooks
// in the unloaded core, and the in-game interface would keep the places of the scaled layout.
void stop_ui_scale(void) {
    void *renderer = read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    void *game_interface = find_ingame_interface();
    if (is_scaled && renderer) {
        set_layout_size(renderer, screen_width, screen_height);
        if (game_interface)
            relayout_ingame_interface(game_interface, screen_width, screen_height);
    }
    is_scaled = false;
    unpatch_device();
}
