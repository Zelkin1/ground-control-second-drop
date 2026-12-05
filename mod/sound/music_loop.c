// This file keeps the loading music on repeat (`music_loop` in gcsd_settings.ini). Like
// `music_loop_pause`, the setting is on the "second drop" tab of the game options. The game plays
// a random music track while a mission loads, then fades it out once the mission runs. This hook
// keeps the loading music playing, unless the mission soundtrack is music itself. The game starts
// every music stream with its loop flag set; the kept stream therefore repeats. With a
// `music_loop_pause` above 0 in gcsd_settings.ini, the stream instead plays to its end and starts
// again after that pause.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "sound.h"
#include "game_object.h"
#include "gc_sessions.h"
#include "gc_sound.h"

// Calling convention of the game's `stdcall` functions (32-bit MSVC code). `THISCALL` for the game
// methods comes from game_object.h.
#define STDCALL __attribute__((stdcall))

// `SessionClient::StopLoadingMusic` (`STOP_LOADING_MUSIC_ADDRESS`) runs at each session update.
// It starts the 5-second fade-out of the loading music and deletes the stream once it has stopped.

// `SessionClient` fields: loading music stream, and flag set once the game fade-out has started.
#define CLIENT_LOADING_MUSIC 0x0
#define CLIENT_IS_FADE_OUT_STARTED 0x4

// The mission soundtrack (`CL_SoundTrack`) is stored inside `CL_Session`. Its fields are the
// stream of the current track and the path of the track file.
#define SESSION_SOUNDTRACK 0x24
#define SOUNDTRACK_CURRENT_TRACK 0x0
#define SOUNDTRACK_TRACK_PATH 0x8

// Ambient loops are files such as `AmbDesertNight.mpd`; music tracks are `TRACKn.MPD`.
#define AMBIENT_FILE_PREFIX "amb"

// Fields of the game MP3 stream (`SE_StreamMp3`): DirectSound buffer, flag of a running fade-in
// or fade-out, and the DirectSound volume in hundredths of a decibel. `SET_VOLUME_OFFSET` is the
// byte offset of `IDirectSoundBuffer::SetVolume` in the buffer vtable (slot 15).
#define STREAM_SOUND_BUFFER 0x10
#define STREAM_IS_FADING 0x1c
#define STREAM_VOLUME 0x34
#define SET_VOLUME_OFFSET 0x3c

// More `SE_StreamMp3` fields: the handle of its update thread, and its playing and loop flags.
// `IS_UPDATE_THREADED` and `IS_NOT_LOOPING` are the arguments of the stream play function
// (`STREAM_PLAY_ADDRESS`).
#define STREAM_UPDATE_THREAD 0x0
#define STREAM_IS_PLAYING 0xc
#define STREAM_IS_LOOPING 0xd
#define IS_UPDATE_THREADED 1
#define IS_NOT_LOOPING 0
#define MILLISECONDS_PER_SECOND 1000

typedef void(THISCALL *StopLoadingMusicFunction)(void *session_client);
typedef long(STDCALL *SetVolumeFunction)(void *sound_buffer, long volume);
typedef uint8_t(THISCALL *StreamPlayFunction)(void *stream, int is_threaded, int is_looping);

// Trampoline to the original `StopLoadingMusic`.
static StopLoadingMusicFunction original_stop_loading_music;
// Last streams logged as kept and as replaced. The hook runs at each session update, and the log
// gets only one line per stream.
static const void *kept_stream;
static const void *replaced_stream;

// The stream that waits through the pause before it plays again, and the `GetTickCount` time
// when it stopped.
static const void *paused_stream;
static DWORD stop_milliseconds;
// The hook reads the `music_loop` and `music_loop_pause` settings of the mod config at each call.
// A change in the options then needs no game restart.
static const ModConfig *music_config;


// `get_pause_milliseconds` returns the pause of `music_loop_pause` before the kept stream plays
// again.
static DWORD get_pause_milliseconds(void) {
    return (DWORD)music_config->music_loop_pause_seconds * MILLISECONDS_PER_SECOND;
}


// `is_ambient_track` tells whether the file name in `track_path` starts with "amb", in any case.
static bool is_ambient_track(const char *track_path) {
    const char *slash = strrchr(track_path, '/');
    const char *file_name = slash ? slash + 1 : track_path;
    return _strnicmp(file_name, AMBIENT_FILE_PREFIX, strlen(AMBIENT_FILE_PREFIX)) == 0;
}


