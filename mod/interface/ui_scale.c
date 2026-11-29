// Interface scale: at the modern screen sizes of `resolution.c`, the game lays out its interface
// in a smaller "game screen", the screen size divided by the `ui_scale` factor. The hooks below
// stretch each 2D drawing from game screen coordinates to screen pixels: screen-space vertices,
// viewports, cleared rectangles, image copies and movie frames. The 3D view is drawn through the
// scaled viewport and keeps every screen pixel.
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

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "game_object.h"

#define THISCALL __attribute__((thiscall))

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

// The `ui_scale` factor from gcmod.ini, before `start_game_screen()` limits it.
static float configured_scale;
static CreateContextFunction original_create_context;
static BlitImageFunction original_blit_image;
static ShowMovieFrameFunction original_show_movie_frame;
static SurfaceBltFunction original_movie_blt;

// `is_scaled` is set while the renderer holds the game screen size as its layout size. While
// `is_load_check_pending` is set, the next frame still has to check whether a core that loaded
// during a game finds a modern screen.
static bool is_scaled;
static bool is_load_check_pending;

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
static void keep_device_hooks(void);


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
    void *screen_vertices = scale_screen_vertices(fvf, vertices, vertex_count);
    if (screen_vertices)
        vertices = screen_vertices;
    HRESULT result =
        original_draw_primitive(device, primitive_type, fvf, vertices, vertex_count, flags);
    keep_device_hooks();
    return result;
}


