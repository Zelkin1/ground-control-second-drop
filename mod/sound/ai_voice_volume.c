// The AI voice slider has no on/off setting. The game plays its computer voice announcements
// ("squad 1 taking friendly fire", "enemy infantry destroyed") and the other voices (squad
// replies, mission message voices) at the volume of its one voice slider. This file gives the
// announcements their own volume, `ai_voice_volume` in gcsd_settings.ini (0 to 1, 0 mutes them),
// by swapping the game's voice volume while the announcement queue updates. It also adds an
// "AI voice" slider to the General options page; the game's voice slider then sets only the
// other voices.
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mod.h"
#include "interface.h"
#include "settings.h"
#include "sound.h"
#include "game_object.h"
#include "gc_sound.h"

// `IGMessageQueue::Update` in gc.exe plays the announcements. It is a thiscall on the message
// queue, with the in-game interface as its one stack argument (`ret 4`). It and the squad reply
// function (0x4c6980) are the only callers of the voice play function (0x53d660). The voice play
// function reads the voice volume at `VOICE_VOLUME_ADDRESS` (hundredths of a decibel) only when a
// voice starts. Nothing else in `IGMessageQueue::Update` reads this volume. Stolen bytes:
// `push -1; push imm32`.

// The game's volume conversion (cdecl, float to int) clamps a 0 to 1 volume to 0.1..1 and returns
// 4000 * log10 of it, truncated. Because of the clamp, a volume of 0 would still play at -40 dB;
// `MUTED_VOLUME` is the DirectSound silence (`DSBVOLUME_MIN`) used instead.
#define MUTED_VOLUME (-10000)

// While the message box shows a mission message, the function that lowers voices (0x4b15a0) sets
// the lowering state in the in-game interface to 1 and scales voices by the factor at
// `LOWERED_FACTOR_ADDRESS` (0.33). Afterwards, in state 2, it raises the factor at
// `INTERFACE_LOWERING_FACTOR` by 0.5 per second, and state 0 returns once the factor reaches 1.
#define INTERFACE_LOWERING_STATE 0x10de8
#define INTERFACE_LOWERING_FACTOR 0x10dec
#define LOWERING_STATE_LOWERED 1
#define LOWERING_STATE_RISING 2

#define VOLUME_TEXT_SIZE 16
#define LABEL_SIZE 64
// Slider label until the game's voice label is read, and the AI word for labels that match no
// language in `LABEL_LANGUAGES`.
#define DEFAULT_LABEL "AI voice volume"
#define ENGLISH_PREFIX "AI "

typedef void(THISCALL *UpdateAnnouncementsFunction)(void *queue, void *game_interface);
typedef int (*ToDecibelsFunction)(float volume);

// AI word of one game language. When the lowercase voice label contains `keyword`, the AI voice
// label is `prefix`, the voice label, and `suffix`.
typedef struct {
    const char *keyword;
    const char *prefix;
    const char *suffix;
} LabelLanguage;

