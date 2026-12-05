// This file adds a Mod tab, labeled "second drop", to the game options window. The General,
// Video and Controls pages get it as a fourth tab: a text widget that opens the Mod page on a
// click. The list on that page gets one game option widget (check box, choice row or slider)
// per mod setting. The `borderless` setting shows on the Video page instead, below the screen
// sizes (resolution.c). Accept writes the changed values to the settings file. Each value then
// takes effect at once or at the next map load, by the `apply_time` of its setting. The game's
// list update leaves the mouse wheel to lists with selectable items; a hook of it scrolls the
// other menu lists, such as the Mod list, by the wheel while the cursor is over them.
// Game facts: docs/game/drawing.md, section "Menu dialogs and the options window".
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mod.h"
#include "interface.h"
#include "settings.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_input.h"

// The page name is also the click command of the tab. The dialog parser then reads
// `dialogs/options_mod.txt`, or its `_OND` or `_PX` copy by faction, and the Reset button of that
// page sends `RESET_COMMAND`.
#define MOD_PAGE_NAME "options_mod"
#define RESET_COMMAND "options_mod_reset"
#define TAB_LABEL "second drop"
#define VALUE_TEXT_SIZE 16        // a setting value as text, as in the settings file

// Option widgets: size in bytes and field offsets. The game addresses that this file uses are in
// gc_drawing.h, gc_input.h and gc_application.h.
#define CHECKBOX_BYTES 0x50
#define CHOICE_ROW_BYTES 0x60
#define WIDGET_LABEL 0x34            // label part of each option widget
#define LABEL_VALUE_POINTER 0        // in the label part: pointer to the widget value
#define LABEL_ON_LEFT 0              // constructor flag: label ends left of the control

// Text widget of the tab, and the click fields of the base widget.
#define TEXT_BYTES 0x64
#define TEXT_LEFT_MIDDLE 8        // text flags: left aligned (0), vertically middle (8)
#define WIDGET_CLICK_SOUND 0x20
#define WIDGET_HOVER_SOUND 0x24
// Indices in the menu sound table (0x66f7e0): "MOUSEOVER1" and "BUTTONPRESS3", the sounds of the
// game tab buttons.
#define HOVER_SOUND_INDEX 1
#define CLICK_SOUND_INDEX 5

// List widget of the page, and the widget list of a dialog: a linked list of nodes that hold a
// widget each.
#define LIST_IS_SELECTABLE 0x6c        // byte: keys and clicks select list items
#define LIST_PASSES_CLICKS 0x6d        // byte: a click on an item stays with that item
#define ITEM_HEIGHT 20                 // as on the General page
#define DIALOG_FIRST_NODE 0
#define LIST_ITEM_COUNT 0x48              // int: items in the list
#define LIST_FIRST_SHOWN_ITEM 0x70        // int: index of the top item in view
#define LIST_SHOWN_ITEM_COUNT 0x74        // int: items that fit in the list area
// The list update (`LIST_UPDATE_ADDRESS`, slot 0 of `LIST_VTABLE_ADDRESS`) starts with the 6 bytes
// `push ebp; mov ebp, esp; and esp, -8`. It reads the wheel only while `LIST_IS_SELECTABLE` is
// set, and then moves the selection; the lists with the flag cleared, such as the Mod list, would
// not scroll without the hook.

// The mouse update (0x418fc0) sets the wheel direction byte once per frame, from the DirectInput
// wheel motion: `WHEEL_UP`, `WHEEL_DOWN`, or 0 without a wheel move. The mouse object also holds
// the cursor position, and each widget its area (left, top, width, height ints). The widget
// hover test (0x4621e0) compares the two.
#define WIDGET_X 4
#define WIDGET_Y 8
#define WIDGET_WIDTH 0xc
#define WIDGET_HEIGHT 0x10
// The list scrolls 2 rows per wheel step. The 3 lines per step of Windows would scroll it too
// fast.
#define WHEEL_STEP_ROWS 2

#define GAME_FACTION 0x44        // 0 Crayven, 1 Order, 2 Phoenix
#define FACTION_COUNT 3

// Tab text area in page coordinates, in the row of the game tabs at y 54, next to the Controls
// tab (x 298).
#define TAB_X 419
#define TAB_Y 54
#define TAB_WIDTH 109
#define TAB_HEIGHT 32

