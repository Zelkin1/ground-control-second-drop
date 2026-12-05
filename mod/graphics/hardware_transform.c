// Hardware transform: the game draws on the Direct3D HAL device, and Direct3D then transforms and
// clips the untransformed vertices of the game and the mod on the processor. On a graphics card
// that lists the T&L HAL device with hardware transform, the mod makes the game create that device
// instead, and the card transforms the vertices. There is no setting; the hardware decides.
//
// At core start, a temporary DirectDraw object gives the `IDirect3D7` method table of ddraw.dll;
// all `IDirect3D7` objects of ddraw.dll share this table. Its `CreateDevice` entry then points to
// `hook_create_device`. The change takes effect at the next device creation of the game: at game
// start, or after a change of the screen size.

#include <stdbool.h>
#include <string.h>
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

#include "mod.h"
#include "graphics.h"

// PCI vendor ids that `GetDeviceIdentifier` returns in `dwVendorId`.
#define NVIDIA_VENDOR_ID 0x10de
#define AMD_VENDOR_ID 0x1002
#define INTEL_VENDOR_ID 0x8086

// `IDirect3D7::CreateDevice` and `DirectDrawCreateEx`.
typedef HRESULT(WINAPI *CreateDeviceFunction)(IDirect3D7 *direct3d, REFCLSID device_guid,
                                              IDirectDrawSurface7 *surface,
                                              IDirect3DDevice7 **device);
typedef HRESULT(WINAPI *CreateDirectDrawFunction)(GUID *driver_guid, void **direct_draw,
                                                  REFIID interface_guid, IUnknown *outer);

// Copies of `IID_IDirect3DHALDevice`, `IID_IDirect3DTnLHalDevice`, `IID_IDirectDraw7`, and
// `IID_IDirect3D7` from d3d.h and ddraw.h. The dxguid library would define them, but the build
// does not link it.
static const GUID HAL_DEVICE_GUID = {
    0x84e63de0, 0x46aa, 0x11cf, {0x81, 0x6f, 0x00, 0x00, 0xc0, 0x20, 0x15, 0x6e}};
static const GUID TNL_HAL_DEVICE_GUID = {
    0xf5049e78, 0x4861, 0x11d2, {0xa4, 0x07, 0x00, 0xa0, 0xc9, 0x06, 0x29, 0xa8}};
static const GUID DIRECTDRAW7_GUID = {
    0x15e65ec0, 0x3b9c, 0x11d2, {0xb9, 0x2f, 0x00, 0x60, 0x97, 0x97, 0xea, 0x5b}};
static const GUID DIRECT3D7_GUID = {
    0xf5049e77, 0x4861, 0x11d2, {0xa4, 0x07, 0x00, 0xa0, 0xc9, 0x06, 0x29, 0xa8}};

// The hooked `CreateDevice` entry of the method table, or NULL while no hook is in place, and the
// ddraw.dll method that it held before.
static void **create_device_entry;
static CreateDeviceFunction original_create_device;


// `write_entry` writes `method` to the method table entry at `entry`. The entry lies in read-only
// ddraw.dll memory. Returns false, with the entry unchanged, when its page cannot be made
// writable.
static bool write_entry(void **entry, void *method) {
    DWORD old_protection;
    if (!VirtualProtect((void *)entry, sizeof *entry, PAGE_READWRITE, &old_protection))
        return false;
    *entry = method;
    VirtualProtect((void *)entry, sizeof *entry, old_protection, &old_protection);
    return true;
}


// `hook_create_device` replaces `IDirect3D7::CreateDevice`, and creates the T&L HAL device when
// the game asks for the HAL device. The other devices, such as RGB emulation, are created as
// asked.
static HRESULT WINAPI hook_create_device(IDirect3D7 *direct3d, REFCLSID device_guid,
                                         IDirectDrawSurface7 *surface, IDirect3DDevice7 **device) {
    bool is_hal_device = !memcmp(device_guid, &HAL_DEVICE_GUID, sizeof(GUID));
    if (is_hal_device) {
        HRESULT result = original_create_device(direct3d, &TNL_HAL_DEVICE_GUID, surface, device);
        bool is_created = SUCCEEDED(result);
        mod_write_log("hardware_transform: TnL HAL device %s (0x%08lx)",
                      is_created ? "created" : "failed, HAL device instead",
                      (unsigned long)result);
        if (is_created)
            return result;
    }
    return original_create_device(direct3d, device_guid, surface, device);
}


