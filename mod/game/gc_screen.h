#ifndef GC_SCREEN_H
#define GC_SCREEN_H

// This header holds the gc.exe addresses of the screen, renderer, and movie functions, and the
// field offsets in the D3DX renderer, in bytes from the object start. A `*_STOLEN_BYTES` value is
// the length of the whole instructions that a hook overwrites at the start of the function.

// Game functions:
// - The main loop (in `WinMain`, 0x404210) calls the video menu apply at each iteration while the
//   renderer is active. After a change of the menu choices, it creates the D3DX context again at
//   the new size.
// - `SHOW_MOVIE_FRAME_ADDRESS` shows one movie frame on the movie's target surface.
// - The D3DX renderer constructor runs before the first screen is shown.
// - `SET_RENDERER_SIZE_ADDRESS` sets the renderer screen size, also for the first screen.
// - `CREATE_CONTEXT_ADDRESS` creates the Direct3D context of the D3DX renderer for its current
//   screen size.
// - The video page builder sets the upper end of the terrain detail slider with the float operand
//   of `mov dword ptr [edi + 0x54], 500.0` at `TERRAIN_DETAIL_MAX_ADDRESS`.
#define APPLY_VIDEO_MENU_ADDRESS 0x403f20
#define APPLY_VIDEO_MENU_STOLEN_BYTES 6
#define DESTROY_MOVIE_ADDRESS 0x418460
#define SHOW_MOVIE_FRAME_ADDRESS 0x4189c0
#define SHOW_MOVIE_FRAME_STOLEN_BYTES 6
#define CREATE_RENDERER_ADDRESS 0x431cd0
#define CREATE_RENDERER_STOLEN_BYTES 5
#define SET_RENDERER_SIZE_ADDRESS 0x431eb0
#define SET_RENDERER_SIZE_STOLEN_BYTES 8
#define CREATE_CONTEXT_ADDRESS 0x431ed0
#define CREATE_CONTEXT_STOLEN_BYTES 6
#define TERRAIN_DETAIL_MAX_ADDRESS 0x47e54a

// Pointer to the game renderer, and the D3DX renderer fields. `RENDERER_WIDTH` and
// `RENDERER_HEIGHT` hold the layout size. While ui_scale.c scales the interface, it sets this size
// below the screen size.
#define RENDERER_POINTER_ADDRESS 0x6a8090
// Only the D3DX renderer has this vtable; the software renderer has its own.
#define D3DX_RENDERER_VTABLE 0x611588
#define RENDERER_WIDTH 0x1c
#define RENDERER_HEIGHT 0x20
#define RENDERER_DEVICE 0x40        // `IDirect3DDevice7`, NULL after a failed device creation

#endif