// Choice values start far above the screen size indices of the game. The choice entry hook of
// resolution.c (0x463200) adds the modern sizes after an entry of value 2, and would also add
// them to a mod choice row with that value.
#define CHOICE_VALUE_BASE 100
#define CELL_BYTES 4        // one value cell: a byte, an int, or a float

typedef void *(THISCALL *ConstructOptionWidgetFunction)(void *widget, int flag);
typedef void(THISCALL *SetLabelFunction)(void *label, const char *text);
typedef void(THISCALL *AddChoiceFunction)(void *row, const char *text, int value);
typedef void(THISCALL *BindSliderFunction)(void *slider, void *value);
typedef void(THISCALL *SetAreaFunction)(void *widget, int x, int y, int width, int height);
typedef void(THISCALL *AddListItemFunction)(void *list, void *widget, int value);
typedef void(THISCALL *ClearListFunction)(void *list);
typedef void(THISCALL *SetItemHeightFunction)(void *list, int item_height);
typedef void *(THISCALL *ConstructTextFunction)(void *text_widget, int flags);
typedef void(THISCALL *SetTextFontFunction)(void *text_widget, const char *font_file);
typedef void(THISCALL *SetTextFunction)(void *text_widget, const char *text);
typedef void(THISCALL *SetClickFunction)(void *widget, const void *handler, char *command);
typedef void(THISCALL *AddDialogWidgetFunction)(void *dialog, void *widget);
typedef void(THISCALL *ListUpdateFunction)(void *list);

// Tab fonts by faction. The tab of the open page shows in the white font.
static const char *const TAB_FONTS[FACTION_COUNT] = {
    "gfx/font/font_mui.tga",
    "gfx/font/font_mui_ond.tga",
    "gfx/font/font_mui_px.tga",
};
static const char *const OPEN_TAB_FONTS[FACTION_COUNT] = {
    "gfx/font/font_mui_white.tga",
    "gfx/font/font_mui_white_ond.tga",
    "gfx/font/font_mui_white_px.tga",
};

static ModConfig *config;
// Value cells of the page widgets in the game heap, `CELL_BYTES` per row of `SETTINGS`, in the
// same order. Headings and the settings on no page keep an unused cell.
static uint8_t *option_cells;
// Value of each setting in the settings file, or its default, in the text form of `format_cell`.
// Accept compares the cells with these texts to find the changed values.
static char saved_values[MAX_SETTINGS][VALUE_TEXT_SIZE];
// Values accepted for the next map load. Only the rows with `is_pending` set hold one.
static char pending_values[MAX_SETTINGS][VALUE_TEXT_SIZE];
static bool is_pending[MAX_SETTINGS];
static ListUpdateFunction original_list_update;


// `is_page_setting` tells whether `setting` has a value widget on the Mod or the Video page.
static bool is_page_setting(const Setting *setting) {
    return setting->kind != SETTING_HEADING && setting->page != SETTING_OFF_PAGE;
}


// `is_number_setting` tells whether `setting` shows as a slider: a whole number or a float.
static bool is_number_setting(const Setting *setting) {
    return setting->kind == SETTING_WHOLE || setting->kind == SETTING_FLOAT;
}


// `find_option_index` returns the row of `SETTINGS` that sets the setting `name`, or -1 when
// `name` is unknown or has no widget on the Mod or the Video page.
static int find_option_index(const char *name) {
    int setting_index = settings_find_setting_index(name);
    if (setting_index < 0 || !is_page_setting(&SETTINGS[setting_index]))
        return -1;
    return setting_index;
}


// `get_cell` returns the value cell of the row `option_index`.
static void *get_cell(int option_index) {
    return &option_cells[option_index * CELL_BYTES];
}


// `find_choice_index` returns the choice of `option` with the value text `value`. An unknown
// value gives the first choice.
static int find_choice_index(const Setting *option, const char *value) {
    for (int choice_index = 0; choice_index < option->choice_count; choice_index++) {
        if (!strcmp(option->choices[choice_index].value, value))
            return choice_index;
    }
    return 0;
}


// `clamp_number` limits `number` to the slider range of `option`.
static float clamp_number(const Setting *option, float number) {
    return fminf(fmaxf(number, option->min_value), option->max_value);
}


