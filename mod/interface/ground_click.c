// Click deselect: a left click on ground with no unit under the cursor deselects every squad, and
// moves no squad, even with the game option "leftclickmovement" on. A unit counts as under the
// cursor only when the cursor is on its body, not anywhere within the game's pick distance.
//
// Addresses are code and data addresses in gc.exe, and the other numbers below are byte offsets
// in game objects. Each `*_STOLEN_BYTES` count is the length of the whole instructions that the
// hook overwrites at its address.

#include <stdbool.h>
#include <stdint.h>

#include "mod.h"
#include "game_object.h"
#include "sim.h"

#define THISCALL __attribute__((thiscall))

// Handles the mouse over the 3D view.
#define VIEW_MOUSE_ADDRESS 0x4d09f0
#define VIEW_MOUSE_STOLEN_BYTES 7
#define VIEW_HANDLER_INTERFACE 4              // game interface of the view handler

// Game interface fields: the entity under the cursor, and the state of the selection box.
#define INTERFACE_CURSOR_ENTITY 0x9e4         // 16-bit entity id, `NO_ENTITY` for none
#define INTERFACE_IS_BOX_OPEN 0x10d04
#define INTERFACE_IS_SELECT_BOX 0x10d05
#define INTERFACE_IS_BOX_DRAGGED 0x10d10

// Client entity table: an array of `CLIENT_ENTITY_COUNT` entity pointers, indexed by entity id.
#define CLIENT_ENTITY_TABLE_ADDRESS 0x6e6320
#define CLIENT_ENTITY_COUNT 600
#define NO_ENTITY 600                         // first id past the table
#define ENTITY_SHOWN_POSITION 0x44            // x, y, z floats of the shown world position
#define ENTITY_TYPE 4
#define ENTITY_TYPE_RADIUS 0x88               // body radius in meters

// Picks the entity nearest to the cursor within a radius, as the entity under the cursor.
#define PICK_NEAREST_ADDRESS 0x4af660
#define PICK_NEAREST_STOLEN_BYTES 7
#define SET_CURSOR_ENTITY_ADDRESS 0x4af810
#define CURSOR_POINT_ADDRESS 0x6e7748         // x, y, z floats of the world point under the cursor
#define PICK_MARGIN_METERS 1.0f               // distance past the body radius that still picks
#define POSITION_AXIS_COUNT 3

// Game option "leftclickmovement": nonzero makes a left click on the ground move the selection.
#define LEFT_CLICK_MOVEMENT_ADDRESS 0x67773c

// Functions that report a button release, and the function that selects or deselects squads.
#define SELECT_BUTTON_RELEASED_ADDRESS 0x4c2b20
#define ORDER_BUTTON_RELEASED_ADDRESS 0x4c2b80
#define SELECT_SQUADS_ADDRESS 0x4aee70
#define ALL_SQUADS (-1)                       // squad number that stands for every squad

typedef void(THISCALL *ViewMouseFunction)(void *view_handler, void *order);
typedef int (*ButtonTestFunction)(void);
typedef void(THISCALL *SelectSquadsFunction)(void *game_interface, int squad_number,
                                             int is_selected);
typedef void(THISCALL *PickNearestFunction)(void *game_interface, float radius);
typedef void(THISCALL *SetCursorEntityFunction)(void *game_interface, unsigned entity_id);

static ViewMouseFunction original_view_mouse;
static PickNearestFunction original_pick_nearest;

// Set while the game's view mouse handler runs for a click on empty ground.
static bool is_ground_click_running;

// "leftclickmovement" value that the game option had before the click turned it off.
static int saved_left_click_movement;


// `get_left_click_movement` returns the address of the game option "leftclickmovement".
static int *get_left_click_movement(void) {
    return (int *)LEFT_CLICK_MOVEMENT_ADDRESS;
}


// `get_cursor_entity` returns the entity under the cursor, or NULL when there is none.
static const void *get_cursor_entity(const void *game_interface) {
    int id = read_u16(game_interface, INTERFACE_CURSOR_ENTITY);
    if (id >= CLIENT_ENTITY_COUNT)
        return NULL;
    const void *const *table = (const void *const *)CLIENT_ENTITY_TABLE_ADDRESS;
    return table[id];
}


// `has_cursor_entity` returns whether an entity is under the cursor.
static bool has_cursor_entity(const void *game_interface) {
    return get_cursor_entity(game_interface) != NULL;
}


