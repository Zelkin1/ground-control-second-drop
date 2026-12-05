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
#include "interface.h"
#include "game_object.h"
#include "gc_entities.h"
#include "gc_input.h"
#include "gc_interface.h"
#include "gc_sessions.h"

// The view mouse handler (`VIEW_MOUSE_ADDRESS`) handles the mouse over the 3D view.
#define VIEW_HANDLER_INTERFACE 4        // game interface of the view handler

// Game interface fields: the state of the selection box.
#define INTERFACE_IS_BOX_OPEN 0x10d04
#define INTERFACE_IS_SELECT_BOX 0x10d05
#define INTERFACE_IS_BOX_DRAGGED 0x10d10

// The game pick (`PICK_NEAREST_ADDRESS`) makes the entity nearest to the cursor within a radius
// the entity under the cursor.
#define PICK_MARGIN_METERS 1.0f        // distance past the body radius that still picks
#define POSITION_AXIS_COUNT 3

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


// `get_left_click_movement` returns the address of the game option "leftclickmovement". While it
// is nonzero, a left click on the ground moves the selection.
static int *get_left_click_movement(void) {
    return (int *)LEFT_CLICK_MOVEMENT_ADDRESS;
}


// `get_cursor_entity` returns the entity under the cursor, or NULL when there is none.
static const void *get_cursor_entity(const void *game_interface) {
    int id = gc_read_u16(game_interface, INTERFACE_CURSOR_ENTITY);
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
        float entity_coordinate =
            gc_read_float(entity, CLIENT_ENTITY_SHOWN_POSITION + axis_offset);
        float difference = gc_read_float(cursor, axis_offset) - entity_coordinate;
        distance_squared += difference * difference;
    }
    const void *entity_type = gc_read_pointer(entity, CLIENT_ENTITY_TYPE);
    float pick_distance = gc_read_float(entity_type, TYPE_RADIUS) + PICK_MARGIN_METERS;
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
    bool is_open = gc_read_byte(game_interface, INTERFACE_IS_BOX_OPEN);
    bool is_select_box = gc_read_byte(game_interface, INTERFACE_IS_SELECT_BOX);
    bool is_dragged = gc_read_byte(game_interface, INTERFACE_IS_BOX_DRAGGED);
    bool is_click = is_open && is_select_box && !is_dragged;
    return is_click && is_button_released() && !has_cursor_entity(game_interface);
}


// `prepare_ground_click` turns the game option "leftclickmovement" off for a click on empty
// ground. The game handler then does not move the selection there. It returns whether the
// mouse event is such a click.
static bool prepare_ground_click(void *view_handler) {
    const void *game_interface = gc_read_pointer(view_handler, VIEW_HANDLER_INTERFACE);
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
    void *game_interface = gc_read_pointer(view_handler, VIEW_HANDLER_INTERFACE);
    bool is_open = gc_read_byte(game_interface, INTERFACE_IS_BOX_OPEN);
    if (is_open || has_cursor_entity(game_interface))
        return;
    SelectSquadsFunction select_squads = (SelectSquadsFunction)SELECT_SQUADS_ADDRESS;
    select_squads(game_interface, ALL_SQUADS, false);
    mod_write_log("ground_click: left click on empty ground: squads deselected");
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


// `ground_click_install_hook` installs both hooks. The pick hook acts only during the clicks
// that the view mouse hook marks.
void ground_click_install_hook(InstallHookFunction install_hook) {
    original_view_mouse =
        install_hook(VIEW_MOUSE_ADDRESS, VIEW_MOUSE_STOLEN_BYTES, (const void *)hook_view_mouse);
    if (!original_view_mouse)
        mod_write_log("ground_click: hook of the view mouse handler failed: left clicks keep the "
                      "game behavior");
    original_pick_nearest = install_hook(PICK_NEAREST_ADDRESS, PICK_NEAREST_STOLEN_BYTES,
                                         (const void *)hook_pick_nearest);
    if (!original_pick_nearest)
        mod_write_log("ground_click: hook of the near-entity search failed: a click within 30 m "
                      "selects a unit");
}