// Only the French voice label "Volume voix" (GOG copy, options_general.loc entry 2) was checked.
// The keywords for Spanish (voz), Italian (voc), and German (sprach, stimm) are guesses.
// TODO: confirm their voice labels.
static const LabelLanguage LABEL_LANGUAGES[] = {
    {
        .keyword = "voix",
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
#define LABEL_LANGUAGE_COUNT (int)(sizeof LABEL_LANGUAGES / sizeof LABEL_LANGUAGES[0])

// Trampolines to the original game functions.
static UpdateAnnouncementsFunction original_update_announcements;

// AI voice volume from gcsd_settings.ini, or as last accepted in the options menu.
static float applied_volume;
static OptionsSlider ai_voice_slider;


// `find_announcement_volume` returns the announcement volume in hundredths of a decibel: the AI
// voice volume times the game's current voice lowering factor, through the game's conversion.
static int find_announcement_volume(const void *game_interface) {
    if (applied_volume <= 0)
        return MUTED_VOLUME;

    // The same lowering factor as the game's keeps announcements quieter during mission messages.
    // The function that lowers voices calls the announcement update before it updates the state;
    // this reads the state from its previous call.
    float lowering_factor = 1;
    int lowering_state = gc_read_int(game_interface, INTERFACE_LOWERING_STATE);
    if (lowering_state == LOWERING_STATE_LOWERED)
        lowering_factor = gc_read_float((const void *)LOWERED_FACTOR_ADDRESS, 0);
    else if (lowering_state == LOWERING_STATE_RISING)
        lowering_factor = gc_read_float(game_interface, INTERFACE_LOWERING_FACTOR);
    ToDecibelsFunction to_decibels = (ToDecibelsFunction)TO_DECIBELS_ADDRESS;
    return to_decibels(applied_volume * lowering_factor);
}


// `hook_update_announcements` sets the game's voice volume to the announcement volume while the
// announcement queue updates, then restores it. Squad replies start elsewhere and keep the
// game's voice volume.
static void THISCALL hook_update_announcements(void *queue, void *game_interface) {
    void *voice_volume_address = (void *)VOICE_VOLUME_ADDRESS;
    int voice_volume = gc_read_int(voice_volume_address, 0);
    gc_write_int(voice_volume_address, 0, find_announcement_volume(game_interface));
    original_update_announcements(queue, game_interface);
    gc_write_int(voice_volume_address, 0, voice_volume);
}


// `make_slider_label` prepares the AI voice slider: it sets the 0 to 1 range, and builds the
// label from the game's voice label, with the AI word of the game language before or after it.
static void make_slider_label(OptionsSlider *slider, const char *voice_label) {
    slider->min_value = 0;
    slider->max_value = 1;
    if (!voice_label) {
        snprintf(slider->label, sizeof slider->label, "%s", DEFAULT_LABEL);
        return;
    }

    // Lowercase copy for the keyword search.
    char lower_label[LABEL_SIZE];
    int length = 0;
    for (; voice_label[length] && length < LABEL_SIZE - 1; length++)
        lower_label[length] = (char)tolower((unsigned char)voice_label[length]);
    lower_label[length] = '\0';

    // The AI word comes from the first language with its keyword in the label; labels without a
    // keyword get the English prefix.
    for (int language_index = 0; language_index < LABEL_LANGUAGE_COUNT; language_index++) {
        const LabelLanguage *language = &LABEL_LANGUAGES[language_index];
        if (!strstr(lower_label, language->keyword))
            continue;
        snprintf(slider->label, sizeof slider->label, "%s%s%s", language->prefix, voice_label,
                 language->suffix);
        return;
    }
    snprintf(slider->label, sizeof slider->label, "%s%s", ENGLISH_PREFIX, voice_label);
}


static float get_volume(void) {
    return applied_volume;
}


static void apply_volume(float volume) {
    applied_volume = volume;

    // The game's settings file (games/settings.dat) is written in fixed-size blocks and has no
    // room for the value. The value therefore goes to gcsd_settings.ini.
    char volume_text[VOLUME_TEXT_SIZE];
    snprintf(volume_text, sizeof volume_text, "%.2f", applied_volume);
    settings_save_config_line("ai_voice_volume", volume_text);
}


// `ai_voice_install_hooks` installs the announcement hook, and then registers the AI voice slider
// with options_page.c; options_page.c installs the options menu hooks. Without the announcement
// hook, the slider would change nothing, and it is not registered.
void ai_voice_install_hooks(InstallHookFunction install_hook, const ModConfig *config) {
    applied_volume = config->ai_voice_volume;

    // Announcement volume.
    original_update_announcements =
        install_hook(UPDATE_ANNOUNCEMENTS_ADDRESS, UPDATE_ANNOUNCEMENTS_STOLEN_BYTES,
                     (const void *)hook_update_announcements);
    if (!original_update_announcements) {
        mod_write_log(
            "ai_voice: hook of the voice announcements failed: they keep the game's voice volume");
        return;
    }

    // The Reset button sets the slider to the `ai_voice_volume` default of settings.c (0.6, a
    // mod choice); the game's own voice slider default is 0.9 (0x420390).
    ai_voice_slider = (OptionsSlider){
        .place = SLIDER_BEFORE_EFFECTS,
        .default_value = settings_find_setting_default_number("ai_voice_volume"),
        .get_value = get_volume,
        .apply = apply_volume,
        .prepare = make_slider_label,
    };
    options_page_register_slider(&ai_voice_slider);
}
