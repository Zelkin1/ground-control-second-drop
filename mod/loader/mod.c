// This file starts the loader, writes its log file gcsd.log, and finds the game folder path. The
// core writes to the same log through `CoreHost.write_log_line`.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "loader.h"
#include "version.h"

#define LOG_FILE_NAME "gcsd.log"       // Written in the game folder.
#define LOG_LINE_LIMIT 1000            // `rewrite_log()` shortens the log file at this line count.
#define LOG_KEPT_LINES 900             // Number of newest lines that the shortened log file keeps.
#define LOG_LINE_BYTES 1024            // Buffer size of one line; longer lines are cut.

static FILE *log_file;        // NULL when gcsd.log could not be opened; nothing is logged then.
static char log_path[MAX_PATH];
static int log_line_count;        // Lines in the log file, including the "removed" note.

// Ring buffer of the newest log lines, for `rewrite_log()`. `next_kept_index` is the slot of
// the next line. Once the buffer is full, this slot also holds the oldest kept line.
static char kept_lines[LOG_KEPT_LINES][LOG_LINE_BYTES];
static int next_kept_index;

static char game_folder_path[MAX_PATH];        // Ends with a backslash, or is empty when unknown.


// `find_game_folder` stores the folder of gc.exe in `game_folder_path`, with its trailing
// backslash; callers append file names to it directly. On failure, the path stays empty, and
// files are then opened in the current folder.
static void find_game_folder(void) {
    DWORD path_length = GetModuleFileNameA(NULL, game_folder_path, MAX_PATH);

    // A length of `MAX_PATH` means that the path was cut and could name the wrong folder.
    if (path_length == 0 || path_length >= MAX_PATH) {
        game_folder_path[0] = '\0';
        return;
    }
    char *last_separator = strrchr(game_folder_path, '\\');
    if (last_separator)
        last_separator[1] = '\0';
}


// `mod_get_game_folder_path` returns the folder of gc.exe, ending with a backslash, or an empty
// string when it is unknown.
const char *mod_get_game_folder_path(void) {
    return game_folder_path;
}


// `rewrite_log` empties gcsd.log and writes back only the `LOG_KEPT_LINES` newest lines, from
// oldest to newest. This keeps the log file small during long game sessions.
static void rewrite_log(void) {
    log_file = freopen(log_path, "w", log_file);
    if (!log_file)
        return;

    // The ring buffer is full here, since `LOG_LINE_LIMIT` is above `LOG_KEPT_LINES`, and its
    // oldest line is at `next_kept_index`.
    fputs("(older lines of the log removed)\n", log_file);
    for (int line_offset = 0; line_offset < LOG_KEPT_LINES; line_offset++) {
        int line_index = (next_kept_index + line_offset) % LOG_KEPT_LINES;
        fputs(kept_lines[line_index], log_file);
        fputc('\n', log_file);
    }
    fflush(log_file);
    log_line_count = LOG_KEPT_LINES + 1;
}


// `mod_write_log` formats one line like `printf` and appends it to gcsd.log, adding the newline.
// It flushes each line; otherwise, a game crash would lose the lines still in the buffer.
void mod_write_log(const char *format, ...) {
    if (!log_file)
        return;

    // Format the line straight into its ring buffer slot. The slot keeps it for `rewrite_log()`.
    char *line = kept_lines[next_kept_index];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, LOG_LINE_BYTES, format, arguments);
    va_end(arguments);
    next_kept_index = (next_kept_index + 1) % LOG_KEPT_LINES;

    // Append the line, and shorten the file once it reaches the line limit.
    fputs(line, log_file);
    fputc('\n', log_file);
    fflush(log_file);
    log_line_count++;
    if (log_line_count >= LOG_LINE_LIMIT)
        rewrite_log();
}


// `mod_write_log_line` appends `line` to gcsd.log as it is. The core logs through it, and `%`
// signs in `line` are not read as format codes.
void mod_write_log_line(const char *line) {
    mod_write_log("%s", line);
}


// `mod_start` starts the loader from `DllMain`, before gc.exe runs its own code: it opens a new
// gcsd.log, prepares the core reloads, and installs the game hooks. When `loader_check_game_build`
// (exe_check.c) rejects the gc.exe build, the game runs without the mod.
void mod_start(void) {
    find_game_folder();
    snprintf(log_path, sizeof log_path, "%s%s", game_folder_path, LOG_FILE_NAME);
    log_file = fopen(log_path, "w");
    mod_write_log("mod: gcsd %s loaded (core interface %d)", RELEASE_VERSION, CORE_API_VERSION);
    if (!loader_check_game_build())
        return;

    // The core is loaded later, by the first `loader_update_core()` call from a game hook. Windows
    // advises against loading DLLs inside `DllMain`, since `DllMain` runs under the loader lock.
    loader_prepare_core_reloads();
    loader_install_game_hooks();
}
