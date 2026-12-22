// This file starts the loader, writes its log file gcsd.log, and finds the game folder path. The
// core writes to the same log through `api::CoreHost_.writeLogLine`.
#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <windows.h>

#include "mod.h"
#include "loader.h"
#include "version.h"

using namespace std;

namespace {

constexpr const char *logFileName = "gcsd.log";        // Written in the game folder.
constexpr int logLineLimit = 1000;        // `rewriteLog()` shortens the log at this line count.
constexpr int keptLineCount = 900;        // Newest lines written back to the shortened log file.
constexpr int logLineBytes = 1024;        // Buffer size of one line; longer lines are cut.

char LogPath[MAX_PATH];
int LogLineCount;        // Lines in the log file, including the "removed" note.
// Ring buffer of the newest log lines, which `rewriteLog()` writes back to the shortened file.
char KeptLines[keptLineCount][logLineBytes];
int NextKeptLineIndex;        // Slot of the next line, also the oldest line once the buffer is
                              // full.
// Ends with a backslash, or is empty when unknown; a loaded core stores a pointer to it.
array<char, MAX_PATH> GameFolderPath;
FILE *LogFile;        // `nullptr` when gcsd.log could not be opened, and nothing is logged.


// `findGameFolder` returns the gc.exe folder, with its trailing backslash; on failure, it returns
// an empty path, and files open in the current folder.
array<char, MAX_PATH> findGameFolder() {
    array<char, MAX_PATH> path = {};
    int length = static_cast<int>(GetModuleFileNameA(nullptr, path.data(), MAX_PATH));

    // A length of `MAX_PATH` means that the path was cut and could name the wrong folder.
    if (length == 0 || length >= MAX_PATH)
        return {};
    char *lastSeparator = strrchr(path.data(), '\\');
    if (lastSeparator)
        lastSeparator[1] = '\0';
    return path;
}


// `rewriteLog` empties the log `File` at `path` and writes back the ring buffer `lines`, from
// oldest to newest. It returns the reopened file, or `nullptr` when it cannot reopen it.
FILE *rewriteLog(FILE *File,
                 const char *path,
                 const char (&lines)[keptLineCount][logLineBytes],
                 int oldestIndex) {

    File = freopen(path, "w", File);
    if (!File)
        return nullptr;

    // The ring buffer is full here, since `logLineLimit` is above `keptLineCount`.
    fputs("(older lines of the log removed)\n", File);
    for (int i = 0; i < keptLineCount; i++) {
        int index = (oldestIndex + i) % keptLineCount;
        fputs(lines[index], File);
        fputc('\n', File);
    }
    fflush(File);
    return File;
}

}        // --------------------- END namespace ---------------------


// `mod::writeLog` formats one line like `printf` and appends it to gcsd.log, adding the newline.
// It flushes each line; otherwise, the lines still in the buffer would be lost in a game crash.
void mod::writeLog(const char *format, ...) {
    if (!LogFile)
        return;

    // Formatting in the ring buffer slot saves a copy for a later `rewriteLog()` call.
    char *line = KeptLines[NextKeptLineIndex];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, logLineBytes, format, arguments);
    va_end(arguments);
    NextKeptLineIndex = (NextKeptLineIndex + 1) % keptLineCount;

    // Shortening the file at the line limit bounds its size through long game sessions.
    fputs(line, LogFile);
    fputc('\n', LogFile);
    fflush(LogFile);
    LogLineCount++;
    if (LogLineCount < logLineLimit)
        return;

    // The rewritten file holds the kept lines and the "removed" note.
    LogFile = rewriteLog(LogFile, LogPath, KeptLines, NextKeptLineIndex);
    LogLineCount = keptLineCount + 1;
}


// `mod::start` runs from `DllMain` before gc.exe code: it opens a new gcsd.log, prepares the core
// reloads, and installs the hooks, unless `loader::checkGameBuild` rejects the gc.exe build.
void mod::start() {
    GameFolderPath = findGameFolder();
    int pathLength = snprintf(LogPath, sizeof LogPath, "%s%s", GameFolderPath.data(), logFileName);

    // A cut path would name another file: the log is not opened, and nothing is logged.
    if (pathLength < MAX_PATH)
        LogFile = fopen(LogPath, "w");
    mod::writeLog("mod: gcsd %s loaded (core interface %d)", RELEASE_VERSION, api::layoutVersion);
    if (!loader::checkGameBuild(GameFolderPath.data()))
        return;

    // The first `loader::updateCore` call loads the core, since `DllMain` holds the loader lock.
    loader::prepareCoreReloads(GameFolderPath.data());
    loader::installGameHooks();
}
