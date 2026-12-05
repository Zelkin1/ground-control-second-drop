// This file is the entry point of the loader. The loader is a proxy of the system wsock32.dll.
// gc.exe loads this DLL from its own folder in place of the system one, and the export stubs that
// tools/mod/gen_proxy.py writes pass every call on to the real DLL.
#include <windows.h>

#include "loader.h"
#include "proxy_names.h"

// Addresses of the real DLL's exports, in the order of `proxy_exports`. The export stubs in
// proxy_exports.S jump through this array and refer to it by this name.
void *real_export_addresses[PROXY_NUM_EXPORTS];


// `load_real_dll` loads the real wsock32.dll from the system folder and fills
// `real_export_addresses` with its exports. Returns false when the DLL cannot be loaded.
static bool load_real_dll(void) {
    // Use the full path; loading by name alone would return this proxy again.
    // For the 32-bit game, Windows redirects the System32 path to SysWOW64.
    wchar_t dll_path[MAX_PATH];
    UINT folder_length = GetSystemDirectoryW(dll_path, MAX_PATH);
    if (folder_length == 0)
        return false;
    lstrcatW(dll_path, L"\\");
    lstrcatW(dll_path, PROXY_DLL);
    HMODULE real_dll = LoadLibraryW(dll_path);
    if (!real_dll)
        return false;

    // Exports without a name are looked up by ordinal, and `GetProcAddress` takes the ordinal in
    // place of the name pointer. An export missing from the real DLL gets NULL.
    for (int export_index = 0; export_index < PROXY_NUM_EXPORTS; export_index++) {
        const char *export_name = proxy_exports[export_index].name;
        if (!export_name)
            export_name = (const char *)(ULONG_PTR)proxy_exports[export_index].ordinal;
        real_export_addresses[export_index] = (void *)GetProcAddress(real_dll, export_name);
    }
    return true;
}


// `DllMain` connects the proxy to the real wsock32.dll and starts the mod when the game process
// loads the proxy. Without the real DLL, it fails the load; the game's socket calls would
// otherwise jump to NULL.
BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reserved;
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    if (!load_real_dll())
        return FALSE;
    mod_start();
    return TRUE;
}
