#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "mod.h"
#include "interface.h"
#include "gc_application.h"
#include "gc_drawing.h"

// The General options page builder (cdecl, one argument: the page) is called through a table
// entry, not directly, and starts with `mov eax, fs:[0]`. The slider binding (thiscall: slider,
// float pointer) links a slider to its value and starts with `mov eax,[esp+4]; mov dword
// [ecx+0x58],1`. The menu options load (thiscall: menu copy, byte flag; `ret 4`) gets 0 from the
// copy constructor and the Back button, and 1 from the Reset button; it starts with
// `mov edx,[0x69b69c]`. The menu options save (thiscall: menu copy) runs only at Accept and
// starts with `push ecx; mov eax,[0x69b69c]`. Each `*_STOLEN_BYTES` count is the length of these
// first instructions.
#define MENU_VOICE_VOLUME 0x74
#define MENU_EFFECTS_VOLUME 0x78

#define SLIDER_LABEL 0x34
#define SLIDER_LABEL_TEXT 0x38
#define MAX_OPTIONS_SLIDERS 4

// The slider draw (0x462c10, vtable 0x6118e0 slot 2) starts with `sub esp, 8; push esi;
// mov esi, ecx`. It draws the bar image at the widget place (+4, +8), and the button along the
// bar at the value that +0x34 points to; +0x58 holds the value type: 1 for float, 2 for int, and
// any other value for none. It draws the label to the left of the bar with the slider font
// (+0x44), centered on the button height: it sets the color from +0x14 on the font image
// (0x431770), then calls the font text draw (0x431550: x and y pointers, text, -1).
#define WIDGET_X 4
#define WIDGET_Y 8
#define WIDGET_COLOR 0x14
#define SLIDER_VALUE 0x34
#define SLIDER_FONT 0x44
#define SLIDER_BAR_IMAGE 0x48
#define SLIDER_BUTTON_IMAGE 0x4c
#define SLIDER_VALUE_TYPE 0x58
#define FLOAT_VALUE 1
#define INT_VALUE 2
#define IMAGE_WIDTH 0x14
#define IMAGE_HEIGHT 0x18
#define FONT_IMAGE 0
#define FONT_HEIGHT 4
#define TEXT_SCALE (-1.0f)
#define NUMBER_GAP 5
#define NUMBER_TEXT_SIZE 16        // fits a Mod page value with its unit, as "60 s"
#define MAX_SLIDER_NUMBER 100
#define FRENCH_KEYWORD "voix"        // in the French voice label "Volume voix"

typedef void (*BuildPageFunction)(void *page);
typedef void(THISCALL *BindSliderFunction)(void *slider, float *value);
typedef void(THISCALL *LoadMenuOptionsFunction)(void *menu_copy, int is_reset);
typedef void(THISCALL *SaveMenuOptionsFunction)(void *menu_copy);
typedef void *(THISCALL *ConstructSliderFunction)(void *slider, int flag);
typedef void(THISCALL *SetLabelFunction)(void *label, const char *text);
typedef void(THISCALL *SetAreaFunction)(void *widget, int left, int top, int right, int bottom);
typedef void(THISCALL *AddPageWidgetFunction)(void *page, void *widget, int flag);
typedef void(THISCALL *DrawWidgetFunction)(void *widget);
typedef void(THISCALL *SetImageColorFunction)(void *image, int color);
typedef void(THISCALL *DrawTextFunction)(void *font, int *x, int *y, const char *text,
                                         float scale);

static DrawWidgetFunction original_slider_draw;
static BuildPageFunction original_build_general_page;
static BindSliderFunction original_bind_slider;
static LoadMenuOptionsFunction original_load_menu_options;
static SaveMenuOptionsFunction original_save_menu_options;

static OptionsSlider *sliders[MAX_OPTIONS_SLIDERS];
static int slider_count;
static void *building_page;
static const char *voice_label;
static bool is_french_menu;


// `options_page_is_french_menu` returns whether the last General page build showed the French
// label of the game's voice slider.
bool options_page_is_french_menu(void) {
    return is_french_menu;
}


// `contains_word` returns whether `word` appears anywhere in `text`, in any letter case.
static bool contains_word(const char *text, const char *word) {
    size_t word_length = strlen(word);
    for (; *text; text++) {
        if (!_strnicmp(text, word, word_length))
            return true;
    }
    return false;
}


// `options_page_register_slider` stores `slider` in the list that the General page build reads,
// and gives it a menu value that starts at the current setting.
bool options_page_register_slider(OptionsSlider *slider) {
    if (slider_count == MAX_OPTIONS_SLIDERS)
        return false;

    // The value is allocated in the game heap because the slider keeps the pointer. In the core
    // DLL heap, a core reload while the options page is open would destroy the heap and leave
    // the pointer dangling. Each core load leaks these 4 bytes.
    GameNewFunction game_new = (GameNewFunction)GAME_NEW_ADDRESS;
    slider->menu_value = game_new(sizeof *slider->menu_value);
    *slider->menu_value = slider->get_value();
    sliders[slider_count] = slider;
    slider_count++;
    return true;
}


