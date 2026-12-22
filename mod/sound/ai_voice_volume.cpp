// The AI voice slider has no on/off setting. The game plays its computer voice announcements
// ("squad 1 taking friendly fire", "enemy infantry destroyed") and the other voices (squad
// replies, mission message voices) at the volume of its one voice slider. This file gives the
// announcements their own volume, `ai_voice_volume` in gcsd_settings.ini (0 to 1, 0 mutes them),
// by swapping the game's voice volume while the announcement queue updates. It also adds an
// "AI voice" slider to the General options page; the game's voice slider then sets only the
// other voices.

#include <cstdio>
#include <windows.h>
#include <dsound.h>

#include "mod.h"
#include "text.h"
#include "interface.h"
#include "settings.h"
#include "sound.h"
#include "game_object.h"
#include "gc_drawing.h"
#include "gc_interface.h"
#include "gc_sound.h"

using namespace std;

namespace {

// `IGMessageQueue::Update` in gc.exe plays the announcements. It is a thiscall on the message
// queue, with the in-game interface as its one stack argument (`ret 4`). It and the squad reply
// function (0x4c6980) are the only callers of the voice play function (0x53d660). The voice play
// function reads the voice volume at `gc::voiceVolumeAddress` (hundredths of a decibel) only
// when a voice starts. Nothing else in `IGMessageQueue::Update` reads this volume. Stolen bytes:
// `push -1; push imm32`.

// Slider label without a game voice label, and AI word of labels that match no language.
constexpr const char *defaultLabel = "AI voice volume";
constexpr const char *englishPrefix = "AI ";

// AI word of one game language, found by a keyword of its voice label.
struct LabelLanguage_ {
    const char *keyword;        // part of the voice label, matched in any letter case
    const char *prefix;         // text before the voice label in the AI voice label
    const char *suffix;         // text after the voice label
};

// French keyword checked; Spanish, Italian, and German ones guessed. TODO: confirm them.
constexpr LabelLanguage_ labelLanguages[] = {
    {
        .keyword = gc::frenchVoiceKeyword,
        .prefix = "",
        .suffix = " IA",
    },
    {
        .keyword = "voz",
        .prefix = "",
        .suffix = " IA",
    },
    {
        .keyword = "voc",
        .prefix = "",
        .suffix = " IA",
    },
    {
        .keyword = "sprach",
        .prefix = "KI-",
        .suffix = "",
    },
    {
        .keyword = "stimm",
        .prefix = "KI-",
        .suffix = "",
    },
};

// Trampoline to the original announcement update.
struct Originals_ {
    gc::UpdateAnnouncementsFunction updateAnnouncements = nullptr;
};

constinit Originals_ Orig;

// AI voice volume from gcsd_settings.ini, or as most recently accepted in the options menu.
constinit float AiVoiceVolume = 0;


// `findAnnouncementVolume` returns the announcement volume in hundredths of a decibel: the AI
// voice `volume` (0 to 1), lowered as the game lowers voices, through the game's conversion.
int findAnnouncementVolume(const void *gameInterface, float volume) {
    // The game's conversion cannot mute: it raises volumes below 0.1 to 0.1 (-40 dB).
    if (volume <= 0)
        return DSBVOLUME_MIN;

    // Voices are lowered during mission messages; the state is from the previous lowering run.
    float factor = 1;
    int state = gc::readInt(gameInterface, gc::interfaceLoweringState);
    if (state == gc::loweringStateLowered)
        factor = gc::readMessageVolumeFactor();
    else if (state == gc::loweringStateRising)
        factor = gc::readFloat(gameInterface, gc::interfaceLoweringFactor);

    int announcementVolume = gc::convertToDirectSoundVolume(volume * factor);
    return announcementVolume;
}


// `hookUpdateAnnouncements` sets the game's voice volume to the announcement volume during the
// announcement queue update; squad replies start elsewhere, at the game's voice volume.
void __thiscall hookUpdateAnnouncements(void *queue, void *gameInterface) {
    int savedVolume = gc::readVoiceVolume();
    gc::writeVoiceVolume(findAnnouncementVolume(gameInterface, AiVoiceVolume));
    Orig.updateAnnouncements(queue, gameInterface);
    gc::writeVoiceVolume(savedVolume);
}


// `makeSliderLabel` builds the label of the AI voice slider from the game's voice label
// `voiceLabel` and the AI word of the first language whose keyword it holds, or of English.
void makeSliderLabel(options::ModSlider_ &AiSlider, const char *voiceLabel) {
    if (!voiceLabel) {
        snprintf(AiSlider.label, sizeof AiSlider.label, "%s", defaultLabel);
        return;
    }
    for (const LabelLanguage_ &Language : labelLanguages) {
        if (!containsIgnoringCase(voiceLabel, Language.keyword))
            continue;
        snprintf(AiSlider.label, sizeof AiSlider.label, "%s%s%s", Language.prefix, voiceLabel,
                 Language.suffix);
        return;
    }
    snprintf(AiSlider.label, sizeof AiSlider.label, "%s%s", englishPrefix, voiceLabel);
}


// `getVolume` returns the AI voice volume that the options page shows when it opens.
float getVolume() {
    return AiVoiceVolume;
}


// `applyVolume` makes `volume` the AI voice volume when the options menu accepts a changed
// slider value, and saves it in gcsd_settings.ini, because games/settings.dat has no room.
void applyVolume(float volume) {
    AiVoiceVolume = volume;

    // A failed save is logged, and the volume still applies to the current game.
    static_cast<void>(settings::saveNumberLine("ai_voice_volume", AiVoiceVolume));
}

}        // --------------------- END namespace ---------------------


// `voice::installHook` installs the announcement hook, then registers the AI voice slider with
// mod_options.cpp, which hooks the options menu; without the hook, no slider is registered.
void voice::installHook(api::InstallHookFunction installGameHook,
                        const settings::ModConfig_ &Config) {
    AiVoiceVolume = Config.aiVoiceVolume;

    Orig.updateAnnouncements = mod::installTypedHook<&hookUpdateAnnouncements>(
        installGameHook, gc::updateAnnouncementsAddress, gc::updateAnnouncementsStolenBytes);
    if (!Orig.updateAnnouncements) {
        mod::writeLog("ai_voice: hook of the voice announcements failed: they are played at the "
                      "game's voice volume");
        return;
    }
    // The Reset value is the mod's choice of 0.6, not the game's voice default of 0.9 (0x420390).
    options::ModSlider_ AiSlider = {
        .place = options::SliderPlace::BEFORE_EFFECTS,
        .defaultValue = settings::findDefaultNumber("ai_voice_volume"),
        .getValue = &getVolume,
        .apply = &applyVolume,
        .prepare = &makeSliderLabel,
        .label = {},
        .minValue = 0,
        .maxValue = 1,
        .menuValueSlot = nullptr,
    };
    if (!options::registerSlider(AiSlider))
        mod::writeLog("ai_voice: the AI voice slider could not be added to the General options "
                      "page");
}
