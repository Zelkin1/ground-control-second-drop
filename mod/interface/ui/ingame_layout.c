// This file places the in-game interface again after the interface scale changes during a
// mission. The game reads the layout size (renderer getters 0x4294b0 and 0x430140) again in
// each frame for drawing, but it places the widgets only once: in `IngameInterface::Init`
// (0x4a98b0), the minimap constructor (0x4c8890), `CL_Squad::SetupIGComponents` (0x4c64f0) and
// the button adders (0x4b5540, 0x4b5850, 0x4ae660). The functions below repeat those
// placements, with the formulas read from the disassembly. Places are in layout pixels, with y
// growing downward.
#include <stdbool.h>
#include <stdint.h>

#include "mod.h"
#include "game_object.h"

// Fields of the interface object. The camera is embedded; the other fields point to widgets.
// The chat box, the team info and the "next" button exist only in multiplayer, and are `NULL`
// otherwise.
#define INTERFACE_CAMERA 0x1c4
#define INTERFACE_SQUAD_LIST 0x1a4
#define INTERFACE_UPPER_CHARGE 0x8bc
#define INTERFACE_LOWER_CHARGE 0x8c0
#define INTERFACE_MINIMAP 0x8e0
#define INTERFACE_TASKBAR 0x8e4
#define INTERFACE_OPTIONS_BUTTON 0x8ec
#define INTERFACE_RESUME_BUTTON 0x8f0
#define INTERFACE_EXIT_BUTTON 0x8f4
#define INTERFACE_CONFIRM_BUTTON 0x8f8
#define INTERFACE_YES_BUTTON 0x8fc
#define INTERFACE_NO_BUTTON 0x900
#define INTERFACE_LARGE_MAP_BUTTON 0x904
#define INTERFACE_SMALL_MAP_BUTTON 0x908
#define INTERFACE_EXTRA_BUTTONS 0x92c
#define INTERFACE_FEEDBACK_TEXT 0x990
#define INTERFACE_TOOLTIP 0x998
#define INTERFACE_TEAM_INFO 0x99c
#define INTERFACE_CHAT_BOX 0x9a0
#define INTERFACE_COUNTDOWN 0x9a4
#define INTERFACE_NEXT_BUTTON 0x9a8

// The extra buttons (demo charges, deployed structures) are an array of `EXTRA_BUTTON_COUNT`
// widget pointers at `INTERFACE_EXTRA_BUTTONS`. Their places are a game table of `int` pairs,
// one per button: x from the layout right edge, then y.
#define EXTRA_BUTTON_COUNT 25
#define EXTRA_BUTTON_OFFSETS_ADDRESS 0x6e61e0

// The squad list holds the client squads (`CL_Squad`) of the player, in nodes of a squad
// pointer and a next-node pointer. Each client squad points to its icon widget.
#define SQUAD_NODE_SQUAD 0
#define SQUAD_NODE_NEXT 4
#define CLIENT_SQUAD_ICON 0x30

// Widget top-left corner, and widget vtable slots. `SetPosition` is thiscall with the point
// (x, y) on the stack (`ret 8`); `GetWidth` and `GetHeight` take no argument.
#define WIDGET_X 8
#define WIDGET_Y 0xc
#define SET_POSITION_SLOT 1
#define GET_WIDTH_SLOT 3
#define GET_HEIGHT_SLOT 4

// Game functions. The minimap stores a position for each of its states, the small and the
// large map.
#define SET_VIEWPORT_ADDRESS 0x436640           // camera: x, y, width, height as floats
#define MINIMAP_POSITION_ADDRESS 0x4c8ec0       // (x, y) of a state, at +0x30 + 8 * state
#define MINIMAP_WIDTH_ADDRESS 0x4c8ea0          // width of a state, from a game table
#define MINIMAP_HEIGHT_ADDRESS 0x4c8eb0         // height of a state, from a game table
#define BASE_SET_POSITION_ADDRESS 0x4cc850      // widget `SetPosition`; only stores x and y
#define PLACE_COUNTDOWN_ADDRESS 0x4b8b90        // thiscall: interface, byte `is_top`
#define MINIMAP_STATE 0x40                      // state: `SMALL_MINIMAP` or `LARGE_MINIMAP`
#define SMALL_MINIMAP 0
#define LARGE_MINIMAP 1

