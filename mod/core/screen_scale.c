// Screen scale: while the interface is scaled, the game lays out its 2D drawing in a smaller
// "game screen". The Direct3D device hooks in this file stretch screen-space vertices, viewports,
// and cleared rectangles from game screen coordinates to screen pixels. The interface scale
// (ui_scale.c) sets both sizes, patches the device, and stretches image copies and movie frames.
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

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "profiler.h"
#include "screen_scale.h"
#include "game_object.h"

// Screen position in a vertex with the `D3DFVF_XYZRHW` format.
#define VERTEX_X 0
#define VERTEX_Y 4

#define MAX_CLEAR_RECTS 16                    // size of the stack copy in `hook_clear()`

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

// Screen size in pixels, game screen size, and screen pixels per game screen pixel.
static ScreenScale screen_scale;

// Buffer that receives the scaled copies of screen-space vertices, and its capacity in bytes.
static uint8_t *scaled_vertices;
static size_t scaled_vertices_size;

// The hooks below replace methods in the Direct3D device vtable `patched_vtable`, and call the
// `original_*` methods.
static IDirect3DDevice7Vtbl *patched_vtable;
static DrawPrimitiveFunction original_draw_primitive;
static DrawIndexedPrimitiveFunction original_draw_indexed_primitive;
static SetViewportFunction original_set_viewport;
static ClearFunction original_clear;


// `screen_scale_get` returns the current sizes and factors, for reading only.
const ScreenScale *screen_scale_get(void) {
    return &screen_scale;
}


// `screen_scale_set_size` stores the screen size in pixels. The factors are computed later, by
// `screen_scale_set_game_size`.
void screen_scale_set_size(int screen_width, int screen_height) {
    screen_scale.screen_width = screen_width;
    screen_scale.screen_height = screen_height;
}


// `screen_scale_set_game_size` stores the game screen size and computes the screen pixels per game
// screen pixel. It turns the scaling on only when the two sizes differ.
void screen_scale_set_game_size(int game_width, int game_height) {
    screen_scale.game_width = game_width;
    screen_scale.game_height = game_height;
    screen_scale.x_factor = (float)screen_scale.screen_width / (float)game_width;
    screen_scale.y_factor = (float)screen_scale.screen_height / (float)game_height;
    bool is_width_scaled = game_width != screen_scale.screen_width;
    screen_scale.is_scaled = is_width_scaled || game_height != screen_scale.screen_height;
}


// `screen_scale_clear` turns the scaling off. The hooks then pass every call through unchanged.
void screen_scale_clear(void) {
    screen_scale.is_scaled = false;
}


// `screen_scale_convert_x` converts a game screen x coordinate to screen pixels.
LONG screen_scale_convert_x(LONG x) {
    return MulDiv(x, screen_scale.screen_width, screen_scale.game_width);
}


// `screen_scale_convert_y` converts a game screen y coordinate to screen pixels.
LONG screen_scale_convert_y(LONG y) {
    return MulDiv(y, screen_scale.screen_height, screen_scale.game_height);
}


