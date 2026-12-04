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
#include "game_entity.h"
#include "game_object.h"

// The page name is also the click command of the tab. The dialog parser then reads
// `dialogs/options_mod.txt`, or its `_OND` or `_PX` copy by faction, and the Reset button of that
// page sends `RESET_COMMAND`.
#define MOD_PAGE_NAME "options_mod"
#define RESET_COMMAND "options_mod_reset"
#define TAB_LABEL "second drop"
#define VALUE_TEXT_SIZE 16                   // a setting value as text, as in the settings file

// Option widgets: size in bytes, constructor, and field offsets.
#define CHECKBOX_BYTES 0x50
#define CONSTRUCT_CHECKBOX_ADDRESS 0x462470
#define CHOICE_ROW_BYTES 0x60
#define CONSTRUCT_CHOICE_ROW_ADDRESS 0x462d80
#define ADD_CHOICE_ADDRESS 0x463200          // thiscall: row, text, value; widens the row
#define SLIDER_BYTES 0x5c
#define CONSTRUCT_SLIDER_ADDRESS 0x4629b0
#define BIND_FLOAT_SLIDER_ADDRESS 0x462d40
#define BIND_WHOLE_SLIDER_ADDRESS 0x462d60   // binds an int value
#define SLIDER_MIN_VALUE 0x50                // float slider range, for both value types
#define SLIDER_MAX_VALUE 0x54
#define WIDGET_LABEL 0x34                    // label part of each option widget
#define LABEL_VALUE_POINTER 0                // in the label part: pointer to the widget value
#define SET_LABEL_ADDRESS 0x462400           // thiscall on the label part; copies the text
#define LABEL_ON_LEFT 0                      // constructor flag: label ends left of the control
#define SET_AREA_SLOT 4                      // vtable slot of the area setter: x, y, width, height
#define AREA_FROM_CONTENT -1                 // width or height left to the widget; TODO: confirm

// Text widget of the tab, and the click fields of the base widget.
#define TEXT_BYTES 0x64
#define CONSTRUCT_TEXT_ADDRESS 0x46a350
#define TEXT_LEFT_MIDDLE 8                   // text flags: left aligned (0), vertically middle (8)
#define SET_TEXT_FONT_ADDRESS 0x46ab60
#define SET_TEXT_ADDRESS 0x46abe0
#define SET_CLICK_ADDRESS 0x462160           // thiscall: widget, click handler, command
#define CHANGE_DIALOG_ADDRESS 0x459bc0       // `Management::NewChangeDialogFunc`
#define WIDGET_CLICK_SOUND 0x20
#define WIDGET_HOVER_SOUND 0x24
// Indices in the menu sound table (0x66f7e0): "MOUSEOVER1" and "BUTTONPRESS3", the sounds of the
// game tab buttons.
#define HOVER_SOUND_INDEX 1
#define CLICK_SOUND_INDEX 5
#define ADD_DIALOG_WIDGET_ADDRESS 0x4616b0

// List widget of the page, and the widget list of a dialog: a linked list of nodes that hold a
// widget each.
#define LIST_VTABLE_ADDRESS 0x611af0
#define CLEAR_LIST_ADDRESS 0x467d50
#define SET_ITEM_HEIGHT_ADDRESS 0x467e40
#define ADD_LIST_ITEM_ADDRESS 0x467cc0
#define LIST_IS_SELECTABLE 0x6c              // byte: keys and clicks select list items
#define LIST_PASSES_CLICKS 0x6d              // byte: a click on an item stays with that item
#define ITEM_HEIGHT 20                       // as on the General page
#define DIALOG_FIRST_NODE 0
#define NODE_WIDGET 0
#define NODE_NEXT 4
#define LIST_ITEM_COUNT 0x48                 // int: items in the list
#define LIST_FIRST_SHOWN_ITEM 0x70           // int: index of the top item in view
#define LIST_SHOWN_ITEM_COUNT 0x74           // int: items that fit in the list area
// The list update (slot 0 of `LIST_VTABLE_ADDRESS`) starts with `push ebp; mov ebp, esp;
// and esp, -8`. It reads the wheel only while `LIST_IS_SELECTABLE` is set, and then moves the
// selection; the lists with the flag cleared, such as the Mod list, would not scroll without the
// hook.
#define LIST_UPDATE_ADDRESS 0x467460
#define LIST_UPDATE_STOLEN_BYTES 6