// `hook_draw_indexed_primitive` draws indexed screen-space vertices at screen pixel positions.
static HRESULT WINAPI hook_draw_indexed_primitive(IDirect3DDevice7 *device,
                                                  D3DPRIMITIVETYPE primitive_type, DWORD fvf,
                                                  void *vertices, DWORD vertex_count,
                                                  WORD *indices, DWORD index_count, DWORD flags) {
    void *screen_vertices = scale_screen_vertices(fvf, vertices, vertex_count);
    if (screen_vertices)
        vertices = screen_vertices;
    HRESULT result = original_draw_indexed_primitive(device, primitive_type, fvf, vertices,
                                                     vertex_count, indices, index_count, flags);
    keep_device_hooks();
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

    // More rectangles than the stack copy holds stay unscaled.
    bool has_rects = rects && rect_count > 0;
    if (!is_scaled || !has_rects || rect_count > MAX_CLEAR_RECTS)
        return original_clear(device, rect_count, rects, flags, color, z, stencil);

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
    return original_clear(device, rect_count, screen_rects, flags, color, z, stencil);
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
static void keep_device_hooks(void) {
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


// `set_layout_size` gives the interface a layout size: the renderer size that the game lays out
// in, the centered position of the 640x480 menu pages, and the cursor area.
static void set_layout_size(void *renderer, int width, int height) {
    write_int(renderer, RENDERER_WIDTH, width);
    write_int(renderer, RENDERER_HEIGHT, height);
    void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    write_float(settings, MENU_ORIGIN_X, (float)(width / 2 - MENU_WIDTH / 2));
    write_float(settings, MENU_ORIGIN_Y, (float)(height / 2 - MENU_HEIGHT / 2));
    void *mouse = read_pointer((const void *)MOUSE_POINTER_ADDRESS, 0);
    SetMouseAreaFunction set_mouse_area = (SetMouseAreaFunction)SET_MOUSE_AREA_ADDRESS;
    if (mouse)
        set_mouse_area(mouse, 0, 0, width, height);
}


// `start_game_screen` starts scaling the interface on a renderer whose layout size is still the
// screen size. It computes the game screen, hooks the device, and gives the layout that size.
static void start_game_screen(void *renderer) {
    screen_width = read_int(renderer, RENDERER_WIDTH);
    screen_height = read_int(renderer, RENDERER_HEIGHT);

    // A larger factor would leave the game screen smaller than the 640x480 menu pages.
    float scale = configured_scale;
    float width_limit = (float)screen_width / MENU_WIDTH;
    float height_limit = (float)screen_height / MENU_HEIGHT;
    float scale_limit = fminf(width_limit, height_limit);
    if (scale > scale_limit) {
        write_log("ui scale: %.2f would leave less than 640x480 at %dx%d; %.2f instead", scale,
                  screen_width, screen_height, scale_limit);
        scale = scale_limit;
    }

    // The factors come from the rounded game screen size. The scaled interface then fills the
    // screen exactly, with a factor for each axis.
    game_width = (int)lroundf(screen_width / scale);
    game_height = (int)lroundf(screen_height / scale);
    x_factor = (float)screen_width / game_width;
    y_factor = (float)screen_height / game_height;

    // Without the device hooks, the game would draw the smaller layout unscaled.
    patch_device(read_pointer(renderer, RENDERER_DEVICE));
    if (!patched_vtable)
        return;
    set_layout_size(renderer, game_width, game_height);
    is_scaled = true;
    write_log("ui scale: screen %dx%d, game screen %dx%d (scale %.2f)", screen_width,
              screen_height, game_width, game_height, scale);
}


// `hook_create_context` stops the scaling while the game creates the Direct3D context, and starts
// it again on the new context when it has a modern screen size.
static HRESULT THISCALL hook_create_context(void *renderer, int first_argument,
                                            int second_argument) {
    // The renderer gets the screen size back first. Otherwise, the game would create the context
    // at the smaller game screen size. A size that the game set itself stays as it is.
    bool is_game_width = read_int(renderer, RENDERER_WIDTH) == game_width;
    bool is_game_screen = is_game_width && read_int(renderer, RENDERER_HEIGHT) == game_height;
    if (is_scaled && is_game_screen) {
        write_int(renderer, RENDERER_WIDTH, screen_width);
        write_int(renderer, RENDERER_HEIGHT, screen_height);
    }
    is_scaled = false;

    HRESULT result = original_create_context(renderer, first_argument, second_argument);
    int width = read_int(renderer, RENDERER_WIDTH);
    int height = read_int(renderer, RENDERER_HEIGHT);
    if (SUCCEEDED(result) && is_modern_screen_size(width, height))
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


// `is_modern_screen_renderer` returns whether `renderer` is a D3DX renderer with a modern screen
// size.
static bool is_modern_screen_renderer(const void *renderer) {
    if (!renderer || read_pointer(renderer, 0) != (void *)D3DX_RENDERER_VTABLE)
        return false;
    int width = read_int(renderer, RENDERER_WIDTH);
    return is_modern_screen_size(width, read_int(renderer, RENDERER_HEIGHT));
}


// `install_ui_scale_hook` installs the hooks that scale the interface. The context hook is
// required; the image and movie hooks each scale one kind of drawing. A `ui_scale_factor` of 0
// stands for "off".
void install_ui_scale_hook(InstallHookFunction install_hook, const ModConfig *config) {
    if (!config->ui_scale_factor)
        return;

    // Only the modern sizes are scaled, and only `resolution.c` offers them.
    if (!config->is_modern_resolution_on) {
        write_log("ui scale: needs modern_resolution on; the interface keeps its size");
        return;
    }
    configured_scale = config->ui_scale_factor;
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
    if (!is_scaled && is_modern_screen_renderer(renderer))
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


// `scale_x_to_screen` converts a layout x coordinate to screen pixels.
int scale_x_to_screen(int x) {
    return is_scaled ? scale_x(x) : x;
}


// `scale_y_to_screen` converts a layout y coordinate to screen pixels.
int scale_y_to_screen(int y) {
    return is_scaled ? scale_y(y) : y;
}


// `stop_ui_scale` gives the interface the screen size back and restores the device methods before
// the core unloads. Otherwise, the device vtable would point to hooks in the unloaded core.
void stop_ui_scale(void) {
    void *renderer = read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    if (is_scaled && renderer)
        set_layout_size(renderer, screen_width, screen_height);
    is_scaled = false;
    unpatch_device();
}
