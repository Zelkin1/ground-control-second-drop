#ifndef FRAME_DC_H
#define FRAME_DC_H

// These functions give GDI access to the render buffer of the frame that the game is about to
// show. Mod code draws text or reads the picture through them.

#include <stdbool.h>
#include <windows.h>

// A GDI device context opened on the render buffer.
typedef struct {
    void *surface;                              // render buffer, an `IDirectDrawSurface7`
    HDC dc;
} FrameDc;

// `open_frame_dc` opens a device context on the render buffer of `context`, the D3DX context
// (`CD3duContext`) passed to `note_frame_shown`. It returns false when there is no render
// buffer or `GetDC` fails; `frame` must then not be closed.
// DirectDraw keeps the surface locked while the device context is open, and other drawing to it
// would fail. Call `close_frame_dc` in the same frame.
bool open_frame_dc(void *context, FrameDc *frame);

// `close_frame_dc` releases a device context that `open_frame_dc` opened.
void close_frame_dc(const FrameDc *frame);

#endif
