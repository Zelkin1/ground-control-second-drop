#ifndef UI_SCALE_H
#define UI_SCALE_H

// Code that draws screen-space vertices itself uses these functions of the interface scale
// (ui_scale.c).

#include <windows.h>
#include <d3d.h>

// `find_screen_vertex_scale` writes the factors that convert game screen x and y coordinates to
// screen pixels in `x_scale` and `y_scale`, or 1 and 1 while the interface is not scaled.
void find_screen_vertex_scale(float *x_scale, float *y_scale);

// `draw_prescaled_indexed_primitive` calls `DrawIndexedPrimitive` of `device` without the vertex
// stretch of the interface scale, and takes the same arguments. The vertices must already be in
// screen pixels (`find_screen_vertex_scale`). Returns the result of the draw.
HRESULT draw_prescaled_indexed_primitive(IDirect3DDevice7 *device, D3DPRIMITIVETYPE primitive_type,
                                      DWORD fvf, void *vertices, DWORD vertex_count, WORD *indices,
                                      DWORD index_count, DWORD flags);

// `keep_device_hooks` writes the device hooks of the interface scale back into the patched device
// vtable when other code replaced some of them; the hooks then call the replacing methods. Code
// that calls device methods past the hooks calls it afterward. It does nothing before the patch.
void keep_device_hooks(void);

#endif