// `is_cursor_on_body` returns whether the world point under the cursor lies within the entity's
// body radius, plus `PICK_MARGIN_METERS`, of its shown position.
static bool is_cursor_on_body(const void *entity) {
    const void *cursor = (const void *)CURSOR_POINT_ADDRESS;
    float distance_squared = 0;
    for (int axis_index = 0; axis_index < POSITION_AXIS_COUNT; axis_index++) {
        int axis_offset = axis_index * (int)sizeof(float);
        float entity_coordinate = read_float(entity, ENTITY_SHOWN_POSITION + axis_offset);
        float difference = read_float(cursor, axis_offset) - entity_coordinate;
        distance_squared += difference * difference;
    }
    const void *entity_type = read_pointer(entity, ENTITY_TYPE);
    float pick_distance = read_float(entity_type, ENTITY_TYPE_RADIUS) + PICK_MARGIN_METERS;
    return distance_squared <= pick_distance * pick_distance;
}


// `is_button_released` returns whether the select or the order mouse button was just released.
static bool is_button_released(void) {
    ButtonTestFunction is_select_released = (ButtonTestFunction)SELECT_BUTTON_RELEASED_ADDRESS;
    ButtonTestFunction is_order_released = (ButtonTestFunction)ORDER_BUTTON_RELEASED_ADDRESS;
    return is_select_released() || is_order_released();
}


// `is_ground_click` returns whether a button release ends a click on empty ground: a selection
// box that opened but was not dragged, with no entity under the cursor.
static bool is_ground_click(const void *game_interface) {
    bool is_open = read_byte(game_interface, INTERFACE_IS_BOX_OPEN);
    bool is_select_box = read_byte(game_interface, INTERFACE_IS_SELECT_BOX);
    bool is_dragged = read_byte(game_interface, INTERFACE_IS_BOX_DRAGGED);
    bool is_click = is_open && is_select_box && !is_dragged;
    return is_click && is_button_released() && !has_cursor_entity(game_interface);
}


// `prepare_ground_click` turns the game option "leftclickmovement" off for a click on empty
// ground, which keeps the game handler from moving the selection there. It returns whether the
// mouse event is such a click.
static bool prepare_ground_click(void *view_handler) {
    const void *game_interface = read_pointer(view_handler, VIEW_HANDLER_INTERFACE);
    if (!is_ground_click(game_interface))
        return false;

    int *option = get_left_click_movement();
    saved_left_click_movement = *option;
    *option = 0;
    return true;
}


// `finish_ground_click` restores the game option, then deselects every squad when the game
// handler closed the selection box without finding an entity under the cursor.
static void finish_ground_click(void *view_handler) {
    *get_left_click_movement() = saved_left_click_movement;

    // The handler leaves the box open when another branch took the click, such as the branch for
    // a held order key. An entity under the cursor now is one that `hook_pick_nearest()` kept.
    void *game_interface = read_pointer(view_handler, VIEW_HANDLER_INTERFACE);
    bool is_open = read_byte(game_interface, INTERFACE_IS_BOX_OPEN);
    if (is_open || has_cursor_entity(game_interface))
        return;
    SelectSquadsFunction select_squads = (SelectSquadsFunction)SELECT_SQUADS_ADDRESS;
    select_squads(game_interface, ALL_SQUADS, false);
    write_log("left click on empty ground: squads deselected");
}


// `hook_view_mouse` runs the game's view mouse handler, wrapped in the click deselect steps when
// the event is a click on empty ground.
static void THISCALL hook_view_mouse(void *view_handler, void *order) {
    bool is_click = prepare_ground_click(view_handler);
    is_ground_click_running = is_click;
    original_view_mouse(view_handler, order);
    is_ground_click_running = false;
    if (is_click)
        finish_ground_click(view_handler);
}


// `hook_pick_nearest` drops the entity that the game picked near the cursor during a click on
// empty ground, unless the cursor is on its body. Otherwise, a click within the game's pick radius
// of an entity would select it instead of deselecting every squad.
static void THISCALL hook_pick_nearest(void *game_interface, float radius) {
    original_pick_nearest(game_interface, radius);
    if (!is_ground_click_running)
        return;
    const void *entity = get_cursor_entity(game_interface);
    if (!entity || is_cursor_on_body(entity))
        return;
    SetCursorEntityFunction set_cursor_entity = (SetCursorEntityFunction)SET_CURSOR_ENTITY_ADDRESS;
    set_cursor_entity(game_interface, NO_ENTITY);
}


// `install_ground_click_hook` installs both hooks when the `clickdeselect` switch is on. The pick
// hook acts only during the clicks that the view mouse hook marks.
void install_ground_click_hook(InstallHookFunction install_hook) {
    if (!is_click_deselect_on)
        return;
    original_view_mouse = install_hook(VIEW_MOUSE_ADDRESS, VIEW_MOUSE_STOLEN_BYTES,
                                       (const void *)hook_view_mouse);
    if (!original_view_mouse)
        write_log("hook of the view mouse handler failed: left clicks keep the game behavior");
    original_pick_nearest = install_hook(PICK_NEAREST_ADDRESS, PICK_NEAREST_STOLEN_BYTES,
                                         (const void *)hook_pick_nearest);
    if (!original_pick_nearest)
        write_log("hook of the near-entity search failed: a click within 30 m selects a unit");
}
