// Addresses in gc.exe of the game sound and music functions and data, found by reverse
// engineering. Each `*_STOLEN_BYTES` count is the length of the whole instructions at the
// function start that a hook overwrites, read from the disassembly; a wrong count would cut an
// instruction.

#ifndef GC_SOUND_H
#define GC_SOUND_H

#define STOP_LOADING_MUSIC_ADDRESS 0x4a4d00        // `SessionClient::StopLoadingMusic`
#define STOP_LOADING_MUSIC_STOLEN_BYTES 5
#define UPDATE_ANNOUNCEMENTS_ADDRESS 0x4c3070        // `IGMessageQueue::Update`
#define UPDATE_ANNOUNCEMENTS_STOLEN_BYTES 7
#define TO_DECIBELS_ADDRESS 0x53b4c0        // volume from 0 to 1, to hundredths of a decibel
#define STREAM_PLAY_ADDRESS 0x53c780
#define EMITTER_STOP_ADDRESS 0x53d790
// Tail of a game function that returns -1, used as the sound slot of a silent emitter vtable.
#define NO_SOUND_FUNCTION_ADDRESS 0x53f4c0
#define LOWERED_FACTOR_ADDRESS 0x611f74        // voice factor while a mission message shows
#define EMITTER_VTABLE_ADDRESS 0x6128ec
#define SOUND_MANAGER_POINTER_ADDRESS 0xc09724
#define VOICE_VOLUME_ADDRESS 0xc09740        // in hundredths of a decibel

#endif