// `write_cell` converts the value text `value` of `option` to the cell form of its widget: a
// byte for a check box, a choice value for a choice row, and a number within the slider range.
static void write_cell(const Setting *option, void *cell, const char *value) {
    if (option->kind == SETTING_ON_OFF) {
        gc_write_byte(cell, 0, !strcmp(value, "true"));
        return;
    }
    if (option->kind == SETTING_CHOICE) {
        gc_write_int(cell, 0, CHOICE_VALUE_BASE + find_choice_index(option, value));
        return;
    }
    float number = clamp_number(option, strtof(value, NULL));
    if (option->kind == SETTING_WHOLE)
        gc_write_int(cell, 0, (int)lroundf(number));
    else
        gc_write_float(cell, 0, number);
}


// `format_cell` writes the value in `cell` as the text of the settings file, the reverse of
// `write_cell`. Floats keep one decimal, the precision of the slider number.
static void format_cell(const Setting *option, const void *cell, char *text, int text_size) {
    if (option->kind == SETTING_ON_OFF) {
        snprintf(text, text_size, "%s", gc_read_byte(cell, 0) ? "true" : "false");
    } else if (option->kind == SETTING_CHOICE) {
        // A value outside the choices would index past them; it reads as the first choice.
        int choice_index = gc_read_int(cell, 0) - CHOICE_VALUE_BASE;
        bool is_known = choice_index >= 0 && choice_index < option->choice_count;
        snprintf(text, text_size, "%s", option->choices[is_known ? choice_index : 0].value);
    } else if (option->kind == SETTING_WHOLE) {
        snprintf(text, text_size, "%d", gc_read_int(cell, 0));
    } else {
        snprintf(text, text_size, "%.1f", gc_read_float(cell, 0));
    }
}


// `save_normalized_value` stores `value` as the saved value of the row `option_index`, in the text
// that `format_cell` makes, and writes it into the row's value cell. A value such as "0.50" would
// otherwise differ from the cell text "0.5", and Accept would write the setting again although it
// did not change.
static void save_normalized_value(int option_index, const char *value) {
    const Setting *option = &SETTINGS[option_index];
    uint32_t cell = 0;
    write_cell(option, &cell, value);
    format_cell(option, &cell, saved_values[option_index], VALUE_TEXT_SIZE);

    // After a core reload while the options are open, the page widgets keep the cells of the old
    // core, and the options load hook does not run again to fill the new cells. Accept would
    // then read the new cells as zeroed and save every setting as off.
    if (option_cells)
        write_cell(option, get_cell(option_index), value);
}


// `mod_options_start` runs at each core load, after `settings_apply_setting_defaults` and before
// `settings_read_file`. It makes the value cells and keeps the default of each page setting as its
// saved value.
void mod_options_start(ModConfig *mod_config) {
    config = mod_config;

    // The cells are in the game heap because the widgets keep pointers to them: cells in the core
    // heap would dangle after a core reload while the options are open. Each core load leaks them.
    GameNewFunction game_new = (GameNewFunction)GAME_NEW_ADDRESS;
    option_cells = game_new(SETTING_COUNT * CELL_BYTES);
    if (option_cells)
        memset(option_cells, 0, SETTING_COUNT * CELL_BYTES);

    // The pending values of the previous core are dropped: `settings_read_file` then applies the
    // values of the settings file at once.
    for (int option_index = 0; option_index < SETTING_COUNT; option_index++) {
        const Setting *option = &SETTINGS[option_index];
        is_pending[option_index] = false;
        if (!is_page_setting(option))
            continue;
        save_normalized_value(option_index, option->default_value);
    }
}


// `mod_options_note_option_value` keeps `value`, read from the settings file, as the saved value
// of the setting `name`. Settings without a row on the Mod page are ignored.
void mod_options_note_option_value(const char *name, const char *value) {
    int option_index = find_option_index(name);
    if (option_index >= 0)
        save_normalized_value(option_index, value);
}


// `fill_cells` sets each value cell to the default of its setting when `is_default`, and to the
// saved value otherwise.
static void fill_cells(bool is_default) {
    if (!option_cells)
        return;
    for (int option_index = 0; option_index < SETTING_COUNT; option_index++) {
        const Setting *option = &SETTINGS[option_index];
        if (!is_page_setting(option))
            continue;

        // The Reset button of the Mod page keeps the values of the settings on the Video page.
        // Otherwise, it would change settings that the Mod page does not show.
        if (is_default && option->page == SETTING_ON_VIDEO_PAGE)
            continue;
        const char *value = is_default ? option->default_value : saved_values[option_index];
        write_cell(option, get_cell(option_index), value);
    }
}


