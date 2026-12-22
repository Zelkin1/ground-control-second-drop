// While the interface is scaled, the game lays out its 2D drawing in a smaller game screen. The
// screen scale (screen_scale.cpp) hooks the Direct3D device and stretches screen-space draws from
// game screen coordinates to screen pixels. The interface scale (ui_scale.cpp) gives it both sizes
// and has it patch the device. Code that draws many vertices that need no stretch, such as the
// world-space vertices of the grass, draws them with `scale::drawPrescaledIndexedPrimitive`, which
// skips the vertex copy made by the hooks.
#pragma once

#include <tuple>
#include <windows.h>
#include <d3d.h>

namespace scale {

// Screen size in pixels, game screen size, and screen pixels per game screen pixel along x and y.
struct ScreenScaling_ {
    bool isScaled;        // the scaling is on, and the two sizes differ
    int screenWidth;
    int screenHeight;
    int gameScreenWidth;
    int gameScreenHeight;
    float xFactor;        // `screenWidth` / `gameScreenWidth`
    float yFactor;        // `screenHeight` / `gameScreenHeight`
};

// `scale::getScaling` returns the sizes and factors in use.
const ScreenScaling_ &getScaling();

// `scale::readScreenSize` returns the width and height of the screen in pixels, also while the
// interface is scaled and `renderer` holds the smaller game screen size.
std::tuple<int, int> readScreenSize(const void *renderer);

// `scale::setGameSize` stores the game screen size and computes the factors from the screen size
// given to `scale::patchDevice`. It turns the scaling on when the two sizes differ, else off.
void setGameSize(int width, int height);

// `scale::stopScaling` makes the device hooks pass every call unchanged, until the next
// `scale::setGameSize`. The hooks stay in the device vtable.
void stopScaling();

// `scale::isInGameScreen` returns whether the rectangle from (`left`, `top`) to (`right`,
// `bottom`) lies inside the game screen. The device hooks scale only such rectangles.
bool isInGameScreen(int left, int top, int right, int bottom);

// `scale::patchDevice` hooks the draw, viewport, and clear methods of the class of `Device`, which
// draws on a screen of the given size in pixels, and returns whether its vtable holds the hooks.
[[nodiscard]] bool patchDevice(IDirect3DDevice7 *Device, int screenWidth, int screenHeight);

// `scale::unpatchDevice` stops the scaling and writes the original methods back into the vtable.
// A failed write is logged and leaves the hooks there, and a later call can try again.
void unpatchDevice();

// `scale::drawPrescaledIndexedPrimitive` calls `DrawIndexedPrimitive` without the vertex stretch
// of the hooks: for world-space vertices, or screen-space vertices already in screen pixels.
void drawPrescaledIndexedPrimitive(IDirect3DDevice7 *Device,
                                   D3DPRIMITIVETYPE type,
                                   DWORD vertexFormat,
                                   void *vertices,
                                   DWORD vertexCount,
                                   WORD *indices,
                                   DWORD indexCount,
                                   DWORD flags);

// `scale::setPrescaledViewport` calls `SetViewport` without the stretch of the hooks, for a
// viewport already in screen pixels, such as one read back after the hooked `SetViewport`.
void setPrescaledViewport(IDirect3DDevice7 *Device, D3DVIEWPORT7 *Viewport);

// `scale::keepDeviceHooks` stores the methods that replaced hooks in the patched vtable, for the
// hooks to call, and writes the hooks back. Code that skips the hooks calls it afterward.
void keepDeviceHooks();

}
