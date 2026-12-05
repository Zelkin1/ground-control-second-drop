// The loader loads the core (gcsd_core.dll), and loads it again whenever its file changes while
// the game runs. It runs a copy of the file in the temporary folder; the original file then
// stays unlocked, and a new build can replace it. Before each reload, the loader stops the old
// core, removes its hooks, and frees its memory.
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "loader.h"

#define CORE_FILE_NAME "gcsd_core.dll"                      // In the game folder.
#define LOADED_CORE_FILE_NAME "gcsd_core_loaded.dll"        // The copy in the temporary folder.
#define MAP_NAME_BYTES 64                                   // Longer map names are cut.

// The most hooks that one core may install; `install_core_hook()` refuses and logs any hook
// beyond it. With every feature on, the core installs 67 hooks; the limit leaves room for more.
#define MAX_CORE_HOOKS 128

// A hook that the core installed, with what `loader_remove_hook()` needs to restore the game code.
typedef struct {
    uintptr_t address;
    void *trampoline;
    int stolen_length;
} CoreHook;

static char core_path[MAX_PATH];
static char loaded_core_path[MAX_PATH];
static CoreHost core_host;
static HMODULE core_module;
static const CoreApi *core;        // NULL while no core is loaded.
static int load_count;             // Number of core loads, written to the log.

// `map_name` holds the last map that the game loaded, and the loader passes it to each newly
// loaded core. It is empty before the first map.
static char map_name[MAP_NAME_BYTES];

// The hooks of the loaded core, in installation order, in the first `core_hook_count` entries.
static CoreHook core_hooks[MAX_CORE_HOOKS];
static int core_hook_count;

// Notification handle for file writes, creations, and renames in the game folder, or
// `INVALID_HANDLE_VALUE` when the folder is not watched. `is_change_pending` starts true;
// otherwise, the first core load would wait for a change in the folder.
static HANDLE folder_change_notification = INVALID_HANDLE_VALUE;
static bool is_change_pending = true;

// The write time of the core file that the loader last tried to load, whether the load worked
// or not. The same file is not loaded twice.
static FILETIME tried_write_time;
static bool has_tried_write_time;


// `install_core_hook` installs a hook for the core, like `loader_install_hook()`, and records it.
// `remove_core_hooks()` can then remove it before the core is unloaded.
static void *install_core_hook(uintptr_t address, int stolen_length, const void *hook) {
    if (core_hook_count == MAX_CORE_HOOKS) {
        mod_write_log("loader: core hook at 0x%x refused: the core already has %d hooks",
                      (unsigned)address, MAX_CORE_HOOKS);
        return NULL;
    }
    void *trampoline = loader_install_hook(address, stolen_length, hook);
    if (!trampoline)
        return NULL;

    // Record the hook for `remove_core_hooks()`.
    core_hooks[core_hook_count] = (CoreHook){
        .address = address,
        .trampoline = trampoline,
        .stolen_length = stolen_length,
    };
    core_hook_count++;
    return trampoline;
}


// `remove_core_hooks` puts back the game code under each core hook and frees the trampolines.
// A hook left in place would jump into the core after it is freed.
static void remove_core_hooks(void) {
    for (int hook_index = 0; hook_index < core_hook_count; hook_index++) {
        const CoreHook *hook = &core_hooks[hook_index];
        if (!loader_remove_hook(hook->address, hook->trampoline, hook->stolen_length))
            mod_write_log("loader: cannot remove the core hook at 0x%x", (unsigned)hook->address);
    }
    core_hook_count = 0;
}


// `loader_prepare_core_reloads` sets up the paths of the core file and its copy, the services
// given to the core, and the watch on the game folder. It loads no core;
// `loader_update_core()` does.
void loader_prepare_core_reloads(void) {
    snprintf(core_path, sizeof core_path, "%s%s", mod_get_game_folder_path(), CORE_FILE_NAME);

    // Without a temporary folder, the copy goes into the current folder.
    char temporary_folder[MAX_PATH];
    DWORD folder_length = GetTempPathA(MAX_PATH, temporary_folder);
    if (folder_length == 0 || folder_length >= MAX_PATH)
        temporary_folder[0] = '\0';
    snprintf(loaded_core_path, sizeof loaded_core_path, "%s%s", temporary_folder,
             LOADED_CORE_FILE_NAME);
    core_host = (CoreHost){
        .api_version = CORE_API_VERSION,
        .write_log_line = mod_write_log_line,
        .game_folder_path = mod_get_game_folder_path(),
        .install_hook = install_core_hook,
    };

    // Watch writes and file creations or renames, but not subfolders. Without a watch, the core
    // still loads once, at the first `loader_update_core()` call.
    DWORD change_filter = FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME;
    folder_change_notification =
        FindFirstChangeNotificationA(mod_get_game_folder_path(), FALSE, change_filter);
    if (folder_change_notification == INVALID_HANDLE_VALUE)
        mod_write_log(
            "loader: no change notification for the game folder (error %lu): no core reloads",
            GetLastError());
}


// `loader_get_core` returns the functions of the loaded core, or NULL when no core is loaded. The
// game hooks then run only the game code.
const CoreApi *loader_get_core(void) {
    return core;
}