// `mod_options_load` sets the value cells to the saved values. The options load hook calls it
// when the options open and at Back, but not at the Reset of the General page.
void mod_options_load(void) {
    fill_cells(false);
}


// `mod_options_save` runs at Accept. It writes each changed value to the settings file, applies
// those of `APPLY_AT_ACCEPT` settings at once, and keeps those of `APPLY_AT_MISSION_START`
// settings for `mod_options_apply_mission_start`.
void mod_options_save(void) {
    if (!option_cells)
        return;
    for (int option_index = 0; option_index < SETTING_COUNT; option_index++) {
        const Setting *option = &SETTINGS[option_index];
        if (!is_page_setting(option))
            continue;
        char value[VALUE_TEXT_SIZE];
        format_cell(option, get_cell(option_index), value, sizeof value);
        if (!strcmp(value, saved_values[option_index]))
            continue;

        // Save the changed value. A value for the next map load is kept until then, and a value
        // for Accept is applied now.
        settings_save_config_line(option->name, value);
        snprintf(saved_values[option_index], VALUE_TEXT_SIZE, "%s", value);
        if (option->apply_time == APPLY_AT_MISSION_START) {
            snprintf(pending_values[option_index], VALUE_TEXT_SIZE, "%s", value);
            is_pending[option_index] = true;
        }
        if (option->apply_time == APPLY_AT_ACCEPT)
            settings_apply(option->name, value, config);
    }
}


// `mod_options_apply_mission_start` applies the values that Accept kept for the next map load. The
// core runs it at each map load, before `bridge_note_map_loaded`.
void mod_options_apply_mission_start(void) {
    for (int option_index = 0; option_index < SETTING_COUNT; option_index++) {
        if (!is_pending[option_index])
            continue;
        is_pending[option_index] = false;
        settings_apply(SETTINGS[option_index].name, pending_values[option_index], config);
    }
}


// `mod_options_format_option_number` writes the number and unit that a Mod page slider shows, when
// `value` is the value cell of such a slider. Returns false for any other slider value.
bool mod_options_format_option_number(const void *value, char *text, int text_size) {
    if (!option_cells || !value)
        return false;
    for (int option_index = 0; option_index < SETTING_COUNT; option_index++) {
        const Setting *option = &SETTINGS[option_index];
        bool is_page_number = is_page_setting(option) && is_number_setting(option);
        if (!is_page_number || value != get_cell(option_index))
            continue;
        if (option->kind == SETTING_WHOLE)
            snprintf(text, text_size, "%d%s", gc_read_int(value, 0), option->unit);
        else
            snprintf(text, text_size, "%.1f%s", gc_read_float(value, 0), option->unit);
        return true;
    }
    return false;
}


// `get_label` returns the label of `option` in the game language: French when the voice slider
// label on the General page is French, English otherwise. The options window builds the General
// page before any other tab.
static const char *get_label(const Setting *option) {
    return options_page_is_french_menu() ? option->french_label : option->english_label;
}


// `get_choice_label` returns the label of `choice` in the game language, as `get_label` does.
static const char *get_choice_label(const SettingChoice *choice) {
    return options_page_is_french_menu() ? choice->french_label : choice->english_label;
}


// `construct_option_widget` builds an option widget of `widget_bytes` in the game heap, with the
// game constructor at `constructor_address`, and sets its label. Returns NULL when the game heap
// has no room.
static void *construct_option_widget(int widget_bytes, uintptr_t constructor_address,
                                     const char *label) {
    void *memory = ((GameNewFunction)GAME_NEW_ADDRESS)(widget_bytes);
    if (!memory)
        return NULL;
    void *widget = ((ConstructOptionWidgetFunction)constructor_address)(memory, LABEL_ON_LEFT);
    ((SetLabelFunction)SET_LABEL_ADDRESS)(gc_get_field_address(widget, WIDGET_LABEL), label);
    return widget;
}


// `fit_widget_area` sets the area of `widget` at the top left corner, with the width and height
// that the widget takes from its content. The list or page that holds the widget then places it.
static void fit_widget_area(void *widget) {
    void *const *vtable = gc_read_vtable(widget);
    SetAreaFunction set_area = (SetAreaFunction)vtable[SET_AREA_SLOT];
    set_area(widget, 0, 0, AREA_FROM_CONTENT, AREA_FROM_CONTENT);
}


