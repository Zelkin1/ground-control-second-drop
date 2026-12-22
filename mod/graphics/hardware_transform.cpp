// Hardware transform: the game draws on the Direct3D HAL device, and Direct3D then transforms and
// clips the untransformed vertices of the game and the mod on the processor. On a graphics card
// that lists the T&L HAL device with hardware transform, the mod makes the game create that device
// instead, and the card transforms the vertices. No setting controls this.
//
// At core start, a temporary DirectDraw object gives the `IDirect3D7` method table of ddraw.dll,
// which all `IDirect3D7` objects of ddraw.dll share. Its `CreateDevice` entry is pointed to
// `hookCreateDevice`, which takes effect at the next device creation of the game: at game start,
// or after a change of the screen size.

#include <tuple>
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

#include "mod.h"
#include "graphics.h"
#include "directx_vtables.h"
#include "protected_memory.h"

using namespace std;

namespace {

// `DirectDrawCreateEx`, looked up in ddraw.dll at run time.
using CreateDirectDrawFunction = decltype(&DirectDrawCreateEx);

// Original ddraw.dll method that the hook of this file replaces.
struct Originals_ {
    directx::CreateDeviceFunction createDevice = nullptr;
};

constinit Originals_ Orig;

// Hooked `CreateDevice` entry of the `IDirect3D7` method table; `nullptr` while not hooked.
void **CreateDeviceEntry = nullptr;


// `hookCreateDevice` replaces `IDirect3D7::CreateDevice`: it creates the T&L HAL device in place
// of the HAL device, or the HAL device when that fails, and other devices, such as RGB emulation.
HRESULT WINAPI hookCreateDevice(IDirect3D7 *Direct3d,
                                REFCLSID DeviceGuid,
                                IDirectDrawSurface7 *Surface,
                                IDirect3DDevice7 **deviceSlot) {

    if (DeviceGuid == IID_IDirect3DHALDevice) {
        HRESULT result =
            Orig.createDevice(Direct3d, IID_IDirect3DTnLHalDevice, Surface, deviceSlot);
        bool isCreated = SUCCEEDED(result);
        mod::writeLog("hardware_transform: TnL HAL device %s (0x%08lx)",
                      isCreated ? "created" : "not created, the HAL device is created instead",
                      static_cast<unsigned long>(result));
        if (isCreated)
            return result;
    }
    return Orig.createDevice(Direct3d, DeviceGuid, Surface, deviceSlot);
}


// `createDirect3d` returns a temporary DirectDraw object and its `IDirect3D7` interface, which the
// caller releases, each `nullptr` when its creation failed.
tuple<IDirectDraw7 *, IDirect3D7 *> createDirect3d() {
    HMODULE ddrawModule = GetModuleHandleA("ddraw.dll");
    if (!ddrawModule)
        return {};

    auto createDirectDraw = reinterpret_cast<CreateDirectDrawFunction>(
        GetProcAddress(ddrawModule, "DirectDrawCreateEx"));
    if (!createDirectDraw)
        return {};

    // A failed COM creation or query sets its output pointer to `nullptr`.
    IDirectDraw7 *DirectDraw = nullptr;
    IDirect3D7 *Direct3d = nullptr;
    HRESULT result = createDirectDraw(nullptr, reinterpret_cast<void **>(&DirectDraw),
                                      IID_IDirectDraw7, nullptr);
    if (SUCCEEDED(result))
        DirectDraw->QueryInterface(IID_IDirect3D7, reinterpret_cast<void **>(&Direct3d));
    return tuple{DirectDraw, Direct3d};
}


// `findVendorName` returns the name of the graphics card maker with the PCI `id`.
const char *findVendorName(int id) {
    if (id == directx::nvidiaVendorId)
        return "NVIDIA";
    if (id == directx::amdVendorId)
        return "AMD";
    if (id == directx::intelVendorId)
        return "Intel";
    return "other vendor";
}


// `logGpu` logs the maker, name, PCI ids, and driver file of the graphics card behind
// `DirectDraw`.
void logGpu(IDirectDraw7 *DirectDraw) {
    DDDEVICEIDENTIFIER2 Identifier = {};
    if (FAILED(DirectDraw->GetDeviceIdentifier(&Identifier, 0))) {
        mod::writeLog("hardware_transform: GPU: no device identifier");
        return;
    }
    // `liDriverVersion` is not logged, because `GetDeviceIdentifier` can return 0 in it.
    int vendorId = static_cast<int>(Identifier.dwVendorId);
    mod::writeLog("hardware_transform: GPU: %s, %s (vendor 0x%04lx, device 0x%04lx), driver %s",
                  findVendorName(vendorId), Identifier.szDescription, Identifier.dwVendorId,
                  Identifier.dwDeviceId, Identifier.szDriver);
}


// `noteDevice` is the `EnumDevices` callback for one Direct3D device. It sets the flag at
// `context` when the device is the T&L HAL device and has hardware transform and lighting.
HRESULT CALLBACK noteDevice(LPSTR, LPSTR, LPD3DDEVICEDESC7 Description, LPVOID context) {
    auto isFoundSlot = static_cast<bool *>(context);
    bool isTransformDevice = Description->deviceGUID == IID_IDirect3DTnLHalDevice;
    if (isTransformDevice && ((Description->dwDevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT) != 0))
        *isFoundSlot = true;
    return D3DENUMRET_OK;
}


// `hasTransformDevice` returns whether the device list of `Direct3d` holds the T&L HAL device
// with hardware transform, and logs the result.
bool hasTransformDevice(IDirect3D7 *Direct3d) {
    bool isTransformDeviceFound = false;
    if (FAILED(Direct3d->EnumDevices(noteDevice, &isTransformDeviceFound))) {
        mod::writeLog("hardware_transform: GPU: device list not available, the device creation "
                      "is not hooked");
        return false;
    }
    mod::writeLog("hardware_transform: GPU: hardware transform %s",
                  isTransformDeviceFound ? "supported, the device creation is hooked"
                                         : "not supported, the game creates the HAL device");
    return isTransformDeviceFound;
}


// `hookDeviceCreation` points the `CreateDevice` entry in the method table of `Direct3d` to
// `hookCreateDevice`, and returns the hooked entry, or `nullptr` when the write failed.
void **hookDeviceCreation(IDirect3D7 *Direct3d, Originals_ &Originals) {
    void **vtable = directx::getVtable(Direct3d);
    void **entry = &vtable[directx::createDeviceSlot];

    // The table is part of ddraw.dll, so that the entry outlives the release of `Direct3d`.
    Originals.createDevice = reinterpret_cast<directx::CreateDeviceFunction>(*entry);
    if (memory::writeFunctionPointer<directx::CreateDeviceFunction>(entry, hookCreateDevice))
        return entry;
    mod::writeLog("hardware_transform: device creation not hooked");
    return nullptr;
}

}        // --------------------- END namespace ---------------------


// `hardware::install` logs the graphics card and hooks the device creation when the card lists
// the T&L HAL device with hardware transform, then releases the temporary DirectDraw object.
void hardware::install() {
    auto [DirectDraw, Direct3d] = createDirect3d();
    if (DirectDraw)
        logGpu(DirectDraw);

    // Without a T&L HAL device, the hook is skipped, and the game creates the HAL device.
    if (Direct3d) {
        if (hasTransformDevice(Direct3d))
            CreateDeviceEntry = hookDeviceCreation(Direct3d, Orig);
        Direct3d->Release();
    } else {
        mod::writeLog("hardware_transform: GPU: no Direct3D 7 object, the device creation is not "
                      "hooked");
    }
    if (DirectDraw)
        DirectDraw->Release();
}


// `hardware::stop` writes the ddraw.dll method back into the `CreateDevice` entry.
void hardware::stop() {
    // TODO: confirm that the restore cannot fail, or the entry points into the unloaded core.
    if (CreateDeviceEntry) {
        static_cast<void>(memory::writeFunctionPointer<directx::CreateDeviceFunction>(
            CreateDeviceEntry, Orig.createDevice));
    }
    CreateDeviceEntry = nullptr;
}
