// Texture switch: `TEXTURE_SWITCH_KEY` switches at once between the original game textures and
// the replacement textures in data/textures. The game file open (0x411830) first tries a path as
// a loose file with `CreateFileA`, relative to the working folder data/, and only then the
// archives. A replacement file therefore wins over the archive copy. In original mode, the
// `CreateFileA` hook reports reads of `textures/...` as missing, except for the mod-only files,
// and the game reads the archive copy instead.
//
// The hook replaces the gc.exe import table slot of `CreateFileA`, since the loader's
// `install_hook` only patches function starts with a C function. On a key press, the game
// textures that have a replacement are reloaded in place. docs/game/drawing.md, section
// "Textures", describes the game texture objects.
//
// Addresses are in gc.exe.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "game_object.h"

#define KEY_DOWN_BIT 0x8000                    // bit set by `GetAsyncKeyState()` while held
#define CREATE_FILE_IMPORT_ADDRESS 0x60d124    // import table slot of `CreateFileA`
#define GAME_SETTINGS_POINTER_ADDRESS 0x6a8094 // pointer to the game settings block
#define SETTINGS_FIRST_TEXTURE 0x868           // settings block: head of the game texture list

// Offsets in a game texture
#define TEXTURE_NEXT 0x34                      // next game texture in the list, or NULL
#define TEXTURE_NAME 0x2c                      // name without extension, such as `textures/NAME`
#define TEXTURE_DEVICE_TEXTURE 0x3c            // device texture, which holds the surface

// Offsets of the fields that a device texture holds and the game texture copies
#define TEXTURE_WIDTH 0x10
#define TEXTURE_HEIGHT 0x14
#define TEXTURE_U_SCALE 0x18                   // share of the surface that the image covers
#define TEXTURE_V_SCALE 0x1c
#define TEXTURE_IS_OFFSCREEN_SURFACE 0x20      // set when the load made a 2D offscreen surface

#define RELOAD_TEXTURE_ADDRESS 0x44eb90        // texture reload, thiscall on a device texture
#define BOUND_TEXTURE_ADDRESS 0x6b08d8         // device texture that the texture bind set last
#define LOOSE_TEXTURE_PATTERN "textures\\*.tga" // replacement files, relative to data/
#define TEXTURE_FOLDER_NAME "textures"
#define MOD_TEXTURE_PREFIX "gcsd_"              // name start of the mod-only files
#define MAX_REPLACED_TEXTURES 256              // later replacement files are not reloaded
#define TEXTURE_NAME_BUFFER_SIZE 64            // buffer size, with the terminating zero

typedef HANDLE(WINAPI *CreateFileFunction)(LPCSTR path, DWORD access, DWORD share_mode,
                                           LPSECURITY_ATTRIBUTES security, DWORD disposition,
                                           DWORD flags, HANDLE template_file);
typedef void(THISCALL *ReloadTextureFunction)(void *device_texture);

static CreateFileFunction game_create_file;    // `CreateFileA` that the import slot held
static bool is_import_hooked;
static bool is_original_mode;                  // false at each core load: replacement textures
static bool was_switch_key_down;
// Base names without extension of the replacement files, found at the last key press
static char replaced_names[MAX_REPLACED_TEXTURES][TEXTURE_NAME_BUFFER_SIZE];
static int replaced_count;


// `is_texture_path` returns whether `path` lies in the folder `textures`, with either slash and
// in any letter case.
static bool is_texture_path(const char *path) {
    size_t folder_length = strlen(TEXTURE_FOLDER_NAME);
    if (_strnicmp(path, TEXTURE_FOLDER_NAME, folder_length) != 0)
        return false;
    return path[folder_length] == '/' || path[folder_length] == '\\';
}