// Places and gaps from the game placements.
#define SMALL_MINIMAP_X 0x10
#define SMALL_MINIMAP_BOTTOM_GAP 0x90           // gap from small map top to layout bottom
#define LARGE_MINIMAP_WIDTH 0x160               // width that the large map is centered with
#define LARGE_MINIMAP_Y 0x10
#define OPTIONS_BUTTON_TOP_GAP 0x10             // gap below a quarter of the layout height
#define CHARGE_RIGHT_GAP 0x2a                   // gap from widget left edge to layout right edge
#define LOWER_CHARGE_BOTTOM_GAP 0x30            // gap from widget top to layout bottom
#define UPPER_CHARGE_BOTTOM_GAP 0x50            // gap from widget top to layout bottom
#define NEXT_BUTTON_GAP 8                       // gap to the layout top and right edges
#define COUNTDOWN_TOP_Y 8                       // y of the countdown at the top left corner
#define TEAM_INFO_WIDTH 0x150                   // width that the team info is centered with
#define TEAM_INFO_Y 0x8a
#define CHAT_BOX_Y 0

typedef void(THISCALL *SetPositionFunction)(void *widget, int x, int y);
typedef int(THISCALL *GetSizeFunction)(void *widget);
typedef void(THISCALL *SetViewportFunction)(void *camera, float x, float y, float width,
                                            float height);
typedef int *(THISCALL *MinimapPositionFunction)(void *minimap, int state);
typedef int(THISCALL *MinimapSizeFunction)(void *minimap, int state);
typedef void(THISCALL *PlaceCountdownFunction)(void *game_interface, int is_top);


// `get_method` returns the function in vtable `slot` of `widget`. The vtable pointer is the
// first widget field, and the vtable is an array of function pointers.
static void *get_method(const void *widget, int slot) {
    void *const *vtable = read_pointer(widget, 0);
    return vtable[slot];
}


// `set_position` calls the `SetPosition` method of `widget` with the top-left corner (`x`, `y`).
// Widgets that override it, such as the taskbar, apply their own placement.
static void set_position(void *widget, int x, int y) {
    ((SetPositionFunction)get_method(widget, SET_POSITION_SLOT))(widget, x, y);
}


// `get_width` returns the width of `widget`, from its `GetWidth` method.
static int get_width(void *widget) {
    return ((GetSizeFunction)get_method(widget, GET_WIDTH_SLOT))(widget);
}


// `get_height` returns the height of `widget`, from its `GetHeight` method.
static int get_height(void *widget) {
    return ((GetSizeFunction)get_method(widget, GET_HEIGHT_SLOT))(widget);
}


// `get_bottom` returns the y of the bottom edge of `widget`.
static int get_bottom(void *widget) {
    return read_int(widget, WIDGET_Y) + get_height(widget);
}


// `center_widget` places `widget` at `y`, centered in x on a layout `layout_width` wide, and
// skips a widget that does not exist (`NULL`). C `/` truncates toward zero like the game
// division (`cdq; sub; sar`), which gives the same pixel.
static void center_widget(void *widget, int layout_width, int y) {
    if (widget)
        set_position(widget, (layout_width - get_width(widget)) / 2, y);
}


// `place_camera` sets the camera viewport to the whole layout, as the camera constructor
// (0x4c07f0) does.
static void place_camera(void *game_interface, int width, int height) {
    void *camera = get_field_address(game_interface, INTERFACE_CAMERA);
    SetViewportFunction set_viewport = (SetViewportFunction)SET_VIEWPORT_ADDRESS;
    set_viewport(camera, 0, 0, (float)width, (float)height);
}


