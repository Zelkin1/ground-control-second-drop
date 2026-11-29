// AI voice slider (`ai_voice_slider` in gcmod.ini). The game plays its computer voice
// announcements ("squad 1 taking friendly fire", "enemy infantry destroyed") and the other voices
// (squad replies, mission message voices) at the volume of its one voice slider. This file gives
// the announcements their own volume, `ai_voice_volume` in gcmod.ini (0 to 1, 0 mutes them), by
// swapping the game's voice volume while the announcement queue updates. It also adds an
// "AI voice" slider to the General options page; the game's voice slider then sets only the
// other voices.
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mod.h"
#include "game_object.h"

// Calling convention of the game member functions (32-bit MSVC code).
#define THISCALL __attribute__((thiscall))

// `IGMessageQueue::Update` in gc.exe plays the announcements. It is a thiscall on the message
// queue, with the in-game interface as its one stack argument (`ret 4`). It and the squad reply
// function (0x4c6980) are the only callers of the voice play function (0x53d660), which reads the
// voice volume at `VOICE_VOLUME_ADDRESS` (hundredths of a decibel) only when a voice starts.
// Nothing else in `IGMessageQueue::Update` reads this volume. Stolen bytes: `push -1; push imm32`.
#define UPDATE_ANNOUNCEMENTS_ADDRESS 0x4c3070
#define UPDATE_ANNOUNCEMENTS_STOLEN_BYTES 7
#define VOICE_VOLUME_ADDRESS 0xc09740

// The game's volume conversion (cdecl, float to int) clamps a 0 to 1 volume to 0.1..1 and returns
// 4000 * log10 of it, truncated. Because of the clamp, a volume of 0 would still play at -40 dB;
// `MUTED_VOLUME` is the DirectSound silence (`DSBVOLUME_MIN`) used instead.
#define TO_DECIBELS_ADDRESS 0x53b4c0
#define MUTED_VOLUME -10000

// While the message box shows a mission message, the function that lowers voices (0x4b15a0) sets
// the lowering state in the in-game interface to 1 and scales voices by the factor at
// `LOWERED_FACTOR_ADDRESS` (0.33). Afterwards, in state 2, it raises the factor at
// `INTERFACE_LOWERING_FACTOR` by 0.5 per second, and state 0 returns once the factor reaches 1.
#define INTERFACE_LOWERING_STATE 0x10de8
#define INTERFACE_LOWERING_FACTOR 0x10dec
#define LOWERED_FACTOR_ADDRESS 0x611f74
#define LOWERING_STATE_LOWERED 1
#define LOWERING_STATE_RISING 2

// The General options page builder (cdecl, one argument: the page) is reached through a table
// entry, not a direct call; stolen bytes `mov eax, fs:[0]`. The slider binding (thiscall: slider,
// float pointer) links a slider to its value; stolen bytes `mov eax,[esp+4]; mov dword
// [ecx+0x58],1`.
#define BUILD_GENERAL_PAGE_ADDRESS 0x4748f0
#define BUILD_GENERAL_PAGE_STOLEN_BYTES 6
#define BIND_SLIDER_ADDRESS 0x462d40
#define BIND_SLIDER_STOLEN_BYTES 11

// The menu options load (thiscall: menu copy, byte flag; `ret 4`) fills the menu copy. The copy
// constructor and the Back button pass 0, which loads the current settings, and the Reset button
// passes 1, which loads the defaults; stolen bytes `mov edx,[0x69b69c]`. The menu options save
// (thiscall: menu copy) copies the options back, called only by the Accept button; stolen bytes
// `push ecx; mov eax,[0x69b69c]`.
#define LOAD_MENU_OPTIONS_ADDRESS 0x4206f0
#define LOAD_MENU_OPTIONS_STOLEN_BYTES 6
#define SAVE_MENU_OPTIONS_ADDRESS 0x420610
#define SAVE_MENU_OPTIONS_STOLEN_BYTES 6

// Pointer to the options menu copy, and the copy fields of the voice and effects volumes.
#define MENU_COPY_POINTER_ADDRESS 0x69c018
#define MENU_VOICE_VOLUME 0x74
#define MENU_EFFECTS_VOLUME 0x78

