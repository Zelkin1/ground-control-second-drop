// This file checks at start-up that gc.exe is the build that the mod addresses come from. The
// addresses in mod/game/gc_*.h hold only for gc.exe 1.0.1.1; in another build, a hook could
// patch code at the wrong place and crash the game. The `exe_check` setting is off by default,
// and the loader then only logs a mismatch and installs its hooks anyway. With it on, the loader
// installs no hooks, and the game runs without the mod. The check runs once, when the loader
// starts, and a changed setting takes effect at the next game start.
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "loader.h"
#include "gc_application.h"

#define SETTING_LINE_SIZE 256        // one settings line; longer lines come in pieces
#define EXE_CHECK_SETTING "exe_check"


// `read_exe_timestamp` returns the `TimeDateStamp` field of the PE file header of the running
// gc.exe. The image starts with the DOS header, and its `e_lfanew` field holds the offset of
// the PE headers from the image start.
static DWORD read_exe_timestamp(void) {
    const uint8_t *image = (const uint8_t *)GetModuleHandleA(NULL);
    const IMAGE_DOS_HEADER *dos_header = (const IMAGE_DOS_HEADER *)image;
    const IMAGE_NT_HEADERS *nt_headers = (const IMAGE_NT_HEADERS *)&image[dos_header->e_lfanew];
    return nt_headers->FileHeader.TimeDateStamp;
}


// `trim_spaces` cuts the white space off the end of `text` in place, and returns a pointer to
// its first character that is not white space.
static char *trim_spaces(char *text) {
    while (isspace((unsigned char)*text))
        text++;
    char *end = &text[strlen(text)];
    while (end > text && isspace((unsigned char)end[-1]))
        end--;
    *end = '\0';
    return text;
}


// `read_exe_check_setting` tells whether the `exe_check` line of the settings file in the game
// folder says `true`. The core reads all other settings, but the build check runs in the loader
// before any core is loaded, and it parses this one line itself. Without the file, the setting
// is off.
static bool read_exe_check_setting(void) {
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s%s", mod_get_game_folder_path(), CONFIG_FILE_NAME);
    FILE *file = fopen(path, "r");
    if (!file)
        return false;

    // Each line holds `name = value`, with an optional comment after `#`. When the setting
    // appears more than once, its last line counts.
    bool is_on = false;
    char line[SETTING_LINE_SIZE];
    while (fgets(line, sizeof line, file)) {
        char *comment = strchr(line, '#');
        if (comment)
            *comment = '\0';
        char *separator = strchr(line, '=');
        if (!separator)
            continue;
        *separator = '\0';
        if (!strcmp(trim_spaces(line), EXE_CHECK_SETTING))
            is_on = !strcmp(trim_spaces(&separator[1]), "true");
    }
    fclose(file);
    return is_on;
}


// `loader_check_game_build` compares the build timestamp of the running gc.exe with
// `GC_EXE_TIMESTAMP` and logs a mismatch. It returns whether the loader should install its hooks:
// always for the known build, and for another build only while the `exe_check` setting is off.
bool loader_check_game_build(void) {
    DWORD timestamp = read_exe_timestamp();
    if (timestamp == GC_EXE_TIMESTAMP)
        return true;
    bool is_exe_check_on = read_exe_check_setting();
    mod_write_log("loader: gc.exe build 0x%08lx differs from the build of the mod (0x%08lx): %s",
                  timestamp, (unsigned long)GC_EXE_TIMESTAMP,
                  is_exe_check_on ? "no hooks, the game runs without the mod"
                                  : "hooks installed, since exe_check is off");
    return !is_exe_check_on;
}