// `copy_stream_volume` gives `target_stream` the volume of `source_stream`, in the stream field
// and in its DirectSound buffer, as the game function that sets a stream volume (0x53c8b0) does.
static void copy_stream_volume(void *target_stream, const void *source_stream) {
    int volume = gc_read_int(source_stream, STREAM_VOLUME);
    if (gc_read_int(target_stream, STREAM_VOLUME) == volume)
        return;
    gc_write_int(target_stream, STREAM_VOLUME, volume);

    // While a fade runs, the buffer gets the stored volume later: the stream update thread
    // passes it to the buffer when the fade ends.
    if (gc_read_byte(target_stream, STREAM_IS_FADING))
        return;
    void *sound_buffer = gc_read_pointer(target_stream, STREAM_SOUND_BUFFER);
    const void *vtable = gc_read_pointer(sound_buffer, 0);
    SetVolumeFunction set_volume = gc_read_pointer(vtable, SET_VOLUME_OFFSET);
    set_volume(sound_buffer, volume);
}


// `repeat_after_pause` lets `stream` play to its end, then plays it again from the start once it
// has been stopped for the pause of `get_pause_milliseconds`.
static void repeat_after_pause(void *stream) {
    // Without the loop flag, the buffer fill (0x53cd90) stops the stream at its end instead of
    // starting it over.
    if (gc_read_byte(stream, STREAM_IS_PLAYING)) {
        gc_write_byte(stream, STREAM_IS_LOOPING, IS_NOT_LOOPING);
        paused_stream = NULL;
        return;
    }

    // The pause starts at the first call that finds the stream stopped.
    DWORD now_milliseconds = GetTickCount();
    if (stream != paused_stream) {
        paused_stream = stream;
        stop_milliseconds = now_milliseconds;
        return;
    }
    if (now_milliseconds - stop_milliseconds < get_pause_milliseconds())
        return;

    // The update thread ended at the stop but left its handle in the stream, and the thread
    // maker (0x53d070) starts no thread while a handle is set. The play function (0x53c780) calls
    // 0x53cfe0 and rewinds the file.
    gc_write_pointer(stream, STREAM_UPDATE_THREAD, NULL);
    StreamPlayFunction play = (StreamPlayFunction)STREAM_PLAY_ADDRESS;
    bool is_started = play(stream, IS_UPDATE_THREADED, IS_NOT_LOOPING);
    paused_stream = NULL;
    if (is_started)
        mod_write_log("music_loop: music starts again after the pause");
    else
        mod_write_log("music_loop: music failed to start again");
}


// `hook_stop_loading_music` skips the fade-out of the loading music while `music_loop` is on and
// the mission soundtrack is an ambient loop or is not set. The stream then stays with
// `SessionClient` and loops, or repeats after the pause; the session teardown deletes it.
static void THISCALL hook_stop_loading_music(void *session_client) {
    void *stream = gc_read_pointer(session_client, CLIENT_LOADING_MUSIC);
    bool is_fade_out_started = gc_read_byte(session_client, CLIENT_IS_FADE_OUT_STARTED) != 0;
    if (!stream || is_fade_out_started || !music_config->is_music_loop_on) {
        original_stop_loading_music(session_client);
        return;
    }

    // A music soundtrack would play over the loading music. The game fade-out runs instead.
    const void *session = gc_read_pointer(session_client, CLIENT_SESSION);
    const void *soundtrack = gc_get_field_address(session, SESSION_SOUNDTRACK);
    const void *track = gc_read_pointer(soundtrack, SOUNDTRACK_CURRENT_TRACK);
    const char *track_path = gc_read_pointer(soundtrack, SOUNDTRACK_TRACK_PATH);
    if (track && !is_ambient_track(track_path)) {
        if (stream != replaced_stream)
            mod_write_log("music_loop: the soundtrack %s replaces the loading music", track_path);
        replaced_stream = stream;
        original_stop_loading_music(session_client);
        return;
    }

    // The game changes the volume of the ambient stream for the music option and while a
    // message box shows. Without the copy, the loading music would ignore both.
    if (stream != kept_stream)
        mod_write_log("music_loop: loading music kept");
    kept_stream = stream;
    if (track)
        copy_stream_volume(stream, track);
    if (get_pause_milliseconds() > 0)
        repeat_after_pause(stream);
}


// `music_loop_install_hook` installs the hook, also while `music_loop` is off. On failure, the
// loading music fades out as in the base game.
void music_loop_install_hook(InstallHookFunction install_hook, const ModConfig *config) {
    music_config = config;
    kept_stream = NULL;
    replaced_stream = NULL;
    paused_stream = NULL;
    original_stop_loading_music =
        install_hook(STOP_LOADING_MUSIC_ADDRESS, STOP_LOADING_MUSIC_STOLEN_BYTES,
                     (const void *)hook_stop_loading_music);
    if (!original_stop_loading_music)
        mod_write_log("music_loop: hook of the loading music failed: the music fades out "
                      "as in the base game");
}
