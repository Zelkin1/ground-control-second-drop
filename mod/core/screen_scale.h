#ifndef SCREEN_SCALE_H
#define SCREEN_SCALE_H

// While the interface is scaled, the game lays out its 2D drawing in a smaller game screen. The
// screen scale (screen_scale.c) hooks the Direct3D device and stretches screen-space draws from
// game screen coordinates to screen pixels. The interface scale (ui_scale.c) sets both sizes and
// patches the device. Code that draws screen-space vertices itself uses
// `screen_scale_find_vertex_factors` and `screen_scale_draw_prescaled_indexed_primitive`.

#include <stdbool.h>
#include <stddef.h>
#include <windows.h>
#include <d3d.h>

// Screen size in pixels, game screen size, and screen pixels per game screen pixel along x and y.
typedef struct {
    bool is_scaled;        // the scaling is on, and the two sizes differ
    int screen_width;
    int screen_height;
    int game_width;
    int game_height;
    float x_factor;        // `screen_width` / `game_width`
    float y_factor;        // `screen_height` / `game_height`
} ScreenScale;

// `screen_scale_get` returns the current sizes and factors. Callers only read them.
const ScreenScale *screen_scale_get(void);

// `screen_scale_set_size` stores the screen size in pixels. Call `screen_scale_set_game_size`
// afterward; it computes the factors.
void screen_scale_set_size(int screen_width, int screen_height);

// `screen_scale_set_game_size` stores the game screen size and computes the factors. It turns the
// scaling on only when the game screen size differs from the screen size.
void screen_scale_set_game_size(int game_width, int game_height);

// `screen_scale_clear` turns the scaling off. The device hooks then pass every call through
// unchanged.
void screen_scale_clear(void);

// `screen_scale_convert_x` and `screen_scale_convert_y` convert a game screen coordinate to screen
// pixels.
LONG screen_scale_convert_x(LONG x);
LONG screen_scale_convert_y(LONG y);

// `screen_scale_is_in_game_screen` returns whether the rectangle from (`left`, `top`) to (`right`,
// `bottom`) lies inside the game screen. The device hooks scale only such rectangles.
bool screen_scale_is_in_game_screen(LONG left, LONG top, LONG right, LONG bottom);

// `screen_scale_write_protected` copies `byte_count` bytes from `source` to `target` in memory
// that is not writable by default, such as a vtable, and then restores the page protection. It
// returns false when the protection change fails.
bool screen_scale_write_protected(void *target, const void *source, size_t byte_count);

// `screen_scale_patch_device` puts the draw, viewport, and clear hooks into the vtable of
// `device`, and returns whether the vtable holds them. Every device object of the class shares
// this vtable. A vtable patched earlier gets its original methods back first.
bool screen_scale_patch_device(IDirect3DDevice7 *device);

// `screen_scale_unpatch_device` writes the original methods back into the patched vtable. When the
// write fails, the hooks stay in place and a later call can try again.
void screen_scale_unpatch_device(void);

// `screen_scale_find_vertex_factors` writes the factors that convert game screen x and y
// coordinates to screen pixels in `x_scale` and `y_scale`, or 1 and 1 while the interface is not
// scaled.
void screen_scale_find_vertex_factors(float *x_scale, float *y_scale);

// `screen_scale_draw_prescaled_indexed_primitive` calls `DrawIndexedPrimitive` of `device` without
// the vertex stretch of the device hooks, and takes the same arguments. The vertices must
// already be in screen pixels (`screen_scale_find_vertex_factors`). Returns the result of the
// draw.
HRESULT screen_scale_draw_prescaled_indexed_primitive(IDirect3DDevice7 *device,
                                                      D3DPRIMITIVETYPE primitive_type, DWORD fvf,
                                                      void *vertices, DWORD vertex_count,
                                                      WORD *indices, DWORD index_count,
                                                      DWORD flags);

// `screen_scale_keep_device_hooks` writes the device hooks back into the patched vtable when other
// code replaced some of them; the hooks then call the replacing methods. Code that calls device
// methods past the hooks calls it afterward. It does nothing before the patch.
void screen_scale_keep_device_hooks(void);

#endif