// `loader_remember_map_name` stores the name of the map that the game loaded. `load_core()` passes
// it to each new core; otherwise, a core loaded during a mission would not know the map.
void loader_remember_map_name(const char *name) {
    snprintf(map_name, sizeof map_name, "%s", name);
}


// `read_write_time` reads the last write time of the core file without opening it. Most folder
// changes are log lines; opening the file at each one could block a copy into it that starts
// at that moment. Returns false when the file is missing or cannot be read.
static bool read_write_time(FILETIME *write_time) {
    WIN32_FILE_ATTRIBUTE_DATA attributes;
    if (!GetFileAttributesExA(core_path, GetFileExInfoStandard, &attributes))
        return false;
    *write_time = attributes.ftLastWriteTime;
    return true;
}


// `read_complete_write_time` reads the last write time of the core file only when no other
// program has the file open. Returns false while a build or copy could still be writing the
// file; loading it then could load a partly written DLL.
static bool read_complete_write_time(FILETIME *write_time) {
    // A share mode of 0 asks for sole access. The open then fails while another program has the
    // file open.
    HANDLE file =
        CreateFileA(core_path, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    bool is_read = GetFileTime(file, NULL, NULL, write_time);
    CloseHandle(file);
    return is_read;
}


// `is_tried_write_time` tells whether `write_time` matches the core file that the loader last
// tried to load.
static bool is_tried_write_time(const FILETIME *write_time) {
    return has_tried_write_time && CompareFileTime(write_time, &tried_write_time) == 0;
}


// `unload_core` stops the loaded core, removes its hooks, unloads its DLL, and destroys its
// heap. Destroying the heap frees all the core's memory, including blocks the core never freed.
static void unload_core(void) {
    if (!core)
        return;

    // Get the heap first; after `FreeLibrary()`, the core's functions are gone. The heap is
    // destroyed last, since the core's C runtime can still free memory while the DLL unloads.
    HANDLE heap = core->get_core_heap();
    core->stop_core();
    remove_core_hooks();
    FreeLibrary(core_module);
    if (heap)
        HeapDestroy(heap);
    core = NULL;
    core_module = NULL;
    mod_write_log("loader: core unloaded");
}


// `load_core` copies the core file to the temporary folder, loads the copy, and starts the
// core. On failure, it logs why and leaves no core loaded.
static void load_core(void) {
    // Overwriting the copy works because `unload_core()` has already released it.
    if (!CopyFileA(core_path, loaded_core_path, FALSE)) {
        mod_write_log("loader: cannot copy %s to %s (error %lu)", core_path, loaded_core_path,
                      GetLastError());
        return;
    }
    core_module = LoadLibraryA(loaded_core_path);
    if (!core_module) {
        mod_write_log("loader: cannot load %s (error %lu)", loaded_core_path, GetLastError());
        return;
    }

    StartCoreFunction start_core =
        (StartCoreFunction)GetProcAddress(core_module, CORE_START_EXPORT);
    if (!start_core) {
        mod_write_log("loader: %s has no %s", CORE_FILE_NAME, CORE_START_EXPORT);
        FreeLibrary(core_module);
        core_module = NULL;
        return;
    }
    load_count++;
    mod_write_log("loader: core load %d", load_count);
    core = start_core(&core_host);
    // A core of another interface version returns NULL or a `CoreApi` of another layout. Its
    // hooks are removed before the module is freed; a hook left in place would jump into the
    // freed core.
    if (!core || core->api_version != CORE_API_VERSION) {
        mod_write_log("loader: %s refused: its interface version differs from the loader's (%d)",
                      CORE_FILE_NAME, CORE_API_VERSION);
        core = NULL;
        remove_core_hooks();
        FreeLibrary(core_module);
        core_module = NULL;
        return;
    }

    // A core loaded during a mission learns the current map here, not at the next map load.
    if (map_name[0])
        core->note_map_loaded(map_name);
}


// `loader_update_core` loads the core again when its file has changed and is completely written.
// The game hooks call it each frame. It must run on the thread that runs the core's hooks; on
// another thread, the core could be unloaded while one of its functions runs.
void loader_update_core(void) {
    // Read the folder notification and ask for the next one.
    bool has_folder_changed = folder_change_notification != INVALID_HANDLE_VALUE &&
                              WaitForSingleObject(folder_change_notification, 0) == WAIT_OBJECT_0;
    if (has_folder_changed) {
        FindNextChangeNotification(folder_change_notification);
        is_change_pending = true;
    }
    if (!is_change_pending)
        return;

    // Clear the pending change when the file is missing or was already tried. While another
    // program still has the file open, the change stays pending for the next frame.
    FILETIME write_time;
    if (!read_write_time(&write_time) || is_tried_write_time(&write_time)) {
        is_change_pending = false;
        return;
    }
    if (!read_complete_write_time(&write_time))
        return;
    is_change_pending = false;

    // Check the write time read from the open file too. TODO: confirm when this check matters.
    // The time is recorded before the load; otherwise, a file that fails to load would be
    // tried again at each change in the game folder, such as a log write.
    if (is_tried_write_time(&write_time))
        return;
    tried_write_time = write_time;
    has_tried_write_time = true;
    unload_core();
    load_core();
}