// `add_list_item` sets the area of `widget` and adds it to `list`, as the General page builder
// (0x4748f0) adds its widgets. The list draw then places each item at its row.
static void add_list_item(void *list, void *widget) {
    fit_widget_area(widget);
    ((AddListItemFunction)ADD_LIST_ITEM_ADDRESS)(list, widget, 0);
}


// `build_option_widget` builds the widget of the row `option_index` with the text `label`, bound
// to the value cell of the row: a check box, a slider, or a choice row without its entries.
// Returns NULL when the game heap has no room.
static void *build_option_widget(int option_index, const char *label) {
    const Setting *option = &SETTINGS[option_index];
    void *cell = get_cell(option_index);
    if (option->kind == SETTING_ON_OFF) {
        void *checkbox =
            construct_option_widget(CHECKBOX_BYTES, CONSTRUCT_CHECKBOX_ADDRESS, label);
        if (checkbox)
            gc_write_pointer(gc_get_field_address(checkbox, WIDGET_LABEL), LABEL_VALUE_POINTER,
                             cell);
        return checkbox;
    }

    // A slider takes the range of its setting and binds the cell by the value type.
    if (is_number_setting(option)) {
        void *slider = construct_option_widget(SLIDER_BYTES, CONSTRUCT_SLIDER_ADDRESS, label);
        if (!slider)
            return NULL;
        gc_write_float(slider, SLIDER_MIN_VALUE, option->min_value);
        gc_write_float(slider, SLIDER_MAX_VALUE, option->max_value);
        bool is_whole = option->kind == SETTING_WHOLE;
        uintptr_t bind_address = is_whole ? BIND_WHOLE_SLIDER_ADDRESS : BIND_FLOAT_SLIDER_ADDRESS;
        ((BindSliderFunction)bind_address)(slider, cell);
        return slider;
    }

    // Headings and the note line are choice rows without a value or entries: the choice row draw
    // (0x463050) then shows only the label.
    void *row = construct_option_widget(CHOICE_ROW_BYTES, CONSTRUCT_CHOICE_ROW_ADDRESS, label);
    if (!row || option->kind == SETTING_HEADING)
        return row;
    gc_write_pointer(gc_get_field_address(row, WIDGET_LABEL), LABEL_VALUE_POINTER, cell);
    return row;
}


// `add_choices` adds an entry to `row` for each choice of `option`, with the choice values
// that `write_cell` uses.
static void add_choices(void *row, const Setting *option) {
    AddChoiceFunction add_choice = (AddChoiceFunction)ADD_CHOICE_ADDRESS;
    for (int choice_index = 0; choice_index < option->choice_count; choice_index++) {
        const char *choice_label = get_choice_label(&option->choices[choice_index]);
        add_choice(row, choice_label, CHOICE_VALUE_BASE + choice_index);
    }
}


// `fill_mod_list` puts one widget into the list of the Mod page for each row of `SETTINGS` on
// that page, headings included.
static void fill_mod_list(void *list) {
    // The list set-up of the General page builder (0x4748f0): clicks go to the item widgets.
    ((ClearListFunction)CLEAR_LIST_ADDRESS)(list);
    ((SetItemHeightFunction)SET_ITEM_HEIGHT_ADDRESS)(list, ITEM_HEIGHT);
    gc_write_byte(list, LIST_IS_SELECTABLE, false);
    gc_write_byte(list, LIST_PASSES_CLICKS, true);

    for (int option_index = 0; option_index < SETTING_COUNT; option_index++) {
        const Setting *option = &SETTINGS[option_index];
        if (option->page != SETTING_ON_MOD_PAGE)
            continue;
        void *widget = build_option_widget(option_index, get_label(option));
        if (!widget)
            continue;

        // The area is set before the entries are added, as the video page builder (0x47e380)
        // does for its size row. Each entry then widens the row.
        add_list_item(list, widget);
        if (option->kind == SETTING_CHOICE)
            add_choices(widget, option);
    }
}


