// Screen scale: while the interface is scaled, the game lays out its 2D drawing in a smaller
// "game screen". The Direct3D device hooks in this file stretch screen-space vertices, viewports,
// and cleared rectangles from game screen coordinates to screen pixels. The interface scale
// (ui_scale.cpp) sets both sizes, patches the device, and stretches image copies and movie frames.
//
//   Both start at the top left corner, with y growing downward:
//
//   game screen                      screen pixels
//   (0, 0)                           (0, 0)
//     +-------------+                  +--------------------------+
//     |  * (x, y)   |   stretched      |    * (x * xFactor,       |
//     |             |   -------->      |       y * yFactor)       |
//     +-------------+                  |                          |
//                  (gameScreenWidth,   +--------------------------+
//                   gameScreenHeight)             (screenWidth, screenHeight)

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <new>
#include <tuple>
#include <type_traits>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "profiler.h"
#include "screen_scale.h"
#include "directx_vtables.h"
#include "game_object.h"
#include "gc_screen.h"
#include "protected_memory.h"
#include "timer.h"

using namespace std;

namespace {

// Byte offsets of the x and y coordinates on the screen in a `D3DFVF_XYZRHW` vertex.
constexpr int vertexX = 0;
constexpr int vertexY = 4;
constexpr int maxClearRectangles = 16;        // size of the stack copy in `hookClear()`

// Copy of the method slots of an `IDirect3DDevice7` vtable, in the method order of d3d.h.
using DeviceVtable = array<void *, directx::deviceSlotCount>;

// Heap copy of the most recent screen-space vertices, stretched to screen pixels.
struct ScaledVertexCopy_ {
    uint8_t *vertices = nullptr;
    int byteCapacity = 0;
};

// Device methods that the hooks call: the ones that they replaced, or later replacements of them.
struct Originals_ {
    directx::DrawPrimitiveFunction drawPrimitive = nullptr;
    directx::DrawIndexedPrimitiveFunction drawIndexedPrimitive = nullptr;
    directx::SetViewportFunction setViewport = nullptr;
    directx::ClearFunction clear = nullptr;
};

constinit Originals_ Orig;
constinit ScaledVertexCopy_ ScaledVertexCopy;
constinit scale::ScreenScaling_ ScreenScaling = {};

// Direct3D device vtable that holds the hooks below, or `nullptr` while no vtable is patched.
void **PatchedVtable = nullptr;


// `getVertexSize` returns the byte count of one vertex in the flexible vertex format
// `vertexFormat`, from the fields that the format flags turn on, in Direct3D 7 order.
int getVertexSize(DWORD vertexFormat) {
    // Bytes per position format: none, `D3DFVF_XYZ`, `D3DFVF_XYZRHW`, then 1 to 5 blend weights.
    static constexpr int positionSizes[] = {0, 12, 16, 16, 20, 24, 28, 32};
    int positionFormat = static_cast<int>((vertexFormat & D3DFVF_POSITION_MASK) >> 1);
    int size = positionSizes[positionFormat];
    if ((vertexFormat & D3DFVF_NORMAL) != 0)
        size += 3 * sizeof(float);
    if ((vertexFormat & D3DFVF_RESERVED1) != 0)
        size += sizeof(DWORD);
    if ((vertexFormat & D3DFVF_DIFFUSE) != 0)
        size += sizeof(D3DCOLOR);
    if ((vertexFormat & D3DFVF_SPECULAR) != 0)
        size += sizeof(D3DCOLOR);

    // From bit 16, 2 bits per texture coordinate set give its format (`D3DFVF_TEXCOORDSIZE*`).
    static constexpr int coordinateSizes[] = {8, 12, 16, 4};
    constexpr int formatShift = 16;
    constexpr int formatBits = 2;
    constexpr DWORD formatMask = 3;
    int setCount =
        static_cast<int>((vertexFormat & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
    for (int i = 0; i < setCount; i++) {
        int shift = formatShift + formatBits * i;
        int format = static_cast<int>((vertexFormat >> shift) & formatMask);
        size += coordinateSizes[format];
    }
    return size;
}


// `scaleScreenVertices` copies the screen-space (`D3DFVF_XYZRHW`) vertices into
// `ScaledVertexCopy`, stretched to screen pixels. Returns the copy, or `nullptr` when none is
// made.
void *scaleScreenVertices(DWORD vertexFormat,
                          const void *vertices,
                          int count,
                          const scale::ScreenScaling_ &ScreenScaling,
                          ScaledVertexCopy_ &ScaledVertexCopy) {

    bool isScreenPosition = (vertexFormat & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW;
    bool hasVertices = vertices != nullptr && count > 0;
    if (!ScreenScaling.isScaled || !isScreenPosition || !hasVertices)
        return nullptr;

    // The copy only grows. It is reused for each draw call.
    int vertexSize = getVertexSize(vertexFormat);
    int byteCount = vertexSize * count;
    if (byteCount > ScaledVertexCopy.byteCapacity) {
        uint8_t *largerCopy = new (nothrow) uint8_t[byteCount];
        if (!largerCopy)
            return nullptr;
        delete[] ScaledVertexCopy.vertices;
        ScaledVertexCopy.vertices = largerCopy;
        ScaledVertexCopy.byteCapacity = byteCount;
    }
    // Each vertex of `vertexSize` bytes starts with its x and y coordinates in the game screen.
    memcpy(ScaledVertexCopy.vertices, vertices, static_cast<size_t>(byteCount));
    for (int i = 0; i < count; i++) {
        uint8_t *vertex = &ScaledVertexCopy.vertices[i * vertexSize];
        gc::writeFloat(vertex, vertexX, gc::readFloat(vertex, vertexX) * ScreenScaling.xFactor);
        gc::writeFloat(vertex, vertexY, gc::readFloat(vertex, vertexY) * ScreenScaling.yFactor);
    }
    return ScaledVertexCopy.vertices;
}


// `hookDrawPrimitive` draws screen-space vertices at screen pixel positions.
HRESULT WINAPI hookDrawPrimitive(IDirect3DDevice7 *Device,
                                 D3DPRIMITIVETYPE type,
                                 DWORD vertexFormat,
                                 void *vertices,
                                 DWORD count,
                                 DWORD flags) {

    double startSec = timer::readClockSec();
    int vertexCount = static_cast<int>(count);
    void *screenVertices =
        scaleScreenVertices(vertexFormat, vertices, vertexCount, ScreenScaling, ScaledVertexCopy);
    if (screenVertices)
        vertices = screenVertices;
    HRESULT result = Orig.drawPrimitive(Device, type, vertexFormat, vertices, count, flags);
    scale::keepDeviceHooks();
    prof::add(prof::TimedSection::DRAW_CALLS, startSec);
    return result;
}


// `hookDrawIndexedPrimitive` draws indexed screen-space vertices at screen pixel positions.
HRESULT WINAPI hookDrawIndexedPrimitive(IDirect3DDevice7 *Device,
                                        D3DPRIMITIVETYPE type,
                                        DWORD vertexFormat,
                                        void *vertices,
                                        DWORD vertexCount,
                                        WORD *indices,
                                        DWORD indexCount,
                                        DWORD flags) {

    double startSec = timer::readClockSec();
    int count = static_cast<int>(vertexCount);
    void *screenVertices =
        scaleScreenVertices(vertexFormat, vertices, count, ScreenScaling, ScaledVertexCopy);
    if (screenVertices)
        vertices = screenVertices;
    HRESULT result = Orig.drawIndexedPrimitive(Device, type, vertexFormat, vertices, vertexCount,
                                               indices, indexCount, flags);
    scale::keepDeviceHooks();
    prof::add(prof::TimedSection::DRAW_CALLS, startSec);
    return result;
}


// `hookSetViewport` stretches a viewport inside the game screen to the matching screen area, so
// that the 3D view is drawn at the full screen resolution.
HRESULT WINAPI hookSetViewport(IDirect3DDevice7 *Device, D3DVIEWPORT7 *Viewport) {
    // Other viewports, such as the full-screen one of the D3DX context, are passed unchanged.
    D3DVIEWPORT7 ScreenViewport;
    D3DVIEWPORT7 *UsedViewport = Viewport;
    if (ScreenScaling.isScaled && Viewport) {
        int left = static_cast<int>(Viewport->dwX);
        int top = static_cast<int>(Viewport->dwY);
        int right = left + static_cast<int>(Viewport->dwWidth);
        int bottom = top + static_cast<int>(Viewport->dwHeight);

        if (scale::isInGameScreen(left, top, right, bottom)) {
            int width = ScreenScaling.screenWidth;
            int height = ScreenScaling.screenHeight;
            int gameWidth = ScreenScaling.gameScreenWidth;
            int gameHeight = ScreenScaling.gameScreenHeight;

            int screenLeft = MulDiv(left, width, gameWidth);
            int screenTop = MulDiv(top, height, gameHeight);
            int screenRight = MulDiv(right, width, gameWidth);
            int screenBottom = MulDiv(bottom, height, gameHeight);
            ScreenViewport = *Viewport;
            ScreenViewport.dwX = static_cast<DWORD>(screenLeft);
            ScreenViewport.dwY = static_cast<DWORD>(screenTop);
            ScreenViewport.dwWidth = static_cast<DWORD>(screenRight - screenLeft);
            ScreenViewport.dwHeight = static_cast<DWORD>(screenBottom - screenTop);
            UsedViewport = &ScreenViewport;
        }
    }
    HRESULT result = Orig.setViewport(Device, UsedViewport);
    scale::keepDeviceHooks();
    return result;
}


// `hookClear` clears the screen areas that match the game screen rectangles. A clear without
// rectangles covers the whole target and needs no scaling.
HRESULT WINAPI hookClear(IDirect3DDevice7 *Device,
                         DWORD count,
                         D3DRECT *Rectangles,
                         DWORD flags,
                         D3DCOLOR color,
                         D3DVALUE z,
                         DWORD stencil) {

    // Because the game clears at the start of each frame, the hooks are put back once per frame.
    scale::keepDeviceHooks();
    double startSec = timer::readClockSec();

    // More rectangles than the stack copy holds are passed unscaled.
    bool hasRectangles = Rectangles != nullptr && count > 0;
    if (!ScreenScaling.isScaled || !hasRectangles || count > maxClearRectangles) {
        HRESULT result = Orig.clear(Device, count, Rectangles, flags, color, z, stencil);
        prof::add(prof::TimedSection::CLEAR, startSec);
        return result;
    }
    // Rectangles outside the game screen are already in screen pixels and are copied unchanged.
    int width = ScreenScaling.screenWidth;
    int height = ScreenScaling.screenHeight;
    int gameWidth = ScreenScaling.gameScreenWidth;
    int gameHeight = ScreenScaling.gameScreenHeight;
    D3DRECT ScreenRectangles[maxClearRectangles];
    for (int i = 0; i < static_cast<int>(count); i++) {
        ScreenRectangles[i] = Rectangles[i];
        if (!scale::isInGameScreen(Rectangles[i].x1, Rectangles[i].y1, Rectangles[i].x2,
                                   Rectangles[i].y2))
            continue;
        ScreenRectangles[i].x1 = MulDiv(Rectangles[i].x1, width, gameWidth);
        ScreenRectangles[i].y1 = MulDiv(Rectangles[i].y1, height, gameHeight);
        ScreenRectangles[i].x2 = MulDiv(Rectangles[i].x2, width, gameWidth);
        ScreenRectangles[i].y2 = MulDiv(Rectangles[i].y2, height, gameHeight);
    }
    HRESULT result = Orig.clear(Device, count, ScreenRectangles, flags, color, z, stencil);
    prof::add(prof::TimedSection::CLEAR, startSec);
    return result;
}


// `copyVtable` returns a copy of the method slots of the device vtable `vtable`. The callers
// change slots in the copy, then write it back whole.
DeviceVtable copyVtable(void *const *vtable) {
    DeviceVtable methods;
    copy_n(vtable, directx::deviceSlotCount, methods.begin());
    return methods;
}


// `writeDeviceHooks` stores in `Orig` each method of the device vtable `vtable` that is not a
// hook, for the hook of its slot to call, then writes the hooks there. Returns false on failure.
[[nodiscard]] bool writeDeviceHooks(void **vtable, Originals_ &Orig) {
    // The method types of directx_vtables.h check the signatures of the hooks.
    using DrawHook = decltype(&hookDrawPrimitive);
    using IndexedDrawHook = decltype(&hookDrawIndexedPrimitive);
    static_assert(is_same_v<DrawHook, directx::DrawPrimitiveFunction>);
    static_assert(is_same_v<IndexedDrawHook, directx::DrawIndexedPrimitiveFunction>);
    static_assert(is_same_v<decltype(&hookSetViewport), directx::SetViewportFunction>);
    static_assert(is_same_v<decltype(&hookClear), directx::ClearFunction>);

    // The Direct3D runtime can replace a hook after its first call (TODO: confirm the cause).
    DeviceVtable methods = copyVtable(vtable);
    void *drawMethod = methods[directx::drawPrimitiveSlot];
    void *indexedDrawMethod = methods[directx::drawIndexedPrimitiveSlot];
    void *viewportMethod = methods[directx::setViewportSlot];
    void *clearMethod = methods[directx::clearSlot];
    bool isDrawReplaced = drawMethod != reinterpret_cast<void *>(hookDrawPrimitive);
    bool isIndexedDrawReplaced =
        indexedDrawMethod != reinterpret_cast<void *>(hookDrawIndexedPrimitive);
    bool isViewportReplaced = viewportMethod != reinterpret_cast<void *>(hookSetViewport);
    bool isClearReplaced = clearMethod != reinterpret_cast<void *>(hookClear);
    bool isAnyDrawReplaced = isDrawReplaced || isIndexedDrawReplaced;
    if (!isAnyDrawReplaced && !isViewportReplaced && !isClearReplaced)
        return true;

    if (isDrawReplaced)
        Orig.drawPrimitive = reinterpret_cast<directx::DrawPrimitiveFunction>(drawMethod);
    if (isIndexedDrawReplaced) {
        Orig.drawIndexedPrimitive =
            reinterpret_cast<directx::DrawIndexedPrimitiveFunction>(indexedDrawMethod);
    }
    if (isViewportReplaced)
        Orig.setViewport = reinterpret_cast<directx::SetViewportFunction>(viewportMethod);
    if (isClearReplaced)
        Orig.clear = reinterpret_cast<directx::ClearFunction>(clearMethod);

    methods[directx::drawPrimitiveSlot] = reinterpret_cast<void *>(hookDrawPrimitive);
    methods[directx::drawIndexedPrimitiveSlot] =
        reinterpret_cast<void *>(hookDrawIndexedPrimitive);
    methods[directx::setViewportSlot] = reinterpret_cast<void *>(hookSetViewport);
    methods[directx::clearSlot] = reinterpret_cast<void *>(hookClear);

    // The pointer casts silence the lint check bugprone-multi-level-implicit-pointer-conversion.
    bool isWritten = memory::writeProtected(
        static_cast<void *>(vtable), static_cast<const void *>(methods.data()), sizeof methods);
    return isWritten;
}

}        // --------------------- END namespace ---------------------


// `scale::getScaling` gives the other files read access to `ScreenScaling`, which only this file
// changes.
const scale::ScreenScaling_ &scale::getScaling() {
    return ScreenScaling;
}


// `scale::readScreenSize` reads the screen size in pixels. While the interface is scaled, the
// renderer holds the game screen size instead.
tuple<int, int> scale::readScreenSize(const void *renderer) {
    if (ScreenScaling.isScaled)
        return {ScreenScaling.screenWidth, ScreenScaling.screenHeight};
    int width = gc::readInt(renderer, gc::rendererWidth);
    int height = gc::readInt(renderer, gc::rendererHeight);
    return {width, height};
}


// `scale::setGameSize` stores the game screen size and computes the screen pixels per game
// screen pixel. It turns the scaling on only when the two sizes differ.
void scale::setGameSize(int width, int height) {
    ScreenScaling.gameScreenWidth = width;
    ScreenScaling.gameScreenHeight = height;
    ScreenScaling.xFactor = ScreenScaling.screenWidth / static_cast<float>(width);
    ScreenScaling.yFactor = ScreenScaling.screenHeight / static_cast<float>(height);
    bool isWidthScaled = width != ScreenScaling.screenWidth;
    ScreenScaling.isScaled = isWidthScaled || height != ScreenScaling.screenHeight;
}


// `scale::isInGameScreen` returns whether a rectangle lies inside the game screen. The hooks scale
// only such rectangles, and the D3DX context sets larger ones, in screen pixels.
bool scale::isInGameScreen(int left, int top, int right, int bottom) {
    bool isXInside = left >= 0 && right <= ScreenScaling.gameScreenWidth;
    bool isInside = isXInside && top >= 0 && bottom <= ScreenScaling.gameScreenHeight;
    return isInside;
}


// `scale::drawPrescaledIndexedPrimitive` calls the method wrapped by the indexed draw hook, and
// puts back replaced hooks. On W_MISSION8, the grass draw took 0.27 ms; through the hook, 0.48 ms.
void scale::drawPrescaledIndexedPrimitive(IDirect3DDevice7 *Device,
                                          D3DPRIMITIVETYPE type,
                                          DWORD vertexFormat,
                                          void *vertices,
                                          DWORD vertexCount,
                                          WORD *indices,
                                          DWORD indexCount,
                                          DWORD flags) {

    // A device without the hooks draws the vertices unchanged through its own vtable.
    bool isHooked = directx::getVtable(Device) == PatchedVtable;
    if (!isHooked) {
        Device->DrawIndexedPrimitive(type, vertexFormat, vertices, vertexCount, indices,
                                     indexCount, flags);
        return;
    }
    // The hook would cost time, and stretch vertices already in screen pixels a second time.
    double startSec = timer::readClockSec();
    Orig.drawIndexedPrimitive(Device, type, vertexFormat, vertices, vertexCount, indices,
                              indexCount, flags);
    scale::keepDeviceHooks();
    prof::add(prof::TimedSection::DRAW_CALLS, startSec);
}


// `scale::setPrescaledViewport` calls the method wrapped by the viewport hook, then puts back the
// hooks that other code replaced. A device without the hooks calls its own `SetViewport`.
void scale::setPrescaledViewport(IDirect3DDevice7 *Device, D3DVIEWPORT7 *Viewport) {
    bool isHooked = directx::getVtable(Device) == PatchedVtable;
    if (!isHooked) {
        Device->SetViewport(Viewport);
        return;
    }
    // Through the hook, a viewport in the game screen would be stretched a second time.
    Orig.setViewport(Device, Viewport);
    scale::keepDeviceHooks();
}


// `scale::keepDeviceHooks` stores the methods that replaced hooks for the hooks to call, and
// writes the hooks back. The Direct3D runtime replaced `DrawPrimitive` after the first draw.
void scale::keepDeviceHooks() {
    if (!PatchedVtable)
        return;

    // After a failed write, the next call finds the replaced methods again and retries.
    static_cast<void>(writeDeviceHooks(PatchedVtable, Orig));
}


// `scale::stopScaling` leaves the hooks in the vtable, because the next context can create a
// device of the same class.
void scale::stopScaling() {
    ScreenScaling.isScaled = false;
}


// `scale::unpatchDevice` writes the original methods back into the device vtable. When the
// write fails, `PatchedVtable` is not cleared, so that a later call can try again.
void scale::unpatchDevice() {
    ScreenScaling.isScaled = false;
    if (!PatchedVtable)
        return;

    DeviceVtable methods = copyVtable(PatchedVtable);
    methods[directx::drawPrimitiveSlot] = reinterpret_cast<void *>(Orig.drawPrimitive);
    methods[directx::drawIndexedPrimitiveSlot] =
        reinterpret_cast<void *>(Orig.drawIndexedPrimitive);
    methods[directx::setViewportSlot] = reinterpret_cast<void *>(Orig.setViewport);
    methods[directx::clearSlot] = reinterpret_cast<void *>(Orig.clear);
    if (!memory::writeProtected(static_cast<void *>(PatchedVtable),
                                static_cast<const void *>(methods.data()), sizeof methods)) {
        mod::writeLog("screen_scale: cannot restore the methods of the Direct3D device");
        return;
    }
    PatchedVtable = nullptr;
}


// `scale::patchDevice` stores the screen size, and replaces the draw, viewport, and clear methods
// in the vtable of `Device`, shared by all devices of its class.
bool scale::patchDevice(IDirect3DDevice7 *Device, int screenWidth, int screenHeight) {
    ScreenScaling.screenWidth = screenWidth;
    ScreenScaling.screenHeight = screenHeight;

    void **vtable = directx::getVtable(Device);
    if (vtable == PatchedVtable)
        return true;

    // After a failed restore of the earlier vtable, its hooks call `Orig`, which must not change.
    scale::unpatchDevice();
    if (PatchedVtable)
        return false;

    if (!writeDeviceHooks(vtable, Orig)) {
        mod::writeLog("screen_scale: cannot change the methods of the Direct3D device");
        return false;
    }
    PatchedVtable = vtable;
    return true;
}