// `screen_scale_is_in_game_screen` returns whether a rectangle lies inside the game screen. The
// hooks scale only such rectangles. The D3DX context sets its own viewport and clears in screen
// pixels, and these larger rectangles stay as they are.
bool screen_scale_is_in_game_screen(LONG left, LONG top, LONG right, LONG bottom) {
    bool is_x_inside = left >= 0 && right <= screen_scale.game_width;
    return is_x_inside && top >= 0 && bottom <= screen_scale.game_height;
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
    int texture_count = (int)((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
    for (int stage_index = 0; stage_index < texture_count; stage_index++) {
        int field_shift = COORDINATE_FORMAT_SHIFT + COORDINATE_FORMAT_BITS * stage_index;
        int format = (int)((fvf >> (DWORD)field_shift) & COORDINATE_FORMAT_MASK);
        size += COORDINATE_SIZES[format];
    }
    return size;
}


// `scale_screen_vertices` returns a copy of screen-space (`D3DFVF_XYZRHW`) vertices with their
// positions scaled to screen pixels, or NULL when the vertices need no scaling or the copy fails.
// Other vertices go through the scaled viewport. The game's vertex array stays unchanged.
static void *scale_screen_vertices(DWORD fvf, const void *vertices, DWORD vertex_count) {
    bool is_screen_position = (fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW;
    if (!screen_scale.is_scaled || !is_screen_position || !vertices)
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
        gc_write_float(vertex, VERTEX_X, gc_read_float(vertex, VERTEX_X) * screen_scale.x_factor);
        gc_write_float(vertex, VERTEX_Y, gc_read_float(vertex, VERTEX_Y) * screen_scale.y_factor);
    }
    return scaled_vertices;
}


// `hook_draw_primitive` draws screen-space vertices at screen pixel positions.
static HRESULT WINAPI hook_draw_primitive(IDirect3DDevice7 *device,
                                          D3DPRIMITIVETYPE primitive_type, DWORD fvf,
                                          void *vertices, DWORD vertex_count, DWORD flags) {
    double profile_start = profiler_now();
    void *screen_vertices = scale_screen_vertices(fvf, vertices, vertex_count);
    if (screen_vertices)
        vertices = screen_vertices;
    HRESULT result =
        original_draw_primitive(device, primitive_type, fvf, vertices, vertex_count, flags);
    screen_scale_keep_device_hooks();
    profiler_add(PROFILE_DRAW_CALLS, profile_start);
    return result;
}


// `hook_draw_indexed_primitive` draws indexed screen-space vertices at screen pixel positions.
static HRESULT WINAPI hook_draw_indexed_primitive(IDirect3DDevice7 *device,
                                                  D3DPRIMITIVETYPE primitive_type, DWORD fvf,
                                                  void *vertices, DWORD vertex_count,
                                                  WORD *indices, DWORD index_count, DWORD flags) {
    double profile_start = profiler_now();
    void *screen_vertices = scale_screen_vertices(fvf, vertices, vertex_count);
    if (screen_vertices)
        vertices = screen_vertices;
    HRESULT result = original_draw_indexed_primitive(device, primitive_type, fvf, vertices,
                                                     vertex_count, indices, index_count, flags);
    screen_scale_keep_device_hooks();
    profiler_add(PROFILE_DRAW_CALLS, profile_start);
    return result;
}


// Code that builds many screen-space vertices calls `screen_scale_find_vertex_factors` and applies
// the factors itself. The grass draw sends about 90000 such vertices per frame, and would
// otherwise pay for the per-draw copy in `scale_screen_vertices`.
void screen_scale_find_vertex_factors(float *x_scale, float *y_scale) {
    *x_scale = screen_scale.is_scaled ? screen_scale.x_factor : 1;
    *y_scale = screen_scale.is_scaled ? screen_scale.y_factor : 1;
}


// `screen_scale_draw_prescaled_indexed_primitive` calls the method that the hook wraps, and still
// keeps the hooks in place and counts the draw time. On W_MISSION8, the grass draw took 0.27 ms
// this way and 0.48 ms through the hook.
HRESULT screen_scale_draw_prescaled_indexed_primitive(IDirect3DDevice7 *device,
                                                      D3DPRIMITIVETYPE primitive_type, DWORD fvf,
                                                      void *vertices, DWORD vertex_count,
                                                      WORD *indices, DWORD index_count,
                                                      DWORD flags) {
    // A device without the hooks draws the vertices unchanged through its own vtable.
    bool is_hooked = device->lpVtbl == patched_vtable && original_draw_indexed_primitive;
    if (!is_hooked)
        return device->lpVtbl->DrawIndexedPrimitive(device, primitive_type, fvf, vertices,
                                                    vertex_count, indices, index_count, flags);

    // Through the hook, the vertices would be copied and stretched a second time.
    double profile_start = profiler_now();
    HRESULT result = original_draw_indexed_primitive(device, primitive_type, fvf, vertices,
                                                     vertex_count, indices, index_count, flags);
    screen_scale_keep_device_hooks();
    profiler_add(PROFILE_DRAW_CALLS, profile_start);
    return result;
}


// `hook_set_viewport` stretches a viewport inside the game screen to the matching screen area.
// The 3D view then fills it at the full screen resolution.
static HRESULT WINAPI hook_set_viewport(IDirect3DDevice7 *device, D3DVIEWPORT7 *viewport) {
    // Other viewports, such as the full-screen one of the D3DX context, are passed unchanged.
    D3DVIEWPORT7 screen_viewport;
    D3DVIEWPORT7 *used_viewport = viewport;
    if (screen_scale.is_scaled && viewport) {
        LONG left = (LONG)viewport->dwX;
        LONG top = (LONG)viewport->dwY;
        LONG right = left + (LONG)viewport->dwWidth;
        LONG bottom = top + (LONG)viewport->dwHeight;

        if (screen_scale_is_in_game_screen(left, top, right, bottom)) {
            LONG screen_left = screen_scale_convert_x(left);
            LONG screen_top = screen_scale_convert_y(top);
            LONG screen_right = screen_scale_convert_x(right);
            LONG screen_bottom = screen_scale_convert_y(bottom);
            screen_viewport = *viewport;
            screen_viewport.dwX = (DWORD)screen_left;
            screen_viewport.dwY = (DWORD)screen_top;
            screen_viewport.dwWidth = (DWORD)(screen_right - screen_left);
            screen_viewport.dwHeight = (DWORD)(screen_bottom - screen_top);
            used_viewport = &screen_viewport;
        }
    }

    // Set the viewport, then put back any hooks that other code replaced.
    HRESULT result = original_set_viewport(device, used_viewport);
    screen_scale_keep_device_hooks();
    return result;
}


// `hook_clear` clears the screen areas that match the game screen rectangles. A clear without
// rectangles covers the whole target and needs no scaling.
static HRESULT WINAPI hook_clear(IDirect3DDevice7 *device, DWORD rect_count, D3DRECT *rects,
                                 DWORD flags, D3DCOLOR color, D3DVALUE z, DWORD stencil) {
    // The game clears at the start of each frame. This call puts the hooks back once per frame.
    screen_scale_keep_device_hooks();
    double profile_start = profiler_now();

    // More rectangles than the stack copy holds stay unscaled.
    bool has_rects = rects && rect_count > 0;
    if (!screen_scale.is_scaled || !has_rects || rect_count > MAX_CLEAR_RECTS) {
        HRESULT result = original_clear(device, rect_count, rects, flags, color, z, stencil);
        profiler_add(PROFILE_CLEAR, profile_start);
        return result;
    }

    // Rectangles outside the game screen are already in screen pixels and are copied unchanged.
    D3DRECT screen_rects[MAX_CLEAR_RECTS];
    for (DWORD rect_index = 0; rect_index < rect_count; rect_index++) {
        const D3DRECT *rect = &rects[rect_index];
        D3DRECT *screen_rect = &screen_rects[rect_index];
        *screen_rect = *rect;
        if (!screen_scale_is_in_game_screen(rect->x1, rect->y1, rect->x2, rect->y2))
            continue;
        screen_rect->x1 = screen_scale_convert_x(rect->x1);
        screen_rect->y1 = screen_scale_convert_y(rect->y1);
        screen_rect->x2 = screen_scale_convert_x(rect->x2);
        screen_rect->y2 = screen_scale_convert_y(rect->y2);
    }
    HRESULT result = original_clear(device, rect_count, screen_rects, flags, color, z, stencil);
    profiler_add(PROFILE_CLEAR, profile_start);
    return result;
}


// `screen_scale_write_protected` copies `byte_count` bytes into memory that is not writable by
// default, such as a vtable, then restores its page protection. It returns whether the protection
// change worked.
bool screen_scale_write_protected(void *target, const void *source, size_t byte_count) {
    DWORD old_protection;
    if (!VirtualProtect(target, byte_count, PAGE_READWRITE, &old_protection))
        return false;
    memcpy(target, source, byte_count);
    VirtualProtect(target, byte_count, old_protection, &old_protection);
    return true;
}


// `write_vtable` overwrites a whole device vtable, and returns whether the write worked.
static bool write_vtable(IDirect3DDevice7Vtbl *vtable, const IDirect3DDevice7Vtbl *methods) {
    return screen_scale_write_protected(vtable, methods, sizeof *vtable);
}


// `set_hook_methods` puts the four device hooks into a copy of the device vtable.
static void set_hook_methods(IDirect3DDevice7Vtbl *methods) {
    methods->DrawPrimitive = hook_draw_primitive;
    methods->DrawIndexedPrimitive = hook_draw_indexed_primitive;
    methods->SetViewport = hook_set_viewport;
    methods->Clear = hook_clear;
}


// `screen_scale_keep_device_hooks` keeps the replacing methods as the ones that the hooks call.
// In game, the Direct3D runtime replaced `DrawPrimitive` right after the first draw. Without
// this function, the scaling would then end.
void screen_scale_keep_device_hooks(void) {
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


// `screen_scale_unpatch_device` writes the original methods back into the device vtable. When the
// write fails, `patched_vtable` stays set and a later call can try again.
void screen_scale_unpatch_device(void) {
    if (!patched_vtable)
        return;

    // Restore the original methods in a vtable copy, then write the copy back.
    IDirect3DDevice7Vtbl methods = *patched_vtable;
    methods.DrawPrimitive = original_draw_primitive;
    methods.DrawIndexedPrimitive = original_draw_indexed_primitive;
    methods.SetViewport = original_set_viewport;
    methods.Clear = original_clear;
    if (!write_vtable(patched_vtable, &methods)) {
        mod_write_log("screen_scale: cannot restore the methods of the Direct3D device");
        return;
    }
    patched_vtable = NULL;
}


// `screen_scale_patch_device` replaces the draw, viewport, and clear methods in the vtable of
// `device`, and returns whether the vtable holds the hooks. The vtable is shared by every device
// object of its class, and the hooks stay in place for each one.
bool screen_scale_patch_device(IDirect3DDevice7 *device) {
    if (device->lpVtbl == patched_vtable)
        return true;

    // A vtable patched earlier gets its original methods back first.
    screen_scale_unpatch_device();

    // Keep the current methods for the hooks to call, then write the hooks into the vtable.
    IDirect3DDevice7Vtbl methods = *device->lpVtbl;
    original_draw_primitive = methods.DrawPrimitive;
    original_draw_indexed_primitive = methods.DrawIndexedPrimitive;
    original_set_viewport = methods.SetViewport;
    original_clear = methods.Clear;
    set_hook_methods(&methods);
    if (!write_vtable(device->lpVtbl, &methods)) {
        mod_write_log("screen_scale: cannot change the methods of the Direct3D device");
        return false;
    }
    patched_vtable = device->lpVtbl;
    return true;
}