// The AI voice slider is built as the game's builder builds its sliders. The game's `operator new`
// allocates `SLIDER_BYTES`, and the constructor (thiscall) takes 0. The label setter acts on the
// label at `SLIDER_LABEL`, copies the text with the game's `operator new`, and stores the text
// pointer at `SLIDER_LABEL_TEXT`. Vtable slot 4 sets the slider area, and the page-add function
// adds a widget to the page. The builder passes -1 for the right and bottom area edges.
// TODO: confirm that -1 sizes the slider from its content.
#define GAME_NEW_ADDRESS 0x5e89be
#define CONSTRUCT_SLIDER_ADDRESS 0x4629b0
#define SET_LABEL_ADDRESS 0x462400
#define ADD_PAGE_WIDGET_ADDRESS 0x467cc0
#define SLIDER_BYTES 0x5c
#define SLIDER_LABEL 0x34
#define SLIDER_LABEL_TEXT 0x38
#define SLIDER_MIN_VALUE 0x50
#define SLIDER_MAX_VALUE 0x54
#define SET_AREA_SLOT 4
#define AREA_FROM_CONTENT -1

// AI voice volume after the Reset button: 0.9, the game's default for its voice slider
// (0x420390).
#define DEFAULT_VOLUME 0.9f
#define VOLUME_TEXT_SIZE 16
#define LABEL_SIZE 64
// Slider label until the game's voice label is read, and the AI word for labels that match no
// language in `LABEL_LANGUAGES`.
#define DEFAULT_LABEL "AI voice volume"
#define ENGLISH_PREFIX "AI "

typedef void(THISCALL *UpdateAnnouncementsFunction)(void *queue, void *game_interface);
typedef int (*ToDecibelsFunction)(float volume);
typedef void (*BuildPageFunction)(void *page);
typedef void(THISCALL *BindSliderFunction)(void *slider, float *value);
typedef void(THISCALL *LoadMenuOptionsFunction)(void *menu_copy, int is_reset);
typedef void(THISCALL *SaveMenuOptionsFunction)(void *menu_copy);
typedef void *(*GameNewFunction)(size_t byte_count);
typedef void *(THISCALL *ConstructSliderFunction)(void *slider, int flag);
typedef void(THISCALL *SetLabelFunction)(void *label, const char *text);
typedef void(THISCALL *SetAreaFunction)(void *widget, int left, int top, int right, int bottom);
typedef void(THISCALL *AddPageWidgetFunction)(void *page, void *widget, int flag);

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
static BuildPageFunction original_build_general_page;
static BindSliderFunction original_bind_slider;
static LoadMenuOptionsFunction original_load_menu_options;
static SaveMenuOptionsFunction original_save_menu_options;

// AI voice volume from gcmod.ini, or as last accepted in the options menu.
static float applied_volume;
// Value that the AI voice slider edits. It lives in the game heap because the slider keeps the
// pointer: a core reload while the options page is open would destroy the core DLL heap and
// leave it dangling. Each core load leaks these 4 bytes.
static float *menu_volume;
// Page that the General page builder is filling, or NULL outside the builder.
static void *building_page;
// AI voice slider label, made from the game's voice label in the game language.
static char slider_label[LABEL_SIZE];


// `find_announcement_volume` returns the announcement volume in hundredths of a decibel: the AI
// voice volume times the game's current voice lowering factor, through the game's conversion.
static int find_announcement_volume(const void *game_interface) {
    if (applied_volume <= 0)
        return MUTED_VOLUME;

    // The same lowering factor as the game's keeps announcements quieter during mission messages.
    // The function that lowers voices calls the announcement update before it updates the state;
    // this reads the state from its previous call.
    float lowering_factor = 1;
    int lowering_state = read_int(game_interface, INTERFACE_LOWERING_STATE);
    if (lowering_state == LOWERING_STATE_LOWERED)
        lowering_factor = read_float((const void *)LOWERED_FACTOR_ADDRESS, 0);
    else if (lowering_state == LOWERING_STATE_RISING)
        lowering_factor = read_float(game_interface, INTERFACE_LOWERING_FACTOR);
    ToDecibelsFunction to_decibels = (ToDecibelsFunction)TO_DECIBELS_ADDRESS;
    return to_decibels(applied_volume * lowering_factor);
}


