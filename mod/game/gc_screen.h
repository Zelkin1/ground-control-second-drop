#pragma once

#include <cstddef>
#include <cstdint>
#include <windows.h>

#include "game_object.h"

struct IDirectDrawSurface7;
struct IDirect3DDevice7;

namespace gc {

constexpr uintptr_t applyVideoMenuAddress = 0x403f20;
constexpr int applyVideoMenuStolenBytes = 6;
constexpr uintptr_t destroyMovieAddress = 0x418460;
constexpr uintptr_t showMovieFrameAddress = 0x4189c0;
constexpr int showMovieFrameStolenBytes = 6;
constexpr uintptr_t createRendererAddress = 0x431cd0;
constexpr int createRendererStolenBytes = 5;
constexpr uintptr_t setRendererSizeAddress = 0x431eb0;
constexpr int setRendererSizeStolenBytes = 8;
constexpr uintptr_t createContextAddress = 0x431ed0;
constexpr int createContextStolenBytes = 6;
constexpr uintptr_t terrainDetailMaxAddress = 0x47e54a;
constexpr uint8_t terrainDetailMaxCode[] = {0xc7, 0x47, 0x54, 0x00, 0x00, 0xfa, 0x43};

using ApplyVideoMenuFunction = bool (*)();

using DestroyMovieFunction = void(__thiscall *)(void *movie);
using ShowMovieFrameFunction = bool(__thiscall *)(void *movie);

using CreateRendererFunction = void *(__thiscall *)(void *renderer,
                                                    HWND window,
                                                    int isWindowed,
                                                    int deviceIndex);

using CreateContextFunction = HRESULT(__thiscall *)(void *renderer,
                                                    int firstArgument,
                                                    int secondArgument);

constexpr gc::Field_<IDirectDrawSurface7 *> movieTargetSurface{.offset = 4};
constexpr uintptr_t rendererPointerAddress = 0x6a8090;
constexpr uintptr_t d3dxRendererVtableAddress = 0x611588;
constexpr gc::Field_<HWND> rendererWindow{.offset = 0x0c};
constexpr int rendererIsWindowed = 0x10;
constexpr int rendererWindowX = 0x14;
constexpr int rendererWindowY = 0x18;
constexpr int rendererWidth = 0x1c;
constexpr int rendererHeight = 0x20;
constexpr gc::Field_<IDirect3DDevice7 *> rendererDevice{.offset = 0x40};
constexpr int rendererContext = 0x48;
constexpr int releaseContextSlot = 1;
constexpr int setSizeSlot = 2;
constexpr int sizeChangeFlag = 1;

struct Renderer_ {
    std::byte gap1[0x40];
    IDirect3DDevice7 *device;
};

static_assert(offsetof(Renderer_, device) == rendererDevice.offset);

using ReleaseContextFunction = void(__thiscall *)(void *renderer);
using SetSizeFunction = HRESULT(__thiscall *)(void *renderer, int width, int height, int flag);

constexpr gc::Field_<IDirectDrawSurface7 *> contextPrimarySurface{.offset = 0x8c};
constexpr gc::Field_<IDirectDrawSurface7 *> contextRenderBuffer{.offset = 0x94};
constexpr int contextTargetSurfaceSlot = 8;
constexpr int targetSurfaceIndex = 0;

using GetTargetSurfaceFunction = IDirectDrawSurface7 *(WINAPI *)(void *context, DWORD index);

inline void destroyMovie(void *movie) {
    reinterpret_cast<DestroyMovieFunction>(destroyMovieAddress)(movie);
}


inline void *readRenderer() {
    void *renderer = readGlobal<void *>(rendererPointerAddress);
    return renderer;
}


inline IDirectDrawSurface7 *getTargetSurface(void *context) {
    auto getter = readMethod<GetTargetSurfaceFunction>(context, contextTargetSurfaceSlot);
    IDirectDrawSurface7 *TargetSurface = getter(context, targetSurfaceIndex);
    return TargetSurface;
}


inline void releaseContext(void *renderer) {
    readMethod<ReleaseContextFunction>(renderer, releaseContextSlot)(renderer);
}


inline HRESULT setRendererSize(void *renderer, int width, int height, int flag) {
    HRESULT result =
        readMethod<SetSizeFunction>(renderer, setSizeSlot)(renderer, width, height, flag);
    return result;
}

}
