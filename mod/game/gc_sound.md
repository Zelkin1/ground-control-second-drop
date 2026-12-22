# gc_sound.h

This header holds the gc.exe addresses, field offsets, and function types of the game sound and music, found by reverse engineering, with typed wrappers that call the functions and read and write the data. Each `*StolenBytes` count is the length of the whole instructions at the function start that a hook overwrites, read from the disassembly; a wrong count would cut an instruction.

- `IDirectSoundBuffer`: DirectSound buffer of `gc::channelBuffer` and `gc::streamSoundBuffer`, defined in dsound.h.

- `stopLoadingMusicAddress`, `stopLoadingMusicStolenBytes`: `SessionClient::StopLoadingMusic` runs at each session update. It starts the 5-second fade-out of the loading music and deletes the stream once it has stopped (docs/game/sound.md).
- `updateAnnouncementsAddress`, `updateAnnouncementsStolenBytes`: `IGMessageQueue::Update`
- `convertToDirectSoundVolumeAddress`: volume conversion: a volume from 0 to 1 to a DirectSound volume in hundredths of a decibel, from -4000 to 0 (docs/game/sound.md, section "Voices and their volume").
- `playStreamAddress`: `SE_StreamMp3::Play`, which rewinds an MP3 stream to the start of its file and plays it.
- `stopEmitterAddress`: emitter stop: stops the DirectSound buffer that plays a sound emitter.
- `noSoundFunctionAddress`: tail of a game function that returns -1. In the sound slot of an emitter vtable, it makes the sound manager leave the emitter alone.
- `messageVolumeFactorAddress`: voice volume factor while a mission message shows.
- `emitterVtableAddress`: vtable of the sound emitters (docs/game/sound.md, section "Sound manager and emitters").
- `soundManagerPointerAddress`: pointer to the sound manager
- `voiceVolumeAddress`: voice volume, in hundredths of a decibel
- `CL_SoundTrack` fields: the stream of the current track, and the path of its track file:
  - `soundtrackStream`
  - `soundtrackTrackPath`
- `ambientFilePrefix`: Ambient loops are files such as `AmbDesertNight.mpd`; music tracks are `TRACKn.MPD`.
- `SE_StreamMp3` fields (docs/game/sound.md, section "MP3 streams"):
  - `streamUpdateThread`: handle of the update thread
  - `streamIsPlaying`
  - `streamIsLooping`
  - `streamSoundBuffer`
  - `streamIsFading`: set while a fade-in or fade-out runs
  - `streamVolume`: DirectSound volume, in hundredths of a decibel

- `StopLoadingMusicFunction` is the loading music stop (`stopLoadingMusicAddress`).

- `PlayStreamFunction` is the stream play (`playStreamAddress`), which returns nonzero when the stream starts.

- `UpdateAnnouncementsFunction` is `IGMessageQueue::Update`, with the in-game interface as its one stack argument.

- `ConvertToDirectSoundVolumeFunction` is the volume conversion (`convertToDirectSoundVolumeAddress`), a cdecl function.

- Sound emitter vtable:
  - `emitterSlotCount`: slot count
  - `emitterSoundSlot`: slot that returns the sound number
- Fields of the sound manager, of each sound, and of each channel in the channel array of a sound:
  - `soundManagerDevice`
  - `soundManagerSounds`: by sound number
  - `soundManagerSoundCount`: 16-bit
  - `soundChannels`
  - `soundChannelCount`: 8-bit
  - `channelSize`: bytes per channel in the array
  - `channelBuffer`: buffer that plays
  - `channelEmitter`: emitter that the channel plays for
  - `engineSoundNumber`: sound number of the dropship engine

- `StopEmitterFunction` is the emitter stop (`stopEmitterAddress`).

- `gc::stopEmitter` stops the DirectSound buffer that plays the sound emitter `emitter`.

- `gc::playStream` plays the MP3 `stream` from its start and returns whether it starts. `isThreaded` updates the stream in its own thread, and `isLooping` repeats it at its end.

- `gc::convertToDirectSoundVolume` returns the game's conversion of `volume`, limited to 0.1 to 1, to a DirectSound volume in hundredths of a decibel, from -4000 to 0.

- `gc::readSoundManager` returns the game's sound manager, or `nullptr` when none exists (docs/game/sound.md, section "Sound manager and emitters").

- `gc::readMessageVolumeFactor` returns the factor by which the game lowers the voices, the effects, and the soundtrack while a mission message shows.

- `gc::readVoiceVolume` returns the game's voice volume, in hundredths of a decibel, which the voice play function reads when a voice starts.

- `gc::writeVoiceVolume` sets the game's voice volume to `volume`, in hundredths of a decibel, for the voices that start after the call.