// `create_direct3d` creates a temporary DirectDraw object of the primary display, stores it to
// `*direct_draw`, and returns its `IDirect3D7` interface. Returns NULL when ddraw.dll is not
// loaded or a step fails; `*direct_draw` is then NULL too, unless only the interface query failed.
static IDirect3D7 *create_direct3d(IDirectDraw7 **direct_draw) {
    HMODULE ddraw_module = GetModuleHandleA("ddraw.dll");
    CreateDirectDrawFunction create_direct_draw = NULL;
    if (ddraw_module)
        create_direct_draw =
            (CreateDirectDrawFunction)(void *)GetProcAddress(ddraw_module, "DirectDrawCreateEx");
    *direct_draw = NULL;
    if (!create_direct_draw ||
        FAILED(create_direct_draw(NULL, (void **)direct_draw, &DIRECTDRAW7_GUID, NULL)))
        return NULL;

    IDirect3D7 *direct3d = NULL;
    IDirectDraw7 *created = *direct_draw;
    if (FAILED(created->lpVtbl->QueryInterface(created, &DIRECT3D7_GUID, (void **)&direct3d)))
        return NULL;
    return direct3d;
}


// `find_vendor_name` returns the name of the graphics card maker with the PCI `vendor_id`.
static const char *find_vendor_name(DWORD vendor_id) {
    if (vendor_id == NVIDIA_VENDOR_ID)
        return "NVIDIA";
    if (vendor_id == AMD_VENDOR_ID)
        return "AMD";
    if (vendor_id == INTEL_VENDOR_ID)
        return "Intel";
    return "other vendor";
}


// `log_gpu` logs the maker, name, PCI ids, and driver file of the graphics card behind
// `direct_draw`.
static void log_gpu(IDirectDraw7 *direct_draw) {
    DDDEVICEIDENTIFIER2 identifier = {0};
    if (FAILED(direct_draw->lpVtbl->GetDeviceIdentifier(direct_draw, &identifier, 0))) {
        mod_write_log("hardware_transform: GPU: no device identifier");
        return;
    }
    // The driver version `liDriverVersion` is left out; `GetDeviceIdentifier` can leave it at 0.
    mod_write_log("hardware_transform: GPU: %s, %s (vendor 0x%04lx, device 0x%04lx), driver %s",
                  find_vendor_name(identifier.dwVendorId), identifier.szDescription,
                  (unsigned long)identifier.dwVendorId, (unsigned long)identifier.dwDeviceId,
                  identifier.szDriver);
}


// `note_device` is the `EnumDevices` callback for one Direct3D device. It sets the flag at
// `context` when the device is the T&L HAL device and has hardware transform and lighting.
static HRESULT CALLBACK note_device(LPSTR description, LPSTR name, LPD3DDEVICEDESC7 device_desc,
                                    LPVOID context) {
    (void)description;
    (void)name;
    bool *is_transform_device_found = context;
    bool is_transform_device =
        !memcmp(&device_desc->deviceGUID, &TNL_HAL_DEVICE_GUID, sizeof(GUID));
    if (is_transform_device && (device_desc->dwDevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT))
        *is_transform_device_found = true;
    return D3DENUMRET_OK;
}


// `has_transform_device` returns whether the device list of `direct3d` holds the T&L HAL device
// with hardware transform, and logs the result.
static bool has_transform_device(IDirect3D7 *direct3d) {
    bool is_transform_device_found = false;
    if (FAILED(direct3d->lpVtbl->EnumDevices(direct3d, note_device, &is_transform_device_found))) {
        mod_write_log(
            "hardware_transform: GPU: device list not available, the game keeps the HAL device");
        return false;
    }
    mod_write_log("hardware_transform: GPU: hardware transform %s",
                  is_transform_device_found ? "supported, the mod uses the TnL HAL device"
                                            : "not supported, the game keeps the HAL device");
    return is_transform_device_found;
}


// `hook_device_creation` points the `CreateDevice` entry in the method table of `direct3d` to
// `hook_create_device`. The table stays in ddraw.dll after `direct3d` is released.
static void hook_device_creation(IDirect3D7 *direct3d) {
    void **entry = (void **)&direct3d->lpVtbl->CreateDevice;
    original_create_device = (CreateDeviceFunction)*entry;
    if (write_entry(entry, (void *)hook_create_device))
        create_device_entry = entry;
    else
        mod_write_log("hardware_transform: device creation not hooked");
}


// `hardware_transform_install` logs the graphics card, and hooks the device creation when the card
// lists the T&L HAL device with hardware transform. It then releases the temporary DirectDraw
// object and its Direct3D interface.
void hardware_transform_install(void) {
    IDirectDraw7 *direct_draw;
    IDirect3D7 *direct3d = create_direct3d(&direct_draw);
    if (direct_draw)
        log_gpu(direct_draw);

    // Without a T&L HAL device, the hook stays out and the game creates the HAL device.
    if (direct3d) {
        if (has_transform_device(direct3d))
            hook_device_creation(direct3d);
        direct3d->lpVtbl->Release(direct3d);
    } else {
        mod_write_log("hardware_transform: GPU: no Direct3D 7 object, the game keeps its device");
    }
    if (direct_draw)
        direct_draw->lpVtbl->Release(direct_draw);
}


// `hardware_transform_stop` writes the ddraw.dll method back into the `CreateDevice` entry.
void hardware_transform_stop(void) {
    if (create_device_entry)
        write_entry(create_device_entry, (void *)original_create_device);
    create_device_entry = NULL;
}
