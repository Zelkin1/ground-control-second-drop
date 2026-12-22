// This file is the entry point of the loader. The loader is a proxy of the system wsock32.dll.
// gc.exe loads this DLL from its own folder in place of the system one, and the export stubs that
// tools/mod/gen_proxy.py writes pass every call on to the real DLL.
#include <cwchar>
#include <span>
#include <windows.h>

#include "loader.h"
#include "proxy_names.h"

using namespace std;

// Export addresses of the real DLL, in `proxy::exports` order, read by name in proxy_exports.S.
extern "C" void *RealExportAddresses[proxy::exportCount] = {};

namespace {

// `loadRealDll` loads the real wsock32.dll from the system folder and fills `addresses` with its
// exports, in the order of `proxy::exports`. Returns false when the DLL cannot be loaded.
[[nodiscard]] bool loadRealDll(span<void *, proxy::exportCount> addresses) {
    // By name alone, `LoadLibraryW` gives this proxy; WOW64 redirects System32 to SysWOW64.
    wchar_t folder[MAX_PATH];
    int folderLength = static_cast<int>(GetSystemDirectoryW(folder, MAX_PATH));
    if (folderLength == 0 || folderLength >= MAX_PATH)
        return false;

    // A cut path would name another file. `swprintf` returns a negative length for one.
    wchar_t path[MAX_PATH];
    if (swprintf(path, MAX_PATH, L"%ls\\%ls", folder, proxy::dllName) < 0)
        return false;

    HMODULE realDll = LoadLibraryW(path);
    if (!realDll)
        return false;

    // `GetProcAddress` takes an ordinal for a nameless export, and returns `nullptr` if missing.
    for (int i = 0; i < proxy::exportCount; i++) {
        const char *name = proxy::exports[i].name;
        if (!name)
            name = MAKEINTRESOURCEA(proxy::exports[i].ordinal);
        addresses[i] = reinterpret_cast<void *>(GetProcAddress(realDll, name));
    }
    return true;
}

}        // --------------------- END namespace ---------------------


// `DllMain` connects the proxy to the real wsock32.dll and starts the mod. Without the real DLL,
// it fails the load, so that no game socket call jumps to 0. C linkage makes the runtime call it.
extern "C" BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;

    if (!loadRealDll(RealExportAddresses))
        return FALSE;

    mod::start();
    return TRUE;
}