// `hook_update_announcements` sets the game's voice volume to the announcement volume while the
// announcement queue updates, then restores it. Squad replies start elsewhere and keep the
// game's voice volume.
static void THISCALL hook_update_announcements(void *queue, void *game_interface) {
    void *voice_volume_address = (void *)VOICE_VOLUME_ADDRESS;
    int voice_volume = read_int(voice_volume_address, 0);
    write_int(voice_volume_address, 0, find_announcement_volume(game_interface));
    original_update_announcements(queue, game_interface);
    write_int(voice_volume_address, 0, voice_volume);
}


// `make_slider_label` builds the AI voice slider label from the game's voice label: the AI word
// of the game language goes before or after it.
static void make_slider_label(const char *voice_label) {
    // Lowercase copy for the keyword search.
    char lower_label[LABEL_SIZE];
    int length = 0;
    for (; voice_label[length] && length < LABEL_SIZE - 1; length++)
        lower_label[length] = (char)tolower((unsigned char)voice_label[length]);
    lower_label[length] = '\0';

    // The first language whose keyword is in the label gives the AI word; labels without a
    // keyword get the English prefix.
    for (int language_index = 0; language_index < LABEL_LANGUAGE_COUNT; language_index++) {
        const LabelLanguage *language = &LABEL_LANGUAGES[language_index];
        if (!strstr(lower_label, language->keyword))
            continue;
        snprintf(slider_label, sizeof slider_label, "%s%s%s", language->prefix, voice_label,
                 language->suffix);
        return;
    }
    snprintf(slider_label, sizeof slider_label, "%s%s", ENGLISH_PREFIX, voice_label);
}


// `add_ai_voice_slider` creates the AI voice slider, binds it to `menu_volume`, and adds it to
// `page`, with the same calls and order as the game's builder.
static void add_ai_voice_slider(void *page) {
    GameNewFunction game_new = (GameNewFunction)GAME_NEW_ADDRESS;
    ConstructSliderFunction construct_slider = (ConstructSliderFunction)CONSTRUCT_SLIDER_ADDRESS;
    void *slider = construct_slider(game_new(SLIDER_BYTES), 0);

    // Label and 0 to 1 range, set before the binding.
    SetLabelFunction set_label = (SetLabelFunction)SET_LABEL_ADDRESS;
    set_label(get_field_address(slider, SLIDER_LABEL), slider_label);
    write_float(slider, SLIDER_MIN_VALUE, 0);
    write_float(slider, SLIDER_MAX_VALUE, 1);
    original_bind_slider(slider, menu_volume);

    // Area, then position on the page.
    void *const *vtable = read_pointer(slider, 0);
    SetAreaFunction set_area = (SetAreaFunction)vtable[SET_AREA_SLOT];
    set_area(slider, 0, 0, AREA_FROM_CONTENT, AREA_FROM_CONTENT);
    AddPageWidgetFunction add_page_widget = (AddPageWidgetFunction)ADD_PAGE_WIDGET_ADDRESS;
    add_page_widget(page, slider, 0);
}


// `hook_bind_slider` runs at each slider binding. During the General page build, it reads the
// game's voice label at the voice slider, and adds the AI voice slider at the effects slider.
static void THISCALL hook_bind_slider(void *slider, float *value) {
    const void *menu_copy = read_pointer((const void *)MENU_COPY_POINTER_ADDRESS, 0);
    bool is_general_page = building_page && menu_copy;
    bool is_effects_slider = value == get_field_address(menu_copy, MENU_EFFECTS_VOLUME);

    // The builder adds each slider to the page right after its binding. A slider added before
    // the effects slider binding therefore goes between the voice and effects sliders. Hooking
    // the page-add function would be simpler, but resolution.c already hooks it, and the loader
    // cannot install a second hook on one function: its stolen bytes would be the first jump.
    if (is_general_page && is_effects_slider)
        add_ai_voice_slider(building_page);
    original_bind_slider(slider, value);

    // The builder sets each label before the binding; the voice label text is ready here.
    if (is_general_page && value == get_field_address(menu_copy, MENU_VOICE_VOLUME))
        make_slider_label(read_pointer(slider, SLIDER_LABEL_TEXT));
}