// `find_page_list` returns the first list widget in the widget list of `dialog`, or NULL. The
// Mod page file has one LIST line.
static void *find_page_list(const void *dialog) {
    const void *node = gc_read_pointer(dialog, DIALOG_FIRST_NODE);
    for (; node; node = gc_read_pointer(node, NODE_NEXT)) {
        void *widget = gc_read_pointer(node, NODE_OBJECT);
        if (widget && gc_read_pointer(widget, 0) == (void *)LIST_VTABLE_ADDRESS)
            return widget;
    }
    return NULL;
}


// `scroll_list_by_wheel` moves the top item of `list` by `WHEEL_STEP_ROWS` rows for a mouse wheel
// step of this frame, and keeps the last item at or below the bottom of the list area.
static void scroll_list_by_wheel(void *list) {
    const void *mouse = gc_read_pointer((const void *)MOUSE_POINTER_ADDRESS, 0);
    int wheel_direction = gc_read_byte(mouse, MOUSE_WHEEL_DIRECTION);
    int row_change;
    if (wheel_direction == WHEEL_UP)
        row_change = -WHEEL_STEP_ROWS;
    else if (wheel_direction == WHEEL_DOWN)
        row_change = WHEEL_STEP_ROWS;
    else
        return;

    // The lower limit comes last; otherwise, a list shorter than its area would get a negative
    // top item.
    int item_count = gc_read_int(list, LIST_ITEM_COUNT);
    int max_first_index = item_count - gc_read_int(list, LIST_SHOWN_ITEM_COUNT);
    int first_index = gc_read_int(list, LIST_FIRST_SHOWN_ITEM) + row_change;
    if (first_index > max_first_index)
        first_index = max_first_index;
    if (first_index < 0)
        first_index = 0;
    gc_write_int(list, LIST_FIRST_SHOWN_ITEM, first_index);
}


// `is_cursor_over_widget` tells whether the mouse cursor lies in the area of `widget`, edges
// included.
static bool is_cursor_over_widget(const void *widget) {
    const void *mouse = gc_read_pointer((const void *)MOUSE_POINTER_ADDRESS, 0);
    int cursor_x = gc_read_int(mouse, MOUSE_CURSOR_X);
    int cursor_y = gc_read_int(mouse, MOUSE_CURSOR_Y);
    int left = gc_read_int(widget, WIDGET_X);
    int top = gc_read_int(widget, WIDGET_Y);
    bool is_inside_x = cursor_x >= left && cursor_x <= left + gc_read_int(widget, WIDGET_WIDTH);
    bool is_inside_y = cursor_y >= top && cursor_y <= top + gc_read_int(widget, WIDGET_HEIGHT);
    return is_inside_x && is_inside_y;
}


// `hook_list_update` scrolls `list` by the mouse wheel when it has no selectable items and the
// cursor is over it, then runs the game's list update on it. Selectable lists keep the game's
// behavior.
static void THISCALL hook_list_update(void *list) {
    // The scroll comes before the update; the update then moves the scroll bar thumb to the new
    // top item in the same frame. The game's update already moves the selection of a selectable
    // list by the wheel. On a page with two lists, both would scroll without the cursor test.
    bool is_selectable = gc_read_byte(list, LIST_IS_SELECTABLE) != 0;
    if (!is_selectable && is_cursor_over_widget(list))
        scroll_list_by_wheel(list);
    original_list_update(list);
}


// `get_faction_index` returns the faction that the game menus show, or Crayven (0) when it is
// unknown or out of range.
static int get_faction_index(void) {
    const void *game_options = gc_read_pointer((const void *)GAME_OPTIONS_POINTER_ADDRESS, 0);
    int faction_index = game_options ? gc_read_int(game_options, GAME_FACTION) : 0;
    return faction_index >= 0 && faction_index < FACTION_COUNT ? faction_index : 0;
}