// `place_minimap` updates the small and large map positions that the minimap stores, moves it
// to the position of its current state, and places the two buttons that switch between the
// states.
static void place_minimap(void *game_interface, int width, int height) {
    void *minimap = read_pointer(game_interface, INTERFACE_MINIMAP);
    if (!minimap)
        return;
    MinimapPositionFunction get_minimap_position =
        (MinimapPositionFunction)MINIMAP_POSITION_ADDRESS;
    MinimapSizeFunction get_minimap_width = (MinimapSizeFunction)MINIMAP_WIDTH_ADDRESS;
    MinimapSizeFunction get_minimap_height = (MinimapSizeFunction)MINIMAP_HEIGHT_ADDRESS;

    // Each position is an (x, y) pair of `int` in the minimap. The small map lies at the bottom
    // left corner and the large map at the top, centered in x. The base `SetPosition` is called
    // directly. TODO: confirm what the minimap's own `SetPosition` would do in addition.
    int *small_position = get_minimap_position(minimap, SMALL_MINIMAP);
    int *large_position = get_minimap_position(minimap, LARGE_MINIMAP);
    small_position[0] = SMALL_MINIMAP_X;
    small_position[1] = height - SMALL_MINIMAP_BOTTOM_GAP;
    large_position[0] = (width - LARGE_MINIMAP_WIDTH) / 2;
    large_position[1] = LARGE_MINIMAP_Y;
    int *current_position = get_minimap_position(minimap, read_int(minimap, MINIMAP_STATE));
    SetPositionFunction set_base_position = (SetPositionFunction)BASE_SET_POSITION_ADDRESS;
    set_base_position(minimap, current_position[0], current_position[1]);

    // The large-map button touches the top right corner of the small map with its bottom left
    // corner, and the small-map button touches the bottom left corner of the large map with its
    // top right corner, as `IngameInterface::Init` places them.
    void *large_button = read_pointer(game_interface, INTERFACE_LARGE_MAP_BUTTON);
    if (large_button) {
        int x = small_position[0] + get_minimap_width(minimap, SMALL_MINIMAP);
        set_position(large_button, x, small_position[1] - get_height(large_button));
    }
    void *small_button = read_pointer(game_interface, INTERFACE_SMALL_MAP_BUTTON);
    if (small_button) {
        int y = large_position[1] + get_minimap_height(minimap, LARGE_MINIMAP);
        set_position(small_button, large_position[0] - get_width(small_button), y);
    }
}


// STALE: the function is now `place_escape_menu`.
// `place_combat_menu` places the buttons of the menu that Esc opens during a mission: a
// column centered in x that starts below a quarter of the layout height.
static void place_escape_menu(void *game_interface, int width, int height) {
    void *options_button = read_pointer(game_interface, INTERFACE_OPTIONS_BUTTON);
    void *resume_button = read_pointer(game_interface, INTERFACE_RESUME_BUTTON);
    void *exit_button = read_pointer(game_interface, INTERFACE_EXIT_BUTTON);
    void *confirm_button = read_pointer(game_interface, INTERFACE_CONFIRM_BUTTON);
    void *yes_button = read_pointer(game_interface, INTERFACE_YES_BUTTON);
    void *no_button = read_pointer(game_interface, INTERFACE_NO_BUTTON);
    bool has_column = options_button && resume_button && exit_button;
    bool has_confirmation = confirm_button && yes_button && no_button;
    if (!has_column || !has_confirmation)
        return;

    // Each button starts at the bottom of the one above it. The exit and confirmation buttons
    // share the row below the resume button, and the yes and no buttons form a centered pair
    // below the confirmation button, as in `IngameInterface::Init`.
    center_widget(options_button, width, height / 4 + OPTIONS_BUTTON_TOP_GAP);
    center_widget(resume_button, width, get_bottom(options_button));
    center_widget(exit_button, width, get_bottom(resume_button));
    center_widget(confirm_button, width, get_bottom(resume_button));
    int yes_x = (width - get_width(yes_button) - get_width(no_button)) / 2;
    set_position(yes_button, yes_x, get_bottom(confirm_button));
    set_position(no_button, read_int(yes_button, WIDGET_X) + get_width(yes_button),
                 read_int(yes_button, WIDGET_Y));
}


// `place_corner_widgets` places the widgets at the layout corners: the two charge widgets at
// the bottom right, the "next" button at the top right, and the countdown at the left.
static void place_corner_widgets(void *game_interface, int width, int height) {
    void *lower_charge = read_pointer(game_interface, INTERFACE_LOWER_CHARGE);
    void *upper_charge = read_pointer(game_interface, INTERFACE_UPPER_CHARGE);
    if (lower_charge)
        set_position(lower_charge, width - CHARGE_RIGHT_GAP, height - LOWER_CHARGE_BOTTOM_GAP);
    if (upper_charge)
        set_position(upper_charge, width - CHARGE_RIGHT_GAP, height - UPPER_CHARGE_BOTTOM_GAP);

    void *next_button = read_pointer(game_interface, INTERFACE_NEXT_BUTTON);
    if (next_button) {
        int x = width - NEXT_BUTTON_GAP - get_width(next_button);
        set_position(next_button, x, NEXT_BUTTON_GAP);
    }

    // The game places the countdown at the top or the bottom left corner, and the countdown y
    // tells which one. The game placement function computes the bottom y from the layout height.
    void *countdown = read_pointer(game_interface, INTERFACE_COUNTDOWN);
    if (countdown) {
        bool is_top = read_int(countdown, WIDGET_Y) == COUNTDOWN_TOP_Y;
        ((PlaceCountdownFunction)PLACE_COUNTDOWN_ADDRESS)(game_interface, is_top);
    }
}