// `add_slider` builds a game slider widget for `slider`, binds it to the menu value, and adds
// it to `page` with its area sized from its content.
static void add_slider(void *page, OptionsSlider *slider) {
    slider->prepare(slider, voice_label);
    GameNewFunction game_new = (GameNewFunction)GAME_NEW_ADDRESS;
    ConstructSliderFunction construct_slider = (ConstructSliderFunction)CONSTRUCT_SLIDER_ADDRESS;
    void *widget = construct_slider(game_new(SLIDER_BYTES), 0);

    SetLabelFunction set_label = (SetLabelFunction)SET_LABEL_ADDRESS;
    set_label(gc_get_field_address(widget, SLIDER_LABEL), slider->label);
    gc_write_float(widget, SLIDER_MIN_VALUE, slider->min_value);
    gc_write_float(widget, SLIDER_MAX_VALUE, slider->max_value);
    original_bind_slider(widget, slider->menu_value);

    void *const *vtable = gc_read_vtable(widget);
    SetAreaFunction set_area = (SetAreaFunction)vtable[SET_AREA_SLOT];
    set_area(widget, 0, 0, AREA_FROM_CONTENT, AREA_FROM_CONTENT);
    AddPageWidgetFunction add_page_widget = (AddPageWidgetFunction)ADD_LIST_ITEM_ADDRESS;
    add_page_widget(page, widget, 0);
}


static void add_sliders(void *page, SliderPlace place) {
    for (int slider_index = 0; slider_index < slider_count; slider_index++) {
        OptionsSlider *slider = sliders[slider_index];
        if (slider->place == place)
            add_slider(page, slider);
    }
}


// `hook_bind_slider` binds each slider of a page build, and uses the voice and effects slider
// bindings of the General page to place the mod sliders and to read the voice label.
static void THISCALL hook_bind_slider(void *widget, float *value) {
    const void *menu_copy = gc_read_pointer((const void *)MENU_COPY_POINTER_ADDRESS, 0);
    bool is_general_page = building_page && menu_copy;

    // The builder adds each slider to the page right after its binding. A slider added before
    // the effects slider binding therefore goes between the voice and effects sliders. A hook on
    // the page-add function would be simpler, but resolution.c already hooks it, and the loader
    // cannot install a second hook on one function.
    if (is_general_page && value == gc_get_field_address(menu_copy, MENU_EFFECTS_VOLUME))
        add_sliders(building_page, SLIDER_BEFORE_EFFECTS);
    original_bind_slider(widget, value);

    // The builder sets each label before the binding; the voice label text is therefore ready
    // here.
    if (is_general_page && value == gc_get_field_address(menu_copy, MENU_VOICE_VOLUME)) {
        voice_label = gc_read_pointer(widget, SLIDER_LABEL_TEXT);
        is_french_menu = voice_label && contains_word(voice_label, FRENCH_KEYWORD);
    }
}


static void hook_build_general_page(void *page) {
    building_page = page;
    voice_label = NULL;
    original_build_general_page(page);
    add_sliders(page, SLIDER_PAGE_END);
    building_page = NULL;
    voice_label = NULL;
}


// `hook_load_menu_options` runs the game's options load, then fills the mod sliders and the Mod
// page values, either from the current settings or, at Reset, with the slider defaults.
static void THISCALL hook_load_menu_options(void *menu_copy, int is_reset) {
    original_load_menu_options(menu_copy, is_reset);
    for (int slider_index = 0; slider_index < slider_count; slider_index++) {
        OptionsSlider *slider = sliders[slider_index];
        // The game pushes a byte flag and leaves the upper bytes of `is_reset` unset.
        *slider->menu_value = (uint8_t)is_reset ? slider->default_value : slider->get_value();
    }
    // The Reset button of the General page leaves the Mod page values as they are; the Mod page
    // has a Reset button of its own (mod_options.c).
    if (!(uint8_t)is_reset)
        mod_options_load();
}


// `hook_save_menu_options` runs the game's options save at Accept, then applies the changed mod
// sliders and saves the changed Mod page values.
static void THISCALL hook_save_menu_options(void *menu_copy) {
    original_save_menu_options(menu_copy);
    for (int slider_index = 0; slider_index < slider_count; slider_index++) {
        OptionsSlider *slider = sliders[slider_index];
        if (*slider->menu_value != slider->get_value())
            slider->apply(*slider->menu_value);
    }
    mod_options_save();
}


