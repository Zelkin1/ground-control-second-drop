// This header gives the DirectX 7 code of the mod the vtable slots and the types of the methods
// that its hooks replace or read, the full level of a `D3DCOLOR` channel, and the PCI vendor ids
// of three graphics card makers.
//
// Because the C++ interfaces of d3d.h and ddraw.h declare no vtable struct, the hooks find each
// method by its slot number, which follows the method order of those headers.
#pragma once

#include <windows.h>
#include <d3d.h>

namespace directx {

constexpr int maxChannel = 255;        // highest level of a `D3DCOLOR` channel; as alpha, opaque

// `IDirect3D7` method slot, and the type of its method.
constexpr int createDeviceSlot = 4;

using CreateDeviceFunction = HRESULT(WINAPI *)(IDirect3D7 *Direct3d,
                                               REFCLSID DeviceGuid,
                                               IDirectDrawSurface7 *Surface,
                                               IDirect3DDevice7 **deviceSlot);

// `IDirect3DDevice7` method slots and the types of their methods, as declared in d3d.h.
constexpr int beginSceneSlot = 5;
constexpr int endSceneSlot = 6;

// Type of the `BeginScene` and `EndScene` methods.
using SceneFunction = HRESULT(WINAPI *)(IDirect3DDevice7 *Device);

constexpr int clearSlot = 10;

// Type of the `Clear` method.
using ClearFunction = HRESULT(WINAPI *)(IDirect3DDevice7 *Device,
                                        DWORD rectCount,
                                        D3DRECT *Rects,
                                        DWORD flags,
                                        D3DCOLOR color,
                                        D3DVALUE z,
                                        DWORD stencil);

constexpr int setViewportSlot = 13;

// Type of the `SetViewport` method.
using SetViewportFunction = HRESULT(WINAPI *)(IDirect3DDevice7 *Device, D3DVIEWPORT7 *Viewport);

constexpr int drawPrimitiveSlot = 25;

// Type of the `DrawPrimitive` method.
using DrawPrimitiveFunction = HRESULT(WINAPI *)(IDirect3DDevice7 *Device,
                                                D3DPRIMITIVETYPE primitiveType,
                                                DWORD vertexFormat,
                                                void *vertices,
                                                DWORD vertexCount,
                                                DWORD flags);

constexpr int drawIndexedPrimitiveSlot = 26;

// Type of the `DrawIndexedPrimitive` method.
using DrawIndexedPrimitiveFunction = HRESULT(WINAPI *)(IDirect3DDevice7 *Device,
                                                       D3DPRIMITIVETYPE primitiveType,
                                                       DWORD vertexFormat,
                                                       void *vertices,
                                                       DWORD vertexCount,
                                                       WORD *indices,
                                                       DWORD indexCount,
                                                       DWORD flags);

constexpr int deviceSlotCount = 49;        // slots in the `IDirect3DDevice7` vtable

// `IDirectDrawSurface7` method slots and the types of their methods, as declared in ddraw.h.
constexpr int bltSlot = 5;

// Type of the `Blt` method.
using SurfaceBltFunction = HRESULT(WINAPI *)(IDirectDrawSurface7 *Surface,
                                             RECT *TargetArea,
                                             IDirectDrawSurface7 *Source,
                                             RECT *SourceArea,
                                             DWORD flags,
                                             DDBLTFX *Effects);

constexpr int flipSlot = 11;

// Type of the `Flip` method.
using SurfaceFlipFunction = HRESULT(WINAPI *)(IDirectDrawSurface7 *Surface,
                                              IDirectDrawSurface7 *Target,
                                              DWORD flags);

// PCI vendor ids that `IDirectDraw7::GetDeviceIdentifier` returns in `dwVendorId`.
constexpr int amdVendorId = 0x1002;
constexpr int intelVendorId = 0x8086;
constexpr int nvidiaVendorId = 0x10de;

// `directx::getVtable` returns the vtable of the COM object `object`: the array of its method
// pointers, whose address the object stores in its first field.
inline void **getVtable(const void *object) {
    void **vtable = *static_cast<void **const *>(object);
    return vtable;
}

}