// `place_centered_widgets` centers the feedback text, the tooltip, the chat box and the team
// info in x. The game centers the feedback text and the tooltip when it shows them (0x4b5ba0,
// 0x4b5c30); a text on screen during the change would keep the old center until then.
static void place_centered_widgets(void *game_interface, int width) {
    void *feedback_text = read_pointer(game_interface, INTERFACE_FEEDBACK_TEXT);
    void *tooltip = read_pointer(game_interface, INTERFACE_TOOLTIP);
    void *chat_box = read_pointer(game_interface, INTERFACE_CHAT_BOX);
    void *team_info = read_pointer(game_interface, INTERFACE_TEAM_INFO);
    if (feedback_text)
        center_widget(feedback_text, width, read_int(feedback_text, WIDGET_Y));
    if (tooltip)
        center_widget(tooltip, width, read_int(tooltip, WIDGET_Y));
    center_widget(chat_box, width, CHAT_BOX_Y);
    if (team_info)
        set_position(team_info, (width - TEAM_INFO_WIDTH) / 2, TEAM_INFO_Y);
}


// `place_extra_buttons` moves each extra button that exists to its place in the game table,
// with x measured from the layout right edge.
static void place_extra_buttons(void *game_interface, int width) {
    void *const *buttons = get_field_address(game_interface, INTERFACE_EXTRA_BUTTONS);
    const int *places = (const int *)EXTRA_BUTTON_OFFSETS_ADDRESS;
    for (int button_index = 0; button_index < EXTRA_BUTTON_COUNT; button_index++) {
        void *button = buttons[button_index];
        const int *place = &places[2 * button_index];
        if (button)
            set_position(button, width + place[0], place[1]);
    }
}


// `place_squad_icons` moves the icon of each client squad by `height_change` in y.
// `CL_Squad::SetupIGComponents` (0x4c64f0) places an icon at an x that does not depend on the
// layout, and at the layout height minus a constant that depends on the dropship type and slot.
static void place_squad_icons(void *game_interface, int height_change) {
    const void *node = read_pointer(game_interface, INTERFACE_SQUAD_LIST);
    while (node) {
        void *squad = read_pointer(node, SQUAD_NODE_SQUAD);
        void *icon = read_pointer(squad, CLIENT_SQUAD_ICON);
        if (icon)
            set_position(icon, read_int(icon, WIDGET_X), read_int(icon, WIDGET_Y) + height_change);
        node = read_pointer(node, SQUAD_NODE_NEXT);
    }
}


// `find_height_change` returns `height` minus the layout height that the widgets were placed
// for, or 0 without a lower charge widget.
static int find_height_change(const void *game_interface, int height) {
    // The lower charge widget top lies `LOWER_CHARGE_BOTTOM_GAP` above the bottom of that old
    // layout. A value stored by the mod would be lost when the core reloads during a mission.
    void *lower_charge = read_pointer(game_interface, INTERFACE_LOWER_CHARGE);
    if (!lower_charge)
        return 0;
    int old_height = read_int(lower_charge, WIDGET_Y) + LOWER_CHARGE_BOTTOM_GAP;
    return height - old_height;
}


// `relayout_ingame_interface` places the widgets and the camera viewport of `game_interface`
// again for a layout `width` by `height`, with the game placement formulas.
void relayout_ingame_interface(void *game_interface, int width, int height) {
    // The height change is read before `place_corner_widgets` moves the lower charge widget.
    int height_change = find_height_change(game_interface, height);

    place_camera(game_interface, width, height);
    place_minimap(game_interface, width, height);

    // The taskbar `SetPosition` override (0x4cc490) ignores the point and places the taskbar
    // children from the layout size. `IngameInterface::Init` passes the layout center.
    void *taskbar = read_pointer(game_interface, INTERFACE_TASKBAR);
    if (taskbar)
        set_position(taskbar, width / 2, height / 2);

    place_escape_menu(game_interface, width, height);
    place_corner_widgets(game_interface, width, height);
    place_centered_widgets(game_interface, width);
    place_extra_buttons(game_interface, width);
    place_squad_icons(game_interface, height_change);
    write_log("ui scale: in-game interface placed for %dx%d", width, height);
}