// `add_mod_tab` adds the Mod tab text to the options page `dialog`. While the Mod page is open
// (`is_open`), the tab shows in white and takes no clicks, like the PICTURE line of the open tab
// on the game pages. Otherwise, a click on it opens the Mod page.
static void add_mod_tab(void *dialog, bool is_open) {
    void *memory = ((GameNewFunction)GAME_NEW_ADDRESS)(TEXT_BYTES);
    if (!memory)
        return;
    void *tab = ((ConstructTextFunction)CONSTRUCT_TEXT_ADDRESS)(memory, TEXT_LEFT_MIDDLE);

    // The font is set before the area, as the dialog parser does for a TEXT line: the area setter
    // (slot 4, 0x46a4d0) divides the area height by the font height.
    int faction_index = get_faction_index();
    const char *font = is_open ? OPEN_TAB_FONTS[faction_index] : TAB_FONTS[faction_index];
    ((SetTextFontFunction)SET_TEXT_FONT_ADDRESS)(tab, font);
    void *const *vtable = gc_read_vtable(tab);
    SetAreaFunction set_area = (SetAreaFunction)vtable[SET_AREA_SLOT];
    set_area(tab, title_screen_find_menu_x(TAB_X), title_screen_find_menu_y(TAB_Y), TAB_WIDTH,
             TAB_HEIGHT);
    ((SetTextFunction)SET_TEXT_ADDRESS)(tab, TAB_LABEL);

    // The command is in the game heap because the base widget destructor (0x462040) frees it
    // there. On a click, the dialog update (0x4613a0) passes it to the click handler, here the
    // dialog change (0x459bc0).
    char *command = NULL;
    if (!is_open)
        command = ((GameNewFunction)GAME_NEW_ADDRESS)(sizeof MOD_PAGE_NAME);
    if (command) {
        memcpy(command, MOD_PAGE_NAME, sizeof MOD_PAGE_NAME);
        ((SetClickFunction)SET_CLICK_ADDRESS)(tab, (const void *)CHANGE_DIALOG_ADDRESS, command);
        gc_write_int(tab, WIDGET_HOVER_SOUND, HOVER_SOUND_INDEX);
        gc_write_int(tab, WIDGET_CLICK_SOUND, CLICK_SOUND_INDEX);
    }
    ((AddDialogWidgetFunction)ADD_DIALOG_WIDGET_ADDRESS)(dialog, tab);
}


// `is_game_options_tab` returns whether `name` is the page of a game options tab, in any letter
// case.
static bool is_game_options_tab(const char *name) {
    const char *const tab_names[] = {"options_general", "options_video", "options_control"};
    int tab_count = sizeof tab_names / sizeof tab_names[0];
    for (int tab_index = 0; tab_index < tab_count; tab_index++) {
        if (!_stricmp(name, tab_names[tab_index]))
            return true;
    }
    return false;
}


// `mod_options_build_option_widget` builds the widget of the setting `name` for another options
// page. The widget is bound to the value cell of the setting. Accept saves it with the Mod page
// values.
void *mod_options_build_option_widget(const char *name) {
    int option_index = find_option_index(name);
    if (option_index < 0 || !option_cells)
        return NULL;
    void *widget = build_option_widget(option_index, get_label(&SETTINGS[option_index]));
    if (widget)
        fit_widget_area(widget);
    return widget;
}


// `mod_options_start_page_parse` runs before the dialog parser reads the page `name`, and returns
// the page name to parse. The Reset button of the Mod page sends `RESET_COMMAND` as a page name:
// the value cells then take the defaults, and the Mod page is built again to show them. Only
// Accept saves them.
const char *mod_options_start_page_parse(const char *name) {
    if (!name || _stricmp(name, RESET_COMMAND) != 0)
        return name;
    fill_cells(true);
    return MOD_PAGE_NAME;
}


// `mod_options_finish_page_parse` runs after the dialog parser built the page `name` into
// `dialog`. It adds the Mod tab to the game options tabs, and the tab and the setting widgets to
// the Mod page.
void mod_options_finish_page_parse(const char *name, void *dialog) {
    if (is_game_options_tab(name)) {
        add_mod_tab(dialog, false);
        return;
    }
    if (_stricmp(name, MOD_PAGE_NAME) != 0)
        return;

    // The page file gives the list its place, size and scroll bar; the mod fills it.
    add_mod_tab(dialog, true);
    void *list = find_page_list(dialog);
    if (list && option_cells) {
        fill_mod_list(list);
    } else {
        mod_write_log("mod_options: Mod options page: no list in dialogs/" MOD_PAGE_NAME ".txt");
    }
}


// `mod_options_install_hook` hooks the list update to scroll the menu lists without selectable
// items by the mouse wheel.
void mod_options_install_hook(InstallHookFunction install_hook) {
    original_list_update = install_hook(LIST_UPDATE_ADDRESS, LIST_UPDATE_STOLEN_BYTES,
                                        (const void *)hook_list_update);
    if (!original_list_update)
        mod_write_log("mod_options: hook of the list update failed: the mouse wheel does not "
                      "scroll the menu lists");
}
