# gc_screen.h

This header holds the gc.exe addresses and types of the screen, renderer, and movie functions, the D3DX renderer vtable slots, and the field offsets in the D3DX renderer, its D3DX context, and the movie, in bytes from the object start. A `*StolenBytes` value is the length of the whole instructions that a hook overwrites at the start of the function.

- DirectX types of the renderer and context fields, defined in ddraw.h and d3d.h:
  - `IDirectDrawSurface7`
  - `IDirect3DDevice7`

- `applyVideoMenuAddress`, `applyVideoMenuStolenBytes`: video menu apply, which the main loop (in `WinMain`, 0x404210) calls at each iteration while the renderer is active. After a change of the menu choices, the apply creates the D3DX context again at the new size.
- `destroyMovieAddress`: skips and frees a movie; the game then deletes the movie object with `operator delete` (docs/game/screen.md, "Start-up movies").
- `showMovieFrameAddress`, `showMovieFrameStolenBytes`: shows one movie frame on the movie's target surface.
- `createRendererAddress`, `createRendererStolenBytes`: D3DX renderer constructor, which runs before the first screen is shown.
- `setRendererSizeAddress`, `setRendererSizeStolenBytes`: sets the renderer screen size, also for the first screen.
- `createContextAddress`, `createContextStolenBytes`: creates the Direct3D context of the D3DX renderer for its current screen size.
- `terrainDetailMaxAddress`: start of `mov dword ptr [edi + 0x54], 500.0`, the instruction with which the video page builder sets the upper end of the terrain detail slider.
- `terrainDetailMaxCode`: the 7 bytes of that instruction, with the float in little-endian order

- `ApplyVideoMenuFunction`: video menu apply (cdecl, no arguments). TODO: confirm what its result means.

- `DestroyMovieFunction`: movie skip and free (`destroyMovieAddress`)
- `ShowMovieFrameFunction`: movie frame display (`showMovieFrameAddress`). TODO: confirm what the frame result means.

- `CreateRendererFunction`: type of the D3DX renderer constructor (`createRendererAddress`).

- `CreateContextFunction`: context creation (`createContextAddress`). TODO: confirm the meaning of its two arguments.

- `movieTargetSurface`: movie field that points to the DirectDraw surface that receives the movie frames.
- `rendererPointerAddress`: pointer to the game renderer
- `d3dxRendererVtableAddress`: only the D3DX renderer has this vtable; the software renderer has its own.
- D3DX renderer fields. The window fields come from the base renderer (0x4293e0):
  - `rendererWindow`: window of the renderer
  - `rendererIsWindowed`: windowed context, or full screen when 0
  - `rendererWindowX`: x of the window position that slot 3 moves the window to
  - `rendererWindowY`: y of that window position
  - `rendererWidth`: layout width, which ui_scale.cpp sets below the screen width while it scales the interface
  - `rendererHeight`: layout height, set in the same way
  - `rendererDevice`: Direct3D device, or `nullptr` after a failed device creation
  - `rendererContext`: D3DX context
- D3DX renderer vtable slots. The size setter (slot 2) calls slot 3, which creates the context:
  - `releaseContextSlot`: context release
  - `setSizeSlot`: size setter
- `sizeChangeFlag`: size setter flag of a change after the first screen

- `Renderer_`, `Renderer_::device`: D3DX renderer, with the field of `rendererDevice` (README.md, "Game object structs").

- `ReleaseContextFunction`: context release (slot 1) of the D3DX renderer
- `SetSizeFunction`: size setter (slot 2) of the D3DX renderer; `flag` is `sizeChangeFlag` or 0

- `contextPrimarySurface`: primary surface of the D3DX context (`CD3duContext`). After the core frame event returns, `CD3duContext::UpdateFrame` (0x4085c4) shows the frame on it with `Flip` or `Blt`.
- `contextRenderBuffer`: render buffer: the surface of the frame that the D3DX context is about to show (docs/game/drawing.md, "Frame end: `CD3duContext::UpdateFrame`").
- `contextTargetSurfaceSlot`: D3DX context method that returns a render target surface
- `targetSurfaceIndex`: index of the main target

- `GetTargetSurfaceFunction`: call form of the `contextTargetSurfaceSlot` method: WINAPI, with the context and the surface index.

- `gc::destroyMovie` calls the movie skip and free function on `movie`, as the game does when the player skips a movie. The caller then deletes the movie object.

- `gc::readRenderer` returns the game renderer, D3DX or software, read at each call because a device change replaces it.

- `gc::getTargetSurface` returns the main render target surface of the D3DX context `context`.

- `gc::releaseContext` releases the D3DX context of the D3DX renderer `renderer` (slot 1).

- `gc::setRendererSize` stores the size of the D3DX renderer `renderer` and creates its context again (slot 2), and returns the HRESULT of the creation; `flag` is `sizeChangeFlag` or 0.