// `hook_build_general_page` records the page while the General page builder runs, which limits
// `hook_bind_slider` to the sliders of this page.
static void hook_build_general_page(void *page) {
    building_page = page;
    original_build_general_page(page);
    building_page = NULL;
}


// `hook_load_menu_options` loads the AI voice slider value along with the other menu options:
// the default after the Reset button, the applied volume otherwise.
static void THISCALL hook_load_menu_options(void *menu_copy, int is_reset) {
    original_load_menu_options(menu_copy, is_reset);
    // The game pushes a byte flag; the upper bytes of `is_reset` are not set.
    *menu_volume = (uint8_t)is_reset ? DEFAULT_VOLUME : applied_volume;
}


// `hook_save_menu_options` applies the AI voice slider value when the Accept button copies the
// menu options back, and writes a changed value to gcmod.ini. The game's settings file
// (games/settings.dat) is written in fixed-size blocks and has no room for it.
static void THISCALL hook_save_menu_options(void *menu_copy) {
    original_save_menu_options(menu_copy);
    if (*menu_volume == applied_volume)
        return;
    applied_volume = *menu_volume;
    char volume_text[VOLUME_TEXT_SIZE];
    snprintf(volume_text, sizeof volume_text, "%.2f", applied_volume);
    save_config_line("ai_voice_volume", volume_text);
}


// `install_menu_hooks` installs the options menu hooks and returns false if one fails. The load
// and save hooks come first; otherwise, a slider could show without its save.
static bool install_menu_hooks(InstallHookFunction install_hook) {
    original_load_menu_options = install_hook(LOAD_MENU_OPTIONS_ADDRESS,
                                              LOAD_MENU_OPTIONS_STOLEN_BYTES,
                                              (const void *)hook_load_menu_options);
    original_save_menu_options = install_hook(SAVE_MENU_OPTIONS_ADDRESS,
                                              SAVE_MENU_OPTIONS_STOLEN_BYTES,
                                              (const void *)hook_save_menu_options);
    if (!original_load_menu_options || !original_save_menu_options)
        return false;

    // Slider binding, then the builder that makes the binding hook add the slider.
    original_bind_slider = install_hook(BIND_SLIDER_ADDRESS, BIND_SLIDER_STOLEN_BYTES,
                                        (const void *)hook_bind_slider);
    if (!original_bind_slider)
        return false;
    original_build_general_page = install_hook(BUILD_GENERAL_PAGE_ADDRESS,
                                               BUILD_GENERAL_PAGE_STOLEN_BYTES,
                                               (const void *)hook_build_general_page);
    return original_build_general_page != NULL;
}


// `install_ai_voice_hooks` installs the announcement hook when `ai_voice_slider` is on, and then
// the options menu hooks. Without the announcement hook, the slider would change nothing, and
// the menu hooks are skipped.
void install_ai_voice_hooks(InstallHookFunction install_hook, const ModConfig *config) {
    if (!config->is_ai_voice_slider_on)
        return;
    applied_volume = config->ai_voice_volume;
    building_page = NULL;
    snprintf(slider_label, sizeof slider_label, "%s", DEFAULT_LABEL);

    // Announcement volume.
    original_update_announcements = install_hook(UPDATE_ANNOUNCEMENTS_ADDRESS,
                                                 UPDATE_ANNOUNCEMENTS_STOLEN_BYTES,
                                                 (const void *)hook_update_announcements);
    if (!original_update_announcements) {
        write_log("hook of the voice announcements failed: they keep the game's voice volume");
        return;
    }

    // Slider value in the game heap, then the menu hooks.
    GameNewFunction game_new = (GameNewFunction)GAME_NEW_ADDRESS;
    menu_volume = game_new(sizeof *menu_volume);
    *menu_volume = applied_volume;
    if (!install_menu_hooks(install_hook))
        write_log("hook of the options menu failed: no AI voice slider in the options");
}