// The mouse update (0x418fc0) sets the wheel direction byte once per frame, from the DirectInput
// wheel motion: `WHEEL_UP`, `WHEEL_DOWN`, or 0 without a wheel move. The mouse object also holds
// the cursor position, and each widget its area (left, top, width, height ints). The widget
// hover test (0x4621e0) compares the two.
#define MOUSE_OBJECT_POINTER_ADDRESS 0x69b694
#define MOUSE_CURSOR_X 0x28
#define MOUSE_CURSOR_Y 0x2c
#define MOUSE_WHEEL_DIRECTION 0x30
#define WIDGET_X 4
#define WIDGET_Y 8
#define WIDGET_WIDTH 0xc
#define WIDGET_HEIGHT 0x10
#define WHEEL_UP 1
#define WHEEL_DOWN 2
// The list scrolls 2 rows per wheel step. The 3 lines per step of Windows would scroll it too
// fast.
#define WHEEL_STEP_ROWS 2

#define GAME_OPTIONS_POINTER_ADDRESS 0x69b69c
#define GAME_FACTION 0x44                    // 0 Crayven, 1 Order, 2 Phoenix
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
#define CELL_BYTES 4                         // one value cell: a byte, an int, or a float

typedef enum {
    OPTION_LABEL,                    // heading or note line, without a value
    OPTION_SWITCH,                   // check box; "true" or "false"
    OPTION_CHOICE,                   // choice row
    OPTION_NUMBER,                   // slider
} OptionKind;

// When a value changed at Accept takes effect. Movement settings wait for the next map load: a
// change during a formation could meet state set up under the old value (TODO: confirm whether
// a change at once is safe). The settings of the other gameplay, sound and dropship features
// also wait for the next map load. These features install their hooks at each core load and read
// the setting at each call. TODO: confirm why they do not apply at Accept.
typedef enum {
    APPLY_AT_MISSION_START,          // at the next map load
    APPLY_AT_ACCEPT,                 // at Accept, in the mod config
} ApplyTime;

typedef struct {
    const char *value;               // text of the value in the settings file
    const char *english_label;
    const char *french_label;
} OptionChoice;

// One row of the Mod page. A heading or note line sets only its kind and labels.
typedef struct {
    OptionKind kind;
    const char *name;                // setting name in the settings file
    const char *english_label;
    const char *french_label;
    ApplyTime apply_time;
    const char *default_value;       // as text; also the value of Reset on the Mod page
    const OptionChoice *choices;
    int choice_count;
    float min_value;                 // slider range
    float max_value;
    bool is_whole_number;            // the slider value is an int, not a float
    const char *unit;                // text after the number shown on the slider
    bool is_on_video_page;           // shown on the Video page, not on the Mod page
} ModOption;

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

static const OptionChoice REVERSE_KEY_CHOICES[] = {
    {
        .value = "alt",
        .english_label = "Alt",
        .french_label = "Alt",
    },
    {
        .value = "ctrl",
        .english_label = "Ctrl",
        .french_label = "Ctrl",
    },
    {
        .value = "shift",
        .english_label = "Shift",
        .french_label = "Maj",
    },
};

