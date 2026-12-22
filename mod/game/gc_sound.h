#pragma once

#include "game_object.h"

struct IDirectSoundBuffer;

namespace gc {

constexpr uintptr_t stopLoadingMusicAddress = 0x4a4d00;
constexpr int stopLoadingMusicStolenBytes = 5;
constexpr uintptr_t updateAnnouncementsAddress = 0x4c3070;
constexpr int updateAnnouncementsStolenBytes = 7;
constexpr uintptr_t convertToDirectSoundVolumeAddress = 0x53b4c0;
constexpr uintptr_t playStreamAddress = 0x53c780;
constexpr uintptr_t stopEmitterAddress = 0x53d790;
constexpr uintptr_t noSoundFunctionAddress = 0x53f4c0;
constexpr uintptr_t messageVolumeFactorAddress = 0x611f74;
constexpr uintptr_t emitterVtableAddress = 0x6128ec;
constexpr uintptr_t soundManagerPointerAddress = 0xc09724;
constexpr uintptr_t voiceVolumeAddress = 0xc09740;
constexpr int soundtrackStream = 0x0;
constexpr gc::Field_<const char *> soundtrackTrackPath{.offset = 0x8};
constexpr const char *ambientFilePrefix = "amb";
constexpr int streamUpdateThread = 0x0;
constexpr int streamIsPlaying = 0xc;
constexpr int streamIsLooping = 0xd;
constexpr gc::Field_<IDirectSoundBuffer *> streamSoundBuffer{.offset = 0x10};
constexpr int streamIsFading = 0x1c;
constexpr int streamVolume = 0x34;

using StopLoadingMusicFunction = void(__thiscall *)(void *sessionClient);

using PlayStreamFunction = uint8_t(__thiscall *)(void *stream, int isThreaded, int isLooping);

using UpdateAnnouncementsFunction = void(__thiscall *)(void *queue, void *gameInterface);

using ConvertToDirectSoundVolumeFunction = int (*)(float volume);

constexpr int emitterSlotCount = 6;
constexpr int emitterSoundSlot = 5;
constexpr int soundManagerDevice = 0;
constexpr gc::Field_<void *const *> soundManagerSounds{.offset = 4};
constexpr int soundManagerSoundCount = 8;
constexpr gc::Field_<uint8_t *> soundChannels{.offset = 0xc};
constexpr int soundChannelCount = 0x10;
constexpr int channelSize = 0x18;
constexpr gc::Field_<IDirectSoundBuffer *> channelBuffer{.offset = 0};
constexpr int channelEmitter = 0x14;
constexpr int engineSoundNumber = 0x47;

using StopEmitterFunction = void(__thiscall *)(void *emitter);

inline void stopEmitter(void *emitter) {
    reinterpret_cast<StopEmitterFunction>(stopEmitterAddress)(emitter);
}


inline bool playStream(void *stream, bool isThreaded, bool isLooping) {
    auto play = reinterpret_cast<PlayStreamFunction>(playStreamAddress);
    bool isStarted = play(stream, static_cast<int>(isThreaded), static_cast<int>(isLooping)) != 0;
    return isStarted;
}


inline int convertToDirectSoundVolume(float volume) {
    auto convert =
        reinterpret_cast<ConvertToDirectSoundVolumeFunction>(convertToDirectSoundVolumeAddress);
    int directSoundVolume = convert(volume);
    return directSoundVolume;
}


inline void *readSoundManager() {
    void *soundManager = readGlobal<void *>(soundManagerPointerAddress);
    return soundManager;
}


inline float readMessageVolumeFactor() {
    float messageVolumeFactor = readGlobal<float>(messageVolumeFactorAddress);
    return messageVolumeFactor;
}


inline int readVoiceVolume() {
    int volume = readGlobal<int>(voiceVolumeAddress);
    return volume;
}


inline void writeVoiceVolume(int volume) {
    writeInt(reinterpret_cast<void *>(voiceVolumeAddress), 0, volume);
}

}