// `read_slider_value` reads the float or int value that `slider` is bound to into `value`. It
// returns false when the slider has no value or a value type other than float and int.
static bool read_slider_value(const void *slider, float *value) {
    const void *value_pointer = gc_read_pointer(slider, SLIDER_VALUE);
    if (!value_pointer)
        return false;
    int value_type = gc_read_int(slider, SLIDER_VALUE_TYPE);
    if (value_type == FLOAT_VALUE)
        *value = gc_read_float(value_pointer, 0);
    else if (value_type == INT_VALUE)
        *value = (float)gc_read_int(value_pointer, 0);
    else
        return false;
    return true;
}


// `draw_slider_number` draws `text` right of the slider bar, centered on the button height, in
// the font and color of the slider label.
static void draw_slider_number(void *slider, const char *text) {
    void *font = gc_read_pointer(slider, SLIDER_FONT);
    const void *bar = gc_read_pointer(slider, SLIDER_BAR_IMAGE);
    const void *button = gc_read_pointer(slider, SLIDER_BUTTON_IMAGE);
    if (!font || !bar || !button)
        return;
    int x = gc_read_int(slider, WIDGET_X) + gc_read_int(bar, IMAGE_WIDTH) + NUMBER_GAP;
    int text_offset = (gc_read_int(button, IMAGE_HEIGHT) - gc_read_int(font, FONT_HEIGHT)) / 2;
    int y = gc_read_int(slider, WIDGET_Y) + text_offset;
    SetImageColorFunction set_color = (SetImageColorFunction)SET_IMAGE_COLOR_ADDRESS;
    set_color(gc_read_pointer(font, FONT_IMAGE), gc_read_int(slider, WIDGET_COLOR));
    ((DrawTextFunction)DRAW_TEXT_ADDRESS)(font, &x, &y, text, TEXT_SCALE);
}


// `hook_slider_draw` draws each slider, then its number: a Mod page slider shows its value with
// its unit, and any other slider shows its position from 0 to `MAX_SLIDER_NUMBER`.
static void THISCALL hook_slider_draw(void *slider) {
    original_slider_draw(slider);
    char text[NUMBER_TEXT_SIZE];
    if (mod_options_format_option_number(gc_read_pointer(slider, SLIDER_VALUE), text,
                                         sizeof text)) {
        draw_slider_number(slider, text);
        return;
    }
    float value;
    float min_value = gc_read_float(slider, SLIDER_MIN_VALUE);
    float max_value = gc_read_float(slider, SLIDER_MAX_VALUE);
    if (!read_slider_value(slider, &value) || max_value <= min_value)
        return;
    float share = fminf(fmaxf((value - min_value) / (max_value - min_value), 0), 1);
    snprintf(text, sizeof text, "%d", (int)lroundf(share * MAX_SLIDER_NUMBER));
    draw_slider_number(slider, text);
}


// `install_hooks` installs the options load and save, slider binding, and General page build
// hooks that add the mod sliders. It returns false at the first failed hook.
static bool install_hooks(InstallHookFunction install_hook) {
    // The load and save hooks are installed first. Otherwise, a failed install could leave a mod
    // slider on the page, and its value would never be saved.
    original_load_menu_options =
        install_hook(LOAD_MENU_OPTIONS_ADDRESS, LOAD_MENU_OPTIONS_STOLEN_BYTES,
                     (const void *)hook_load_menu_options);
    original_save_menu_options =
        install_hook(SAVE_MENU_OPTIONS_ADDRESS, SAVE_MENU_OPTIONS_STOLEN_BYTES,
                     (const void *)hook_save_menu_options);
    if (!original_load_menu_options || !original_save_menu_options)
        return false;
    original_bind_slider = install_hook(BIND_FLOAT_SLIDER_ADDRESS, BIND_FLOAT_SLIDER_STOLEN_BYTES,
                                        (const void *)hook_bind_slider);
    if (!original_bind_slider)
        return false;
    original_build_general_page =
        install_hook(BUILD_GENERAL_PAGE_ADDRESS, BUILD_GENERAL_PAGE_STOLEN_BYTES,
                     (const void *)hook_build_general_page);
    return original_build_general_page != NULL;
}


// `options_page_install_hooks` clears the page build state, then installs the slider draw hook
// and the hooks of `install_hooks`, and logs each failure with the change that it loses.
void options_page_install_hooks(InstallHookFunction install_hook) {
    building_page = NULL;
    voice_label = NULL;
    original_slider_draw = install_hook(SLIDER_DRAW_ADDRESS, SLIDER_DRAW_STOLEN_BYTES,
                                        (const void *)hook_slider_draw);
    if (!original_slider_draw)
        mod_write_log(
            "options_page: hook of the slider draw failed: the option sliders show no number");
    if (!install_hooks(install_hook))
        mod_write_log(
            "options_page: hook of the options menu failed: no mod sliders in the options");
}