// Rows of the Mod page, from top to bottom. A default applies while the settings file does not
// set the value.
static const ModOption OPTIONS[] = {
    {
        .kind = OPTION_LABEL,
        .english_label = "MOVEMENT",
        .french_label = "D\xc9PLACEMENT",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "smoothroute",
        .english_label = "Route smoothing",
        .french_label = "Lissage des routes",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "smoothdriving",
        .english_label = "Smooth driving",
        .french_label = "Conduite fluide",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "orca",
        .english_label = "Unit avoidance (ORCA)",
        .french_label = "\xc9vitement des unit\xe9s",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "squadscoordination",
        .english_label = "Squad coordination",
        .french_label = "Coordination des escouades",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "setupthreads",
        .english_label = "Set-up threads",
        .french_label = "Calcul en parall\xe8le",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "squadboarding",
        .english_label = "Whole-squad boarding",
        .french_label = "Embarquement par escouade",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "formationboarding",
        .english_label = "Formation boarding",
        .french_label = "Embarquement en formation",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
    {
        .kind = OPTION_CHOICE,
        .name = "reverse_key",
        .english_label = "Backward move key",
        .french_label = "Touche marche arri\xe8re",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "alt",
        .choices = REVERSE_KEY_CHOICES,
        .choice_count = sizeof REVERSE_KEY_CHOICES / sizeof REVERSE_KEY_CHOICES[0],
    },
    {
        .kind = OPTION_SWITCH,
        .name = "crush",
        .english_label = "Run-over kills",
        .french_label = "\xc9" "crasement",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "disablehitslow",
        .english_label = "No hit slowdown",
        .french_label = "Pas de ralenti sous le feu",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "neuralpathing",
        .english_label = "Neural pathing",
        .french_label = "Pilotage neuronal",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "false",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "borderless",
        .english_label = "Borderless full screen",
        .french_label = "Plein \xe9" "cran sans bordure",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "true",
        .is_on_video_page = true,
    },
    {
        .kind = OPTION_LABEL,
        .english_label = "GRASS",
        .french_label = "HERBE",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "grass",
        .english_label = "Grass",
        .french_label = "Herbe",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "true",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "grass_density",
        .english_label = "Density",
        .french_label = "Densit\xe9",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "100",
        .min_value = GRASS_DENSITY_MIN_PERCENT,
        .max_value = GRASS_DENSITY_MAX_PERCENT,
        .is_whole_number = true,
        .unit = " %",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "grass_sparsity",
        .english_label = "Bare patches",
        .french_label = "Zones sans herbe",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "20",
        .min_value = GRASS_SPARSITY_MIN_PERCENT,
        .max_value = GRASS_SPARSITY_MAX_PERCENT,
        .is_whole_number = true,
        .unit = " %",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "grass_distance",
        .english_label = "Distance",
        .french_label = "Distance",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "1100",
        .min_value = GRASS_DISTANCE_MIN_METERS,
        .max_value = GRASS_DISTANCE_MAX_METERS,
        .is_whole_number = true,
        .unit = " m",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "grass_size",
        .english_label = "Size",
        .french_label = "Taille",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "80",
        .min_value = GRASS_SIZE_MIN_PERCENT,
        .max_value = GRASS_SIZE_MAX_PERCENT,
        .is_whole_number = true,
        .unit = " %",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "grass_brightness",
        .english_label = "Brightness",
        .french_label = "Luminosit\xe9",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "100",
        .min_value = GRASS_BRIGHTNESS_MIN_PERCENT,
        .max_value = GRASS_BRIGHTNESS_MAX_PERCENT,
        .is_whole_number = true,
        .unit = " %",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "grass_wind",
        .english_label = "Wind",
        .french_label = "Vent",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "200",
        .min_value = GRASS_WIND_MIN_PERCENT,
        .max_value = GRASS_WIND_MAX_PERCENT,
        .is_whole_number = true,
        .unit = " %",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "grass_gust_sheen",
        .english_label = "Gust sheen",
        .french_label = "Reflet des rafales",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "70",
        .min_value = GRASS_GUST_SHEEN_MIN_PERCENT,
        .max_value = GRASS_GUST_SHEEN_MAX_PERCENT,
        .is_whole_number = true,
        .unit = " %",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "grass_gust_sheen_fog",
        .english_label = "Gust sheen in fog",
        .french_label = "Reflet des rafales (brouillard)",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "70",
        .min_value = GRASS_GUST_SHEEN_MIN_PERCENT,
        .max_value = GRASS_GUST_SHEEN_MAX_PERCENT,
        .is_whole_number = true,
        .unit = " %",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "grass_trample",
        .english_label = "Trampled grass",
        .french_label = "Herbe pi\xe9tin\xe9" "e",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "grass_soft_edges",
        .english_label = "Soft edges",
        .french_label = "Bords adoucis",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "true",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "grass_edge_softness",
        .english_label = "Edge softness",
        .french_label = "Douceur des bords",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "80",
        .min_value = GRASS_EDGE_SOFTNESS_MIN_PERCENT,
        .max_value = GRASS_EDGE_SOFTNESS_MAX_PERCENT,
        .is_whole_number = true,
        .unit = " %",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "grass_trilinear",
        .english_label = "Trilinear filtering",
        .french_label = "Filtrage trilin\xe9" "aire",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "true",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "grass_mip_bias",
        .english_label = "Mipmap bias",
        .french_label = "D\xe9" "calage des mipmaps",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "0.0",
        .min_value = GRASS_MIP_BIAS_MIN,
        .max_value = GRASS_MIP_BIAS_MAX,
        .is_whole_number = false,
        .unit = "",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "grass_hide_game_weeds",
        .english_label = "Hide game weeds",
        .french_label = "Masquer les herbes du jeu",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
    {
        .kind = OPTION_LABEL,
        .english_label = "TREES",
        .french_label = "ARBRES",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "detailed_trees",
        .english_label = "Detailed trees",
        .french_label = "Arbres d\xe9taill\xe9s",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "true",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "tree_wind",
        .english_label = "Wind",
        .french_label = "Vent",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "70",
        .min_value = TREE_WIND_MIN_PERCENT,
        .max_value = TREE_WIND_MAX_PERCENT,
        .is_whole_number = true,
        .unit = " %",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "tree_leaf_grass_color",
        .english_label = "Leaf color from the grass",
        .french_label = "Feuilles couleur de l'herbe",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "50",
        .min_value = TREE_LEAF_GRASS_COLOR_MIN_PERCENT,
        .max_value = TREE_LEAF_GRASS_COLOR_MAX_PERCENT,
        .is_whole_number = true,
        .unit = " %",
    },
    {
        .kind = OPTION_LABEL,
        .english_label = "MAP",
        .french_label = "CARTE",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "fog_of_war",
        .english_label = "Fog of war",
        .french_label = "Brouillard de guerre",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "fog_of_war_gray",
        .english_label = "Gray fog of war",
        .french_label = "Brouillard gris",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "false",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "fog_of_war_gray_only",
        .english_label = "No black fog, gray only",
        .french_label = "Sans noir, gris seulement",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "fog_of_war_fade",
        .english_label = "Fog fade-in",
        .french_label = "Fondu du brouillard",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "terrain_renderer",
        .english_label = "Fast terrain draw",
        .french_label = "Dessin rapide du terrain",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "true",
    },
    {
        .kind = OPTION_LABEL,
        .english_label = "CAMERA",
        .french_label = "CAM\xc9RA",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "camera_zoom_range",
        .english_label = "Zoom from 15 to 130 m",
        .french_label = "Zoom de 15 \xe0 130 m",
        .apply_time = APPLY_AT_ACCEPT,
        .default_value = "true",
    },
    {
        .kind = OPTION_LABEL,
        .english_label = "SOUND",
        .french_label = "SON",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "music_loop",
        .english_label = "Music on repeat",
        .french_label = "Musique en boucle",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
    {
        .kind = OPTION_NUMBER,
        .name = "music_loop_pause",
        .english_label = "Pause between plays",
        .french_label = "Pause entre deux lectures",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "0",
        .min_value = 0,
        .max_value = 60,
        .is_whole_number = true,
        .unit = " s",
    },
    {
        .kind = OPTION_LABEL,
        .english_label = "DROPSHIPS",
        .french_label = "VAISSEAUX",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "dropship_reinforce",
        .english_label = "Call, reinforcement, healing",
        .french_label = "Appel, renforts et soins",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
    {
        .kind = OPTION_SWITCH,
        .name = "dropship_call_explored",
        .english_label = "Call on explored ground only",
        .french_label = "Appel en terrain explor\xe9 seulement",
        .apply_time = APPLY_AT_MISSION_START,
        .default_value = "true",
    },
};

#define OPTION_COUNT ((int)(sizeof OPTIONS / sizeof OPTIONS[0]))

static ModConfig *config;
// Value cells of the page widgets in the game heap, `CELL_BYTES` per row of `OPTIONS`, in the
// same order. Headings keep an unused cell.
static uint8_t *option_cells;
// Value of each setting in the settings file, or its default, in the text form of `format_cell`.
// Accept compares the cells with these texts to find the changed values.
static char saved_values[OPTION_COUNT][VALUE_TEXT_SIZE];
// Values accepted for the next map load, for the rows whose `is_pending` is set.
static char pending_values[OPTION_COUNT][VALUE_TEXT_SIZE];
static bool is_pending[OPTION_COUNT];
static ListUpdateFunction original_list_update;


// `find_option_index` returns the row of `OPTIONS` that sets the setting `name`, or -1.
static int find_option_index(const char *name) {
    for (int option_index = 0; option_index < OPTION_COUNT; option_index++) {
        const char *option_name = OPTIONS[option_index].name;
        if (option_name && !strcmp(option_name, name))
            return option_index;
    }
    return -1;
}


// `get_cell` returns the value cell of the row `option_index`.
static void *get_cell(int option_index) {
    return &option_cells[option_index * CELL_BYTES];
}


// `find_choice_index` returns the choice of `option` whose value text is `value`. An unknown
// value gives the first choice.
static int find_choice_index(const ModOption *option, const char *value) {
    for (int choice_index = 0; choice_index < option->choice_count; choice_index++) {
        if (!strcmp(option->choices[choice_index].value, value))
            return choice_index;
    }
    return 0;
}


// `clamp_number` limits `number` to the slider range of `option`.
static float clamp_number(const ModOption *option, float number) {
    return fminf(fmaxf(number, option->min_value), option->max_value);
}


// `write_cell` converts the value text `value` of `option` to the cell form of its widget: a
// byte for a check box, a choice value for a choice row, and a number within the slider range.
static void write_cell(const ModOption *option, void *cell, const char *value) {
    if (option->kind == OPTION_SWITCH) {
        write_byte(cell, 0, !strcmp(value, "true"));
        return;
    }
    if (option->kind == OPTION_CHOICE) {
        write_int(cell, 0, CHOICE_VALUE_BASE + find_choice_index(option, value));
        return;
    }
    float number = clamp_number(option, strtof(value, NULL));
    if (option->is_whole_number)
        write_int(cell, 0, (int)lroundf(number));
    else
        write_float(cell, 0, number);
}


// `format_cell` writes the value in `cell` as the text of the settings file, the reverse of
// `write_cell`. Floats keep one decimal, the precision of the slider number.
static void format_cell(const ModOption *option, const void *cell, char *text, int text_size) {
    if (option->kind == OPTION_SWITCH) {
        snprintf(text, text_size, "%s", read_byte(cell, 0) ? "true" : "false");
    } else if (option->kind == OPTION_CHOICE) {
        // A value outside the choices would index past them; it reads as the first choice.
        int choice_index = read_int(cell, 0) - CHOICE_VALUE_BASE;
        bool is_known = choice_index >= 0 && choice_index < option->choice_count;
        snprintf(text, text_size, "%s", option->choices[is_known ? choice_index : 0].value);
    } else if (option->is_whole_number) {
        snprintf(text, text_size, "%d", read_int(cell, 0));
    } else {
        snprintf(text, text_size, "%.1f", read_float(cell, 0));
    }
}


// `save_normalized_value` stores `value` as the saved value of the row `option_index`, in the text
// that `format_cell` makes, and writes it into the row's value cell. A value such as "0.50" would
// otherwise differ from the cell text "0.5", and Accept would write the setting again although it
// did not change.
static void save_normalized_value(int option_index, const char *value) {
    const ModOption *option = &OPTIONS[option_index];
    uint32_t cell = 0;
    write_cell(option, &cell, value);
    format_cell(option, &cell, saved_values[option_index], VALUE_TEXT_SIZE);

    // After a core reload while the options are open, the page widgets keep the cells of the old
    // core, and the options load hook does not run again to fill the new cells. Accept, which
    // reads the new cells, would then find them zeroed and save every setting as off.
    if (option_cells)
        write_cell(option, get_cell(option_index), value);
}


// `start_mod_options` runs at each core load, before `read_config`. It applies the default of
// each setting to `mod_config`, keeps the defaults as saved values, and makes the value cells.
void start_mod_options(ModConfig *mod_config) {
    config = mod_config;

    // The cells are in the game heap because the widgets keep pointers to them: cells in the core
    // heap would dangle after a core reload while the options are open. Each core load leaks them.
    GameNewFunction game_new = (GameNewFunction)GAME_NEW_ADDRESS;
    option_cells = game_new(OPTION_COUNT * CELL_BYTES);
    if (option_cells)
        memset(option_cells, 0, OPTION_COUNT * CELL_BYTES);

    // The pending values of the previous core are dropped: `read_config` then applies the values
    // of the settings file at once.
    for (int option_index = 0; option_index < OPTION_COUNT; option_index++) {
        const ModOption *option = &OPTIONS[option_index];
        is_pending[option_index] = false;
        if (!option->name)
            continue;
        apply_default_setting(option->name, option->default_value, config);
        save_normalized_value(option_index, option->default_value);
    }
}


// `note_mod_option_value` keeps `value`, read from the settings file, as the saved value of the
// setting `name`. Settings without a row on the Mod page are ignored.
void note_mod_option_value(const char *name, const char *value) {
    int option_index = find_option_index(name);
    if (option_index >= 0)
        save_normalized_value(option_index, value);
}


// `fill_cells` sets each value cell to the default of its setting when `is_default`, and to the
// saved value otherwise.
static void fill_cells(bool is_default) {
    if (!option_cells)
        return;
    for (int option_index = 0; option_index < OPTION_COUNT; option_index++) {
        const ModOption *option = &OPTIONS[option_index];
        if (!option->name)
            continue;

        // The Reset button of the Mod page keeps the values of the settings on the Video page.
        // Otherwise, it would change settings that the Mod page does not show.
        if (is_default && option->is_on_video_page)
            continue;
        const char *value = is_default ? option->default_value : saved_values[option_index];
        write_cell(option, get_cell(option_index), value);
    }
}


// `load_mod_options` sets the value cells to the saved values. The options load hook calls it
// when the options open and at Back, but not at the Reset of the General page.
void load_mod_options(void) {
    fill_cells(false);
}


// `save_mod_options` runs at Accept. It writes each changed value to the settings file, applies
// those of `APPLY_AT_ACCEPT` settings at once, and keeps those of `APPLY_AT_MISSION_START`
// settings for `apply_mission_start_options`.
void save_mod_options(void) {
    if (!option_cells)
        return;
    for (int option_index = 0; option_index < OPTION_COUNT; option_index++) {
        const ModOption *option = &OPTIONS[option_index];
        if (!option->name)
            continue;
        char value[VALUE_TEXT_SIZE];
        format_cell(option, get_cell(option_index), value, sizeof value);
        if (!strcmp(value, saved_values[option_index]))
            continue;

        // Save the changed value. A value for the next map load is kept until then, and a value
        // for Accept is applied now.
        save_config_line(option->name, value);
        snprintf(saved_values[option_index], VALUE_TEXT_SIZE, "%s", value);
        if (option->apply_time == APPLY_AT_MISSION_START) {
            snprintf(pending_values[option_index], VALUE_TEXT_SIZE, "%s", value);
            is_pending[option_index] = true;
        }
        if (option->apply_time == APPLY_AT_ACCEPT)
            apply_config_setting(option->name, value, config);
    }
}


// `apply_mission_start_options` applies the values that Accept kept for the next map load. The
// core runs it at each map load, before `note_map_loaded`.
void apply_mission_start_options(void) {
    for (int option_index = 0; option_index < OPTION_COUNT; option_index++) {
        if (!is_pending[option_index])
            continue;
        is_pending[option_index] = false;
        apply_config_setting(OPTIONS[option_index].name, pending_values[option_index], config);
    }
}


// `format_mod_option_number` writes the number and unit that a Mod page slider shows, when
// `value` is the value cell of such a slider. Returns false for any other slider value.
bool format_mod_option_number(const void *value, char *text, int text_size) {
    if (!option_cells || !value)
        return false;
    for (int option_index = 0; option_index < OPTION_COUNT; option_index++) {
        const ModOption *option = &OPTIONS[option_index];
        if (option->kind != OPTION_NUMBER || value != get_cell(option_index))
            continue;
        if (option->is_whole_number)
            snprintf(text, text_size, "%d%s", read_int(value, 0), option->unit);
        else
            snprintf(text, text_size, "%.1f%s", read_float(value, 0), option->unit);
        return true;
    }
    return false;
}


// `get_label` returns the label of `option` in the game language: French when the voice slider
// label on the General page is French, English otherwise. The options window builds the General
// page before any other tab.
static const char *get_label(const ModOption *option) {
    return is_french_options_menu() ? option->french_label : option->english_label;
}


// `get_choice_label` returns the label of `choice` in the game language, as `get_label` does.
static const char *get_choice_label(const OptionChoice *choice) {
    return is_french_options_menu() ? choice->french_label : choice->english_label;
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
    ((SetLabelFunction)SET_LABEL_ADDRESS)(get_field_address(widget, WIDGET_LABEL), label);
    return widget;
}


// `fit_widget_area` sets the area of `widget` at the top left corner, with the width and height
// that the widget takes from its content. The list or page that holds the widget then places it.
static void fit_widget_area(void *widget) {
    void *const *vtable = read_pointer(widget, 0);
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
    const ModOption *option = &OPTIONS[option_index];
    void *cell = get_cell(option_index);
    if (option->kind == OPTION_SWITCH) {
        void *checkbox = construct_option_widget(CHECKBOX_BYTES, CONSTRUCT_CHECKBOX_ADDRESS,
                                                 label);
        if (checkbox)
            write_pointer(get_field_address(checkbox, WIDGET_LABEL), LABEL_VALUE_POINTER, cell);
        return checkbox;
    }

    // A slider takes the range of its setting and binds the cell by the value type.
    if (option->kind == OPTION_NUMBER) {
        void *slider = construct_option_widget(SLIDER_BYTES, CONSTRUCT_SLIDER_ADDRESS, label);
        if (!slider)
            return NULL;
        write_float(slider, SLIDER_MIN_VALUE, option->min_value);
        write_float(slider, SLIDER_MAX_VALUE, option->max_value);
        uintptr_t bind_address = option->is_whole_number ? BIND_WHOLE_SLIDER_ADDRESS
                                                         : BIND_FLOAT_SLIDER_ADDRESS;
        ((BindSliderFunction)bind_address)(slider, cell);
        return slider;
    }

    // Headings and the note line are choice rows without a value or entries: the choice row draw
    // (0x463050) then shows only the label.
    void *row = construct_option_widget(CHOICE_ROW_BYTES, CONSTRUCT_CHOICE_ROW_ADDRESS, label);
    if (!row || option->kind == OPTION_LABEL)
        return row;
    write_pointer(get_field_address(row, WIDGET_LABEL), LABEL_VALUE_POINTER, cell);
    return row;
}


// `add_choices` adds an entry to `row` for each choice of `option`, with the choice values
// that `write_cell` uses.
static void add_choices(void *row, const ModOption *option) {
    AddChoiceFunction add_choice = (AddChoiceFunction)ADD_CHOICE_ADDRESS;
    for (int choice_index = 0; choice_index < option->choice_count; choice_index++) {
        const char *choice_label = get_choice_label(&option->choices[choice_index]);
        add_choice(row, choice_label, CHOICE_VALUE_BASE + choice_index);
    }
}


// `fill_mod_list` puts one widget per row of `OPTIONS` into the list of the Mod page, except for
// the settings that the Video page shows.
static void fill_mod_list(void *list) {
    // The list set-up of the General page builder (0x4748f0): clicks go to the item widgets.
    ((ClearListFunction)CLEAR_LIST_ADDRESS)(list);
    ((SetItemHeightFunction)SET_ITEM_HEIGHT_ADDRESS)(list, ITEM_HEIGHT);
    write_byte(list, LIST_IS_SELECTABLE, false);
    write_byte(list, LIST_PASSES_CLICKS, true);

    for (int option_index = 0; option_index < OPTION_COUNT; option_index++) {
        const ModOption *option = &OPTIONS[option_index];
        if (option->is_on_video_page)
            continue;
        void *widget = build_option_widget(option_index, get_label(option));
        if (!widget)
            continue;

        // The area is set before the entries are added, as the video page builder (0x47e380)
        // does for its size row. Each entry then widens the row.
        add_list_item(list, widget);
        if (option->kind == OPTION_CHOICE)
            add_choices(widget, option);
    }
}


// `find_page_list` returns the first list widget in the widget list of `dialog`, or NULL. The
// Mod page file has one LIST line.
static void *find_page_list(const void *dialog) {
    const void *node = read_pointer(dialog, DIALOG_FIRST_NODE);
    for (; node; node = read_pointer(node, NODE_NEXT)) {
        void *widget = read_pointer(node, NODE_WIDGET);
        if (widget && read_pointer(widget, 0) == (void *)LIST_VTABLE_ADDRESS)
            return widget;
    }
    return NULL;
}


// `scroll_list_by_wheel` moves the top item of `list` by `WHEEL_STEP_ROWS` rows for a mouse wheel
// step of this frame, and keeps the last item at or below the bottom of the list area.
static void scroll_list_by_wheel(void *list) {
    const void *mouse = read_pointer((const void *)MOUSE_OBJECT_POINTER_ADDRESS, 0);
    int wheel_direction = read_byte(mouse, MOUSE_WHEEL_DIRECTION);
    int row_change;
    if (wheel_direction == WHEEL_UP)
        row_change = -WHEEL_STEP_ROWS;
    else if (wheel_direction == WHEEL_DOWN)
        row_change = WHEEL_STEP_ROWS;
    else
        return;

    // The lower limit comes last; otherwise, a list shorter than its area would get a negative
    // top item.
    int item_count = read_int(list, LIST_ITEM_COUNT);
    int max_first_index = item_count - read_int(list, LIST_SHOWN_ITEM_COUNT);
    int first_index = read_int(list, LIST_FIRST_SHOWN_ITEM) + row_change;
    if (first_index > max_first_index)
        first_index = max_first_index;
    if (first_index < 0)
        first_index = 0;
    write_int(list, LIST_FIRST_SHOWN_ITEM, first_index);
}


// `is_cursor_over_widget` tells whether the mouse cursor lies in the area of `widget`, edges
// included.
static bool is_cursor_over_widget(const void *widget) {
    const void *mouse = read_pointer((const void *)MOUSE_OBJECT_POINTER_ADDRESS, 0);
    int cursor_x = read_int(mouse, MOUSE_CURSOR_X);
    int cursor_y = read_int(mouse, MOUSE_CURSOR_Y);
    int left = read_int(widget, WIDGET_X);
    int top = read_int(widget, WIDGET_Y);
    bool is_inside_x = cursor_x >= left && cursor_x <= left + read_int(widget, WIDGET_WIDTH);
    bool is_inside_y = cursor_y >= top && cursor_y <= top + read_int(widget, WIDGET_HEIGHT);
    return is_inside_x && is_inside_y;
}


// `hook_list_update` scrolls `list` by the mouse wheel when it has no selectable items and the
// cursor is over it, then runs the game's list update on it. Selectable lists keep the game's
// behavior.
static void THISCALL hook_list_update(void *list) {
    // The scroll comes before the update; the update then moves the scroll bar thumb to the new
    // top item in the same frame. The game's update already moves the selection of a selectable
    // list by the wheel. On a page with two lists, both would scroll without the cursor test.
    bool is_selectable = read_byte(list, LIST_IS_SELECTABLE) != 0;
    if (!is_selectable && is_cursor_over_widget(list))
        scroll_list_by_wheel(list);
    original_list_update(list);
}


// `get_faction_index` returns the faction that the game menus show, or Crayven (0) when it is
// unknown or out of range.
static int get_faction_index(void) {
    const void *game_options = read_pointer((const void *)GAME_OPTIONS_POINTER_ADDRESS, 0);
    int faction_index = game_options ? read_int(game_options, GAME_FACTION) : 0;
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
    void *const *vtable = read_pointer(tab, 0);
    SetAreaFunction set_area = (SetAreaFunction)vtable[SET_AREA_SLOT];
    set_area(tab, find_menu_x(TAB_X), find_menu_y(TAB_Y), TAB_WIDTH, TAB_HEIGHT);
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
        write_int(tab, WIDGET_HOVER_SOUND, HOVER_SOUND_INDEX);
        write_int(tab, WIDGET_CLICK_SOUND, CLICK_SOUND_INDEX);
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


// `build_mod_option_widget` builds the widget of the setting `name` for another options page. The
// widget is bound to the value cell of the setting, which Accept saves with the Mod page values.
void *build_mod_option_widget(const char *name) {
    int option_index = find_option_index(name);
    if (option_index < 0 || !option_cells)
        return NULL;
    void *widget = build_option_widget(option_index, get_label(&OPTIONS[option_index]));
    if (widget)
        fit_widget_area(widget);
    return widget;
}


// `start_options_page_parse` runs before the dialog parser reads the page `name`, and returns
// the page name to parse. The Reset button of the Mod page sends `RESET_COMMAND` as a page name:
// the value cells then take the defaults, and the Mod page is built again to show them. Only
// Accept saves them.
const char *start_options_page_parse(const char *name) {
    if (!name || _stricmp(name, RESET_COMMAND))
        return name;
    fill_cells(true);
    return MOD_PAGE_NAME;
}


// `finish_options_page_parse` runs after the dialog parser built the page `name` into `dialog`.
// It adds the Mod tab to the game options tabs, and the tab and the setting widgets to the Mod
// page.
void finish_options_page_parse(const char *name, void *dialog) {
    if (is_game_options_tab(name)) {
        add_mod_tab(dialog, false);
        return;
    }
    if (_stricmp(name, MOD_PAGE_NAME))
        return;

    // The page file gives the list its place, size and scroll bar; the mod fills it.
    add_mod_tab(dialog, true);
    void *list = find_page_list(dialog);
    if (list && option_cells) {
        fill_mod_list(list);
    } else {
        write_log("Mod options page: no list in dialogs/" MOD_PAGE_NAME ".txt");
    }
}


// `install_mod_options_hook` hooks the list update, which then scrolls the menu lists without
// selectable items by the mouse wheel.
void install_mod_options_hook(InstallHookFunction install_hook) {
    original_list_update = install_hook(LIST_UPDATE_ADDRESS, LIST_UPDATE_STOLEN_BYTES,
                                        (const void *)hook_list_update);
    if (!original_list_update)
        write_log("hook of the list update failed: the mouse wheel does not scroll the menu "
                  "lists");
}