// `is_mod_texture` returns whether the file name in `path` starts with `MOD_TEXTURE_PREFIX`, in
// any letter case. Such files exist only in the mod, such as the title screen logo, and have no
// archive copy. Hidden in original mode, they would fail to load.
static bool is_mod_texture(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    const char *separator = slash > backslash ? slash : backslash;
    const char *base_name = separator ? separator + 1 : path;
    return _strnicmp(base_name, MOD_TEXTURE_PREFIX, strlen(MOD_TEXTURE_PREFIX)) == 0;
}


// `hook_create_file` replaces `CreateFileA` for gc.exe. In original mode, it fails each read of a
// file in `textures`, except the mod-only files, and the game file open (0x411830) then reads the
// archive copy. Writes and other files go to the real `CreateFileA`.
static HANDLE WINAPI hook_create_file(LPCSTR path, DWORD access, DWORD share_mode,
                                      LPSECURITY_ATTRIBUTES security, DWORD disposition,
                                      DWORD flags, HANDLE template_file) {
    bool is_reading = access == GENERIC_READ && disposition == OPEN_EXISTING;
    bool is_hidden_texture_read =
        path && is_reading && is_texture_path(path) && !is_mod_texture(path);
    if (is_original_mode && is_hidden_texture_read) {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    return game_create_file(path, access, share_mode, security, disposition, flags,
                            template_file);
}


// `write_import` writes `function` into the gc.exe import table slot of `CreateFileA`, and
// restores the page protection. Returns false if the slot cannot be made writable.
static bool write_import(CreateFileFunction function) {
    void *slot = (void *)CREATE_FILE_IMPORT_ADDRESS;
    DWORD old_protection;
    if (!VirtualProtect(slot, sizeof function, PAGE_READWRITE, &old_protection))
        return false;
    memcpy(slot, &function, sizeof function);
    VirtualProtect(slot, sizeof function, old_protection, &old_protection);
    return true;
}


// `install_texture_switch` keeps the `CreateFileA` that the import slot holds, for the calls that
// the hook passes on and for `stop_texture_switch`, then writes the hook into the slot.
void install_texture_switch(void) {
    memcpy(&game_create_file, (const void *)CREATE_FILE_IMPORT_ADDRESS, sizeof game_create_file);
    is_import_hooked = write_import(hook_create_file);
    if (!is_import_hooked)
        write_log("texture switch: could not hook CreateFileA; F11 shows the mod textures only");
}


// `stop_texture_switch` writes the kept `CreateFileA` back into the import slot. As with the
// device vtable in `stop_ui_scale`, the slot would otherwise point into the unloaded core.
void stop_texture_switch(void) {
    if (is_import_hooked)
        write_import(game_create_file);
    is_import_hooked = false;
}


// `is_original_texture_mode` returns whether the game reads the original textures from its
// archives instead of the replacement files.
bool is_original_texture_mode(void) {
    return is_original_mode;
}


// `find_replaced_textures` fills `replaced_names` with the names of the .tga files in
// data/textures, without their extension. The working folder of the game is data/.
static void find_replaced_textures(void) {
    replaced_count = 0;
    WIN32_FIND_DATAA found;
    HANDLE search = FindFirstFileA(LOOSE_TEXTURE_PATTERN, &found);
    if (search == INVALID_HANDLE_VALUE)
        return;

    // Names longer than the buffer are cut, and then match no game texture.
    do {
        if (replaced_count >= MAX_REPLACED_TEXTURES)
            break;
        char *name = replaced_names[replaced_count];
        strncpy(name, found.cFileName, TEXTURE_NAME_BUFFER_SIZE - 1);
        name[TEXTURE_NAME_BUFFER_SIZE - 1] = '\0';
        char *extension = strrchr(name, '.');
        if (extension)
            *extension = '\0';
        replaced_count++;
    } while (FindNextFileA(search, &found));
    FindClose(search);
}


// `is_replaced_texture` returns whether the base name of the game texture name `texture_name`,
// after its last slash or backslash, matches a name in `replaced_names`, in any letter case.
static bool is_replaced_texture(const char *texture_name) {
    const char *slash = strrchr(texture_name, '/');
    const char *backslash = strrchr(texture_name, '\\');
    ptrdiff_t base_index = 0;
    if (slash)
        base_index = slash - texture_name + 1;
    ptrdiff_t after_backslash_index = backslash ? backslash - texture_name + 1 : 0;
    if (after_backslash_index > base_index)
        base_index = after_backslash_index;
    const char *base_name = &texture_name[base_index];
    for (int name_index = 0; name_index < replaced_count; name_index++) {
        if (_stricmp(base_name, replaced_names[name_index]) == 0)
            return true;
    }
    return false;
}


// `reload_texture` loads the file of the game texture `texture` again, through the game texture
// reload (0x44eb90), which releases the surface of the device texture and runs the load.
static void reload_texture(void *texture) {
    void *device_texture = read_pointer(texture, TEXTURE_DEVICE_TEXTURE);
    if (!device_texture)
        return;
    ((ReloadTextureFunction)RELOAD_TEXTURE_ADDRESS)(device_texture);

    // The game texture keeps copies of these device texture fields, which the new file can
    // change. The game's renderer reload (0x44ebb0) copies them back in the same way.
    write_int(texture, TEXTURE_WIDTH, read_int(device_texture, TEXTURE_WIDTH));
    write_int(texture, TEXTURE_HEIGHT, read_int(device_texture, TEXTURE_HEIGHT));
    write_float(texture, TEXTURE_U_SCALE, read_float(device_texture, TEXTURE_U_SCALE));
    write_float(texture, TEXTURE_V_SCALE, read_float(device_texture, TEXTURE_V_SCALE));
    write_byte(texture, TEXTURE_IS_OFFSCREEN_SURFACE,
               read_byte(device_texture, TEXTURE_IS_OFFSCREEN_SURFACE));
}


// `reload_replaced_textures` reloads each loaded game texture that has a name in
// `replaced_names`, and returns how many it reloaded. The hook decides which file each reload
// reads: the replacement file in mod mode, or the archive copy in original mode.
static int reload_replaced_textures(void) {
    const void *settings = *(void **)GAME_SETTINGS_POINTER_ADDRESS;
    if (!settings)
        return 0;

    // The list names keep their folder, such as `textures/NAME`; only their base names are
    // compared.
    int reloaded_count = 0;
    void *texture = read_pointer(settings, SETTINGS_FIRST_TEXTURE);
    for (; texture; texture = read_pointer(texture, TEXTURE_NEXT)) {
        const char *name = read_pointer(texture, TEXTURE_NAME);
        if (!name || !is_replaced_texture(name))
            continue;
        reload_texture(texture);
        reloaded_count++;
    }

    // The texture bind (0x44eb30) skips `SetTexture` for the device texture that it bound last.
    // Without this reset, the device could keep the released surface of a reloaded texture.
    *(void **)BOUND_TEXTURE_ADDRESS = NULL;
    return reloaded_count;
}


// `note_texture_switch_frame` flips the mode when `TEXTURE_SWITCH_KEY` goes down, and logs the
// mode and the number of reloaded textures. Holding the key does not flip it again.
void note_texture_switch_frame(void) {
    bool is_key_down = (GetAsyncKeyState(TEXTURE_SWITCH_KEY) & KEY_DOWN_BIT) != 0;
    bool is_press = is_key_down && !was_switch_key_down;
    was_switch_key_down = is_key_down;
    if (!is_press || !is_import_hooked)
        return;

    // The replacement files are listed again at each press, which picks up files added during
    // the game.
    is_original_mode = !is_original_mode;
    find_replaced_textures();
    int reloaded_count = reload_replaced_textures();
    write_log("texture switch: %s textures, %d reloaded",
              is_original_mode ? "original" : "mod", reloaded_count);
}
