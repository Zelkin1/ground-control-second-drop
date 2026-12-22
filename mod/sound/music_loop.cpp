// This file plays the loading music on repeat (`music_loop` in gcsd_settings.ini). Like
// `music_loop_pause`, the setting is on the "second drop" tab of the game options. The game plays
// a random music track while a mission loads, then fades it out once the mission runs. The hook
// skips this fade-out, unless the mission soundtrack is music itself. Because the game starts
// every music stream with its loop flag set, the loading music then repeats. With a
// `music_loop_pause` above 0 in gcsd_settings.ini, the stream instead plays to its end and starts
// again after that pause.

#include <cstdint>
#include <cstring>
#include <windows.h>
#include <dsound.h>

#include "mod.h"
#include "text.h"
#include "sound.h"
#include "game_object.h"
#include "gc_sessions.h"
#include "gc_sound.h"

using namespace std;

namespace {

constexpr int msPerSec = 1000;

// Trampoline to the original `StopLoadingMusic`.
struct Originals_ {
    gc::StopLoadingMusicFunction stopLoadingMusic = nullptr;
};

// Streams that the hook tracks from one session update to the next.
struct StreamState_ {
    // Streams most recently logged as repeated and as replaced, so that each is logged once.
    const void *loggedRepeatedStream = nullptr;
    const void *loggedReplacedStream = nullptr;
    // Stream that waits out the pause, and the time it stopped, from `GetTickCount`.
    const void *pausedStream = nullptr;
    uint32_t pauseStartMs = 0;
};

constinit Originals_ Orig;
constinit StreamState_ StreamState;

// Mod settings, read at each hook call so that a change in the options needs no game restart.
constinit const settings::ModConfig_ *MusicConfig = nullptr;


// `isAmbientTrack` tells whether the file name in `path` starts with "amb", in any letter case.
bool isAmbientTrack(const char *path) {
    int nameIndex = findFolderLength(path);
    bool isAmbient =
        _strnicmp(&path[nameIndex], gc::ambientFilePrefix, strlen(gc::ambientFilePrefix)) == 0;
    return isAmbient;
}


// `copyStreamVolume` writes the volume of `sourceStream` to the volume field of `targetStream`
// and to its DirectSound buffer, as the game function that sets a stream volume (0x53c8b0) does.
void copyStreamVolume(void *targetStream, const void *sourceStream) {
    int volume = gc::readInt(sourceStream, gc::streamVolume);
    if (gc::readInt(targetStream, gc::streamVolume) == volume)
        return;
    gc::writeInt(targetStream, gc::streamVolume, volume);

    // The stream update thread passes the stored volume to the buffer when a fade ends.
    if (gc::readByte(targetStream, gc::streamIsFading) != 0)
        return;
    gc::readPointer(targetStream, gc::streamSoundBuffer)->SetVolume(volume);
}


// `repeatAfterPause` lets `stream` play to its end, then plays it again from the start once it
// has been stopped for `pauseMs`. The paused stream and its stop time are stored in `StreamState`.
void repeatAfterPause(void *stream, int pauseMs, StreamState_ &StreamState) {
    // Without the loop flag, the buffer fill (0x53cd90) stops the stream at its end.
    if (gc::readByte(stream, gc::streamIsPlaying) != 0) {
        gc::writeByte(stream, gc::streamIsLooping, 0);
        StreamState.pausedStream = nullptr;
        return;
    }
    // The pause starts at the first call that finds the stream stopped.
    uint32_t nowMs = GetTickCount();
    if (stream != StreamState.pausedStream) {
        StreamState.pausedStream = stream;
        StreamState.pauseStartMs = nowMs;
        return;
    }
    // The tick count wraps every 49.7 days; the unsigned difference is right across the wrap.
    if (nowMs - StreamState.pauseStartMs < static_cast<uint32_t>(pauseMs))
        return;

    // The thread maker (0x53d070) starts no update thread while the ended one's handle is set.
    gc::writePointer(stream, gc::streamUpdateThread, nullptr);
    bool isThreaded = true;
    bool isLooping = false;
    bool isStarted = gc::playStream(stream, isThreaded, isLooping);
    StreamState.pausedStream = nullptr;
    if (isStarted)
        mod::writeLog("music_loop: music starts again after the pause");
    else
        mod::writeLog("music_loop: music failed to start again");
}


// `hookStopLoadingMusic` skips the fade-out of the loading music while `music_loop` is on and
// the mission soundtrack is ambient or not set, so that the music repeats until the session ends.
void __thiscall hookStopLoadingMusic(void *sessionClient) {
    void *loadingStream = gc::readPointer(sessionClient, gc::clientLoadingMusic);
    bool isFadeOutStarted = gc::readByte(sessionClient, gc::clientIsFadeOutStarted) != 0;
    if (!loadingStream || isFadeOutStarted || !MusicConfig->isMusicLoopOn) {
        Orig.stopLoadingMusic(sessionClient);
        return;
    }
    // A music soundtrack would play over the loading music.
    const void *session = gc::readPointer(sessionClient, gc::clientSession);
    const void *soundtrack = gc::getFieldAddress(session, gc::clientSessionSoundtrack);
    const void *trackStream = gc::readPointer(soundtrack, gc::soundtrackStream);
    const char *path = gc::readPointer(soundtrack, gc::soundtrackTrackPath);
    if (trackStream && !isAmbientTrack(path)) {
        if (loadingStream != StreamState.loggedReplacedStream)
            mod::writeLog("music_loop: the soundtrack %s replaces the loading music", path);
        StreamState.loggedReplacedStream = loadingStream;
        Orig.stopLoadingMusic(sessionClient);
        return;
    }
    if (loadingStream != StreamState.loggedRepeatedStream)
        mod::writeLog("music_loop: the loading music is not faded out");
    StreamState.loggedRepeatedStream = loadingStream;

    // The game changes only the ambient stream volume, for the music option and message boxes.
    if (trackStream)
        copyStreamVolume(loadingStream, trackStream);
    int pauseMs = MusicConfig->musicLoopPauseSec * msPerSec;
    if (pauseMs > 0)
        repeatAfterPause(loadingStream, pauseMs, StreamState);
}

}        // --------------------- END namespace ---------------------


// `music::installHook` installs the hook, also while `music_loop` is off. On failure, the
// loading music fades out as in the base game.
void music::installHook(api::InstallHookFunction installGameHook,
                        const settings::ModConfig_ &Config) {
    MusicConfig = &Config;
    Orig.stopLoadingMusic = mod::installTypedHook<&hookStopLoadingMusic>(
        installGameHook, gc::stopLoadingMusicAddress, gc::stopLoadingMusicStolenBytes);
    if (!Orig.stopLoadingMusic)
        mod::writeLog("music_loop: hook of the loading music failed: the music fades out "
                      "as in the base game");
}
