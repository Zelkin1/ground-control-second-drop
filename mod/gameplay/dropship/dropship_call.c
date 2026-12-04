// This file handles the player side of the dropship call. When no dropship carries squads and
// the mission has calls left, the mod shows a dropship button as the call button. A mission
// allows one call for every two dropship buttons, rounded up. After a click on the call button,
// the player picks a landing point on the ground, and the mod checks the point, creates a server
// dropship there, and blocks the ground under it in the pathfinding map. With squads selected,
// the cursor over a called dropship shows the range within which it heals and reinforces them,
// and the guard cursor of the guard order that dropship_guard.c gives on a right click. The
// cursor hook here also draws the force-fire range rings of force_fire_ring.c, and
// ground_ring.c builds and draws all these rings.
//
// Addresses are locations in the game executable, and offsets are byte positions inside game
// objects. A `*_STOLEN_BYTES` value is the length of the whole instructions that a hook
// overwrites at the start of the hooked function.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <windows.h>

#include "mod.h"
#include "game_entity.h"
#include "sim.h"
#include "dropship.h"
#include "../../graphics/fog/fog_of_war.h"

// Game function that updates the interface widgets each frame.
#define WIDGET_UPDATE_ADDRESS 0x4b1f10
#define WIDGET_UPDATE_STOLEN_BYTES 7

// Input and event handlers of the normal interface mode, and its keyboard handler. A mode
// handler returns the next mode.
#define NORMAL_MODE_INPUT_ADDRESS 0x4d04b0
#define NORMAL_MODE_INPUT_STOLEN_BYTES 6
#define NORMAL_MODE_KEYS_ADDRESS 0x4d04d0
#define NORMAL_MODE_EVENTS_ADDRESS 0x4d0f70
#define NORMAL_MODE_EVENTS_STOLEN_BYTES 7
// Offsets in an interface mode object: its game interface and its mode type.
#define MODE_INTERFACE 4
#define MODE_TYPE 8
#define MODE_TYPE_NORMAL 2
// Next modes returned by a mode handler: keep the current mode, or enter the mode that places
// the squads of a dropship.
#define MODE_STAYS 7
#define MODE_DROP 3

// Game function that updates the mouse cursor once per frame, and the cursor shape at offset
// `CURSOR_SHAPE`. Over the 3D view, it gives the ground shape only at a point inside the map
// square whose cell does not block the terrain class argument; elsewhere, the invalid shape.
#define CURSOR_UPDATE_ADDRESS 0x4c2690
#define CURSOR_UPDATE_STOLEN_BYTES 7
#define CURSOR_SHAPE 0
#define CURSOR_SHAPE_INVALID 1
#define CURSOR_SHAPE_GROUND 2
#define CURSOR_SHAPE_GUARD 12          // the game's guard cursor, `mouseguard`
// Terrain class of aircraft, which the game passes to the cursor update when no squad is
// selected. The mod passes it while the player picks a landing point; with the class of the
// selected squads, the cursor would show invalid on ground where they cannot drive, although
// a dropship could land there.
#define NO_SELECTION_TERRAIN_CLASS AIRCRAFT_TERRAIN_CLASS

// Ground ring textures from the game: the rings around a landing point that is free or taken,
// and the yellow range rings around a called dropship (the game's allied marker).
#define FREE_SPOT_TEXTURE "gfx/ingameinterface/colorsandmarkers/sp_dotted_marker_owned.tga"
#define TAKEN_SPOT_TEXTURE "gfx/ingameinterface/colorsandmarkers/sp_dotted_marker_enemy.tga"
#define RANGE_RING_TEXTURE "gfx/ingameinterface/colorsandmarkers/sp_dotted_marker_allied.tga"

// Offsets in the game interface object. `INTERFACE_DROPSHIP_BUTTONS` points to an array of
// dropship button pointers, and `INTERFACE_EVENT_COUNT` counts the pending interface events.
#define INTERFACE_INPUT 4
#define INTERFACE_DROPSHIP_BUTTONS 0x8c4
#define INTERFACE_DROPSHIP_BUTTON_COUNT 0x8d0
#define INTERFACE_CLICKED_DROPSHIP_BUTTON 0x8d4
#define INTERFACE_EVENT_COUNT 0x9f4
// Offset of the terrain class byte in a client squad; dropship.h holds the client squad list
// and the offset of the selected flag. A game function (0x4b0870) reads both fields the same way.
#define CLIENT_SQUAD_TERRAIN_CLASS 4
// Game function that selects or deselects a squad by number, or all squads.
#define SELECT_SQUADS_ADDRESS 0x4aee70
#define ALL_SQUADS (-1)
// The minimap stores the map square: its left and bottom edges and its side length in meters.
#define INTERFACE_MINIMAP 0x8e0
#define MINIMAP_MAP_LEFT 0x24
#define MINIMAP_MAP_BOTTOM 0x28
#define MINIMAP_MAP_SIDE 0x2c
// Announcement queue, and the announcement that a dropship enters the atmosphere.
#define INTERFACE_ANNOUNCEMENTS 0x10c8c
#define ADD_ANNOUNCEMENT_ADDRESS 0x4c2f50
#define ANNOUNCEMENT_ENTERING_ATMOSPHERE 1
// Offset of the faction in the player object; dropship.h holds the offset of the team.
#define PLAYER_FACTION 8

// Offsets in a dropship button widget. `BUTTON_SQUAD_ICONS` is a linked list of icons for the
// squads in the dropship, and an icon state of `SQUAD_ICON_ABOARD` marks a squad still aboard.
#define BUTTON_IS_SHOWN 0x21
#define BUTTON_IS_ACTIVE 0x24
#define BUTTON_SQUAD_ICONS 0x7c
#define SQUAD_ICON_STATE 0x59
#define SQUAD_ICON_ABOARD 0xff
#define BUTTON_SQUAD_PANEL 0x78
// Widget box in interface coordinates, before scaling to the screen.
#define WIDGET_LEFT 8
#define WIDGET_TOP 0xc
#define WIDGET_WIDTH 0x10
#define WIDGET_HEIGHT 0x14

// Input functions that tell whether the select or order mouse button was released, and the
// global ground point under the cursor, a game position.
#define SELECT_BUTTON_RELEASED_ADDRESS 0x4c2b20
#define ORDER_BUTTON_RELEASED_ADDRESS 0x4c2b80
#define CURSOR_POINT_ADDRESS 0x6e7748

// Game function that moves a point to the nearest spot where a dropship can land. A point
// counts as free when the search moves it by at most `LANDING_MOVE_TOLERANCE_METERS`.
#define LANDING_SEARCH_ADDRESS 0x50cca0
#define LANDING_MOVE_TOLERANCE_METERS 0.01f

// Game collision object constructor.
#define COLLISION_OBJECT_CONSTRUCT_ADDRESS 0x4efb60
#define COLLISION_OBJECT_CONSTRUCT_STOLEN_BYTES 7

// The flatness check samples the ground every 5 m inside the dropship disc, and refuses the
// point when the heights differ by more than 3 m (chosen). TODO: confirm how the sample step
// was chosen.
#define FLAT_SAMPLE_STEP_METERS 5.0f
#define FLAT_HEIGHT_RANGE_METERS 3.0f

// Server dropship size in bytes. Its constructor, and the function that adds it to the special
// object container, are in dropship.h.
#define SERVER_DROPSHIP_SIZE 0x34

// Buffer sizes for the text of a landing problem and for the badge count.
#define PROBLEM_TEXT_SIZE 96
#define COUNT_TEXT_SIZE 12

// Game function types. Parameters named `argument_*`, `flag_*`, or `size_*` have unknown
// meanings, and the mod passes them through or sets them to fixed values.
typedef void(THISCALL *WidgetUpdateFunction)(void *game_interface);
typedef int(THISCALL *ModeHandlerFunction)(void *mode, void *order);
typedef void(THISCALL *CursorUpdateFunction)(void *cursor, uint32_t argument_1,
                                             uint32_t terrain_class, uint32_t argument_3,
                                             const void *minimap, uint32_t is_on_interface,
                                             const void *mode, uint32_t argument_7);
typedef unsigned(THISCALL *AddAnnouncementFunction)(void *queue, unsigned announcement);
typedef void(THISCALL *SelectSquadsFunction)(void *game_interface, int squad_number,
                                             int is_selected);
typedef void *(THISCALL *CollisionObjectConstructFunction)(void *object, float x, float height,
                                                           float y, float radius, float size_1,
                                                           float size_2, uint32_t flag_1,
                                                           uint32_t flag_2, uint32_t flag_3,
                                                           uint32_t value_object);
typedef int(THISCALL *ButtonTestFunction)(void *input);
typedef bool (*LandingSearchFunction)(float *point);

static WidgetUpdateFunction original_widget_update;
static ModeHandlerFunction original_normal_mode_input;
static ModeHandlerFunction original_normal_mode_events;
static CursorUpdateFunction original_cursor_update;
static CollisionObjectConstructFunction original_collision_object_construct;
// True while the mod runs game code that builds the collision object of a called dropship;
// `hook_collision_object_construct` then scales its radius down.
static bool is_call_placing;
// The log notes only the first time a hidden button becomes the call button.
static bool has_logged_shown_button;
// Set by the widget update when it shows the call button, and cleared by the next overlay
// frame, which draws the badge inside `call_button_box` (in interface coordinates).
static bool is_call_button_shown;
static InterfaceBox call_button_box;
// Ring textures, loaded on first use. The landing ring textures are loaded again for each new
// landing point choice, and the range ring texture at each hover start over a called dropship.
static void *free_spot_texture;
static void *range_ring_texture;
static void *taken_spot_texture;
// Calls made since the last map load, which includes loading a saved game, and the calls left,
// which the widget update computes each frame and the badge shows.
static int used_call_count;
static int remaining_call_count;
// Mod config, whose `dropship_reinforce` setting `is_dropship_call_on` reads at each call.
static const ModConfig *call_config;
// True when the order builder hook of dropship_guard.c is installed.
// A right click on a called dropship then gives the guard order, and the cursor shows it.
static bool is_guard_click_on;
// True if the last range ring update found the cursor over a called dropship.
static bool was_hovering_dropship;


// `is_dropship_call_on` reads the setting at each call. A change in the options then reaches the
// installed hooks at the next map load, without a game restart.
bool is_dropship_call_on(void) {
    return call_config && call_config->is_dropship_reinforce_on;
}


// `is_mod_active` tells whether a mission runs and the mod is turned on.
static bool is_mod_active(void) {
    bool is_on;
    bool is_mission = is_mission_running(&is_on);
    return is_mission && is_on;
}


// `get_dropship_button` returns the dropship button widget at `button_index`.
static void *get_dropship_button(const void *game_interface, int button_index) {
    void *const *buttons = get_field_address(game_interface, INTERFACE_DROPSHIP_BUTTONS);
    return buttons[button_index];
}


// `has_squads_aboard` tells whether the dropship of `button` still carries a squad.
static bool has_squads_aboard(const void *button) {
    const void *node = read_pointer(button, BUTTON_SQUAD_ICONS);
    while (node) {
        const void *squad_icon = read_pointer(node, NODE_OBJECT);
        if (read_byte(squad_icon, SQUAD_ICON_STATE) == SQUAD_ICON_ABOARD)
            return true;
        node = read_pointer(node, NODE_NEXT);
    }
    return false;
}


// `note_call_button_box` records the box of the call button, where the next overlay frame
// draws its badge.
static void note_call_button_box(const void *button) {
    int left = read_int(button, WIDGET_LEFT);
    int top = read_int(button, WIDGET_TOP);
    call_button_box = (InterfaceBox){
        .left = left,
        .top = top,
        .right = left + read_int(button, WIDGET_WIDTH),
        .bottom = top + read_int(button, WIDGET_HEIGHT),
    };
    is_call_button_shown = true;
}


// `has_dropship_with_squads` tells whether any dropship still carries a squad.
static bool has_dropship_with_squads(const void *game_interface) {
    int button_count = read_byte(game_interface, INTERFACE_DROPSHIP_BUTTON_COUNT);
    for (int button_index = 0; button_index < button_count; button_index++) {
        if (has_squads_aboard(get_dropship_button(game_interface, button_index)))
            return true;
    }
    return false;
}


// `count_remaining_calls` returns the calls left in the mission: one call for every two
// dropship buttons, rounded up, minus the calls made since the last map load.
static int count_remaining_calls(const void *game_interface) {
    int dropship_count = read_byte(game_interface, INTERFACE_DROPSHIP_BUTTON_COUNT);
    int mission_call_count = (dropship_count + 1) / 2;
    return mission_call_count - used_call_count;
}


// `show_call_button` turns the first dropship button into the call button when no dropship
// carries squads and calls remain, even if the game had hidden that button. Returns true if it
// was hidden.
static bool show_call_button(void *game_interface) {
    // Without calls left, the button stays as the game left it. The game button update
    // (0x4ce7b0) hides the button of an empty dropship each frame.
    remaining_call_count = count_remaining_calls(game_interface);
    if (remaining_call_count <= 0 || has_dropship_with_squads(game_interface))
        return false;
    bool was_hidden = false;
    bool is_call_button_found = false;
    int button_count = read_byte(game_interface, INTERFACE_DROPSHIP_BUTTON_COUNT);
    for (int button_index = 0; button_index < button_count; button_index++) {
        void *button = get_dropship_button(game_interface, button_index);

        // Hide the squad panel of every button; it would show the squads that the dropship
        // carried at the start of the mission.
        void *squad_panel = read_pointer(button, BUTTON_SQUAD_PANEL);
        write_byte(squad_panel, BUTTON_IS_SHOWN, 0);
        if (is_call_button_found)
            continue;

        // Show only the first button; the others keep the state the game gave them.
        is_call_button_found = true;
        was_hidden = !read_byte(button, BUTTON_IS_SHOWN);
        write_byte(button, BUTTON_IS_SHOWN, 1);
        note_call_button_box(button);
    }
    return was_hidden;
}


// `hook_widget_update` runs after the game updates the interface widgets, and shows the call
// button while the mod is active and `dropship_reinforce` is on.
static void THISCALL hook_widget_update(void *game_interface) {
    original_widget_update(game_interface);
    if (!is_mod_active() || !is_dropship_call_on())
        return;
    bool was_hidden = show_call_button(game_interface);
    if (was_hidden && !has_logged_shown_button) {
        write_log("dropship call: hidden dropship button shown as the call button");
        has_logged_shown_button = true;
    }
}


// `find_active_dropship_button` returns the active dropship button, or null if there is none.
// The mod marks the call button active while the player picks a landing point.
static void *find_active_dropship_button(const void *game_interface) {
    int button_count = read_byte(game_interface, INTERFACE_DROPSHIP_BUTTON_COUNT);
    for (int button_index = 0; button_index < button_count; button_index++) {
        void *button = get_dropship_button(game_interface, button_index);
        if (read_byte(button, BUTTON_IS_ACTIVE))
            return button;
    }
    return NULL;
}


// `clear_active_dropship_buttons` makes all dropship buttons inactive, which ends the choice
// of a landing point.
static void clear_active_dropship_buttons(void *game_interface) {
    int button_count = read_byte(game_interface, INTERFACE_DROPSHIP_BUTTON_COUNT);
    for (int button_index = 0; button_index < button_count; button_index++) {
        void *button = get_dropship_button(game_interface, button_index);
        write_byte(button, BUTTON_IS_ACTIVE, 0);
    }
}


// `is_button_released` calls the game input test at `test_address`, which tells whether a
// mouse button was released.
static bool is_button_released(void *game_interface, uintptr_t test_address) {
    ButtonTestFunction is_released = (ButtonTestFunction)test_address;
    return is_released(get_field_address(game_interface, INTERFACE_INPUT));
}


// `is_view_click` tells whether the select button was released over the game view. Like the
// game view mouse handler, it ignores the mouse while widget events are pending in this frame,
// as when the cursor is on the interface (inferred from the game code).
static bool is_view_click(void *game_interface) {
    bool has_event = read_int(game_interface, INTERFACE_EVENT_COUNT) != 0;
    return !has_event && is_button_released(game_interface, SELECT_BUTTON_RELEASED_ADDRESS);
}


// `measure_height_range` returns the difference between the highest and lowest ground inside
// the disc that a called dropship would occupy at (`x`, `y`).
static float measure_height_range(float x, float y) {
    GroundHeightFunction get_ground_height = (GroundHeightFunction)GROUND_HEIGHT_ADDRESS;
    float radius = CALLED_DROPSHIP_OBSTACLE_METERS;
    float lowest = get_ground_height(x, y);
    float highest = lowest;

    // Sample a square grid around the center, and skip the points outside the disc.
    for (float dy = -radius; dy <= radius; dy += FLAT_SAMPLE_STEP_METERS) {
        for (float dx = -radius; dx <= radius; dx += FLAT_SAMPLE_STEP_METERS) {
            if (length_squared(v2(dx, dy)) > radius * radius)
                continue;
            float height = get_ground_height(x + dx, y + dy);
            lowest = height < lowest ? height : lowest;
            highest = height > highest ? height : highest;
        }
    }
    return highest - lowest;
}


// `has_landing_room` asks the game landing search whether a called dropship fits at (`x`, `y`).
// The search moves a blocked point to a free spot; the point counts as free only when the
// search leaves it in place.
static bool has_landing_room(float x, float y) {
    LandingSearchFunction find_landing_spot = (LandingSearchFunction)LANDING_SEARCH_ADDRESS;
    float spot[2] = {x, y};

    // The search builds a test collision object; without `is_call_placing`, it would use the
    // full radius of a game dropship.
    is_call_placing = true;
    bool is_found = find_landing_spot(spot);
    is_call_placing = false;
    if (!is_found)
        return false;

    V2 move = v2(spot[0] - x, spot[1] - y);
    float tolerance_squared = LANDING_MOVE_TOLERANCE_METERS * LANDING_MOVE_TOLERANCE_METERS;
    return length_squared(move) <= tolerance_squared;
}


// `create_server_dropship` creates a called dropship for the local player at (`x`, `y`) and
// adds it to the server special objects, where the game takes it over.
static void create_server_dropship(const void *game_interface, float x, float y) {
    const void *player = read_pointer(game_interface, INTERFACE_PLAYER);
    int faction = read_int(player, PLAYER_FACTION);
    int team = (int8_t)read_byte(player, PLAYER_TEAM);

    // The name marks the dropship as called. The height is 0, since the constructor takes the
    // height from the ground. While `is_call_placing` is set, the dropship collision object
    // gets the smaller radius of a called dropship.
    GameString name;
    make_game_string(&name, CALLED_DROPSHIP_NAME);
    void *dropship = ((GameNewFunction)GAME_NEW_ADDRESS)(SERVER_DROPSHIP_SIZE);
    float position[3] = {x, 0, y};
    ServerDropshipConstructFunction construct =
        (ServerDropshipConstructFunction)SERVER_DROPSHIP_CONSTRUCT_ADDRESS;
    is_call_placing = true;
    construct(dropship, position, 0, faction, team, &name, 0, 0);
    is_call_placing = false;
    free_game_string(&name);

    // The container owns the dropship from here on.
    AddSpecialObjectFunction add = (AddSpecialObjectFunction)ADD_SPECIAL_OBJECT_ADDRESS;
    int id = add((void *)SPECIAL_OBJECT_CONTAINER_ADDRESS, dropship);
    write_log("dropship call: dropship %d lands at (%.1f, %.1f), faction %d, team %d", id, x, y,
              faction, team);
}


// `announce_dropship` plays the announcement that a dropship enters the atmosphere.
static void announce_dropship(const void *game_interface) {
    void *queue = read_pointer(game_interface, INTERFACE_ANNOUNCEMENTS);
    AddAnnouncementFunction add_announcement = (AddAnnouncementFunction)ADD_ANNOUNCEMENT_ADDRESS;
    add_announcement(queue, ANNOUNCEMENT_ENTERING_ATMOSPHERE);
}


// `get_cursor_ground_point` returns the map point under the cursor. Its coordinates are
// negative when no ground lies under the cursor.
static V2 get_cursor_ground_point(void) {
    const float *point = (const float *)CURSOR_POINT_ADDRESS;
    return v2(point[0], point[2]);
}


// `is_disc_on_map` tells whether the disc of `radius` around `point` lies fully inside the
// square map.
static bool is_disc_on_map(const void *game_interface, V2 point, float radius) {
    const void *minimap = read_pointer(game_interface, INTERFACE_MINIMAP);
    float left = read_float(minimap, MINIMAP_MAP_LEFT);
    float bottom = read_float(minimap, MINIMAP_MAP_BOTTOM);
    float side = read_float(minimap, MINIMAP_MAP_SIDE);
    bool is_x_inside = point.x - radius >= left && point.x + radius <= left + side;
    bool is_y_inside = point.y - radius >= bottom && point.y + radius <= bottom + side;
    return is_x_inside && is_y_inside;
}


// `find_landing_problem` checks whether a called dropship can land at `point`. It returns a
// description of the first problem found, or null if the point is fine. The text may sit in a
// static buffer, which the next call overwrites.
static const char *find_landing_problem(const void *game_interface, V2 point) {
    static char problem[PROBLEM_TEXT_SIZE];
    // Only the game that runs the server can create a server dropship.
    if (!read_pointer((const void *)SERVER_POINTER_ADDRESS, 0))
        return "no server in this game, so no dropship can be called";
    if (point.x < 0 || point.y < 0)
        return "no ground under the cursor";
    // With the `dropship_call_explored` setting on, a ship cannot land on ground that the fog of
    // war still hides. Explored ground that no unit sees in the current frame stays allowed.
    if (call_config->is_dropship_call_explored_on && !is_ground_explored(point.x, point.y)) {
        snprintf(problem, sizeof problem, "unexplored ground at (%.1f, %.1f)", point.x, point.y);
        return problem;
    }

    // The cheap map boundary test runs first, and the game landing search last.
    if (!is_disc_on_map(game_interface, point, CALLED_DROPSHIP_OBSTACLE_METERS)) {
        snprintf(problem, sizeof problem,
                 "a ship at (%.1f, %.1f) would reach past the map boundary", point.x, point.y);
        return problem;
    }
    float height_range = measure_height_range(point.x, point.y);
    if (height_range > FLAT_HEIGHT_RANGE_METERS) {
        snprintf(problem, sizeof problem,
                 "ground not flat at (%.1f, %.1f): heights differ by %.1f m", point.x, point.y,
                 height_range);
        return problem;
    }
    if (!has_landing_room(point.x, point.y)) {
        snprintf(problem, sizeof problem, "no room to land at (%.1f, %.1f)", point.x, point.y);
        return problem;
    }
    return NULL;
}


// `call_dropship` sends a called dropship to the ground point under the cursor, if it can land
// there. It turns the ship disc into cliff cells, which the game and mod route searches go
// around, and counts the call. Returns false and logs the reason if the dropship cannot land.
static bool call_dropship(const void *game_interface) {
    V2 point = get_cursor_ground_point();
    const char *problem = find_landing_problem(game_interface, point);
    if (problem) {
        write_log("dropship call: %s", problem);
        return false;
    }
    create_server_dropship(game_interface, point.x, point.y);
    announce_dropship(game_interface);
    block_map_disc(point, CALLED_DROPSHIP_OBSTACLE_METERS);
    used_call_count++;
    write_log("dropship call: %d left in this mission", count_remaining_calls(game_interface));
    return true;
}


// `handle_landing_click` handles the mouse while the player picks a landing point. The order
// button cancels the choice, and a successful call on a view click ends it. A choice that is
// still open when the mod stops being active ends too.
static void handle_landing_click(void *game_interface) {
    if (!is_mod_active()) {
        clear_active_dropship_buttons(game_interface);
        return;
    }
    if (is_button_released(game_interface, ORDER_BUTTON_RELEASED_ADDRESS)) {
        write_log("dropship call: canceled");
        clear_active_dropship_buttons(game_interface);
        return;
    }
    if (is_view_click(game_interface) && call_dropship(game_interface))
        clear_active_dropship_buttons(game_interface);
}


// `hook_normal_mode_input` runs the game input handler of the normal mode, and gives the retreat
// order (dropship_guard.c) on the R key. While the player picks a landing point, only the game
// keyboard handler runs; the game view mouse handler would select or move squads at the click.
static int THISCALL hook_normal_mode_input(void *mode, void *order) {
    void *game_interface = read_pointer(mode, MODE_INTERFACE);
    if (!find_active_dropship_button(game_interface)) {
        int next_mode = original_normal_mode_input(mode, order);
        // The game range key leaves R while the retreat order can be given, and gets R back
        // once the mod or the dropship call is off.
        bool can_retreat = is_guard_click_on && is_mod_active() && is_dropship_call_on();
        update_range_key_binding(can_retreat);
        // The retreat order is given only while the game handler keeps the normal mode. TODO:
        // confirm what another next mode would do with the order.
        if (can_retreat && next_mode == MODE_STAYS)
            give_retreat_order(game_interface, order);
        return next_mode;
    }
    handle_landing_click(game_interface);
    ModeHandlerFunction handle_keys = (ModeHandlerFunction)NORMAL_MODE_KEYS_ADDRESS;
    return handle_keys(mode, order);
}


// `hook_normal_mode_events` starts the choice of a landing point when the player clicks the
// button of an empty dropship while `dropship_reinforce` is on. The game would enter the drop
// mode then; the hook keeps the normal mode instead and marks the button active.
static int THISCALL hook_normal_mode_events(void *mode, void *order) {
    int next_mode = original_normal_mode_events(mode, order);
    if (next_mode != MODE_DROP || !is_mod_active() || !is_dropship_call_on())
        return next_mode;
    void *game_interface = read_pointer(mode, MODE_INTERFACE);
    void *button = read_pointer(game_interface, INTERFACE_CLICKED_DROPSHIP_BUTTON);

    // A dropship with squads aboard keeps the game drop of its squads.
    if (has_squads_aboard(button))
        return next_mode;

    // The textures load again on the next marker draw. TODO: confirm why they are not kept
    // across choices, and why the squads are deselected.
    clear_active_dropship_buttons(game_interface);
    write_byte(button, BUTTON_IS_ACTIVE, 1);
    free_spot_texture = NULL;
    taken_spot_texture = NULL;
    SelectSquadsFunction select_squads = (SelectSquadsFunction)SELECT_SQUADS_ADDRESS;
    select_squads(game_interface, ALL_SQUADS, false);
    write_log("dropship call: waiting for a landing point");
    return MODE_STAYS;
}


// `get_interface_of_cursor` returns the game interface that holds `cursor`. The cursor update
// receives the input object at offset `INTERFACE_INPUT` inside the interface.
static void *get_interface_of_cursor(void *cursor) {
    return (char *)cursor - INTERFACE_INPUT;
}


// `draw_landing_marker` draws the landing ring at `point`, with the free spot texture where a
// dropship can land and the taken spot texture where it cannot.
static void draw_landing_marker(V2 point, bool can_land) {
    static void *marker;
    if (!free_spot_texture)
        free_spot_texture = load_game_texture(FREE_SPOT_TEXTURE);
    if (!taken_spot_texture)
        taken_spot_texture = load_game_texture(TAKEN_SPOT_TEXTURE);

    // Without its texture, the ring is not drawn at all.
    void *texture = can_land ? free_spot_texture : taken_spot_texture;
    if (!texture)
        return;
    if (!marker)
        marker = build_ground_ring(CALLED_DROPSHIP_OBSTACLE_METERS);
    draw_ground_ring(marker, point.x, point.y, texture);
}


// `find_selected_kinds` tells whether the selected squads include ground squads and aircraft
// squads.
static void find_selected_kinds(const void *game_interface, bool *has_ground_squad,
                                bool *has_aircraft_squad) {
    *has_ground_squad = false;
    *has_aircraft_squad = false;
    const void *node = read_pointer(game_interface, INTERFACE_SQUAD_LIST);
    while (node) {
        const void *client_squad = read_pointer(node, NODE_OBJECT);
        node = read_pointer(node, NODE_NEXT);
        if (!read_byte(client_squad, CLIENT_SQUAD_IS_SELECTED))
            continue;
        int terrain_class = (int8_t)read_byte(client_squad, CLIENT_SQUAD_TERRAIN_CLASS);
        if (terrain_class == AIRCRAFT_TERRAIN_CLASS)
            *has_aircraft_squad = true;
        else
            *has_ground_squad = true;
    }
}


// `has_selected_squad` tells whether the player has selected any squad, ground or aircraft.
static bool has_selected_squad(const void *game_interface) {
    bool has_ground;
    bool has_aircraft;
    find_selected_kinds(game_interface, &has_ground, &has_aircraft);
    return has_ground || has_aircraft;
}


// `find_hovered_dropship` tells whether the cursor is over a standing called dropship of the
// player team or an allied team, and writes the ship center.
static bool find_hovered_dropship(const void *game_interface, V2 *center) {
    V2 point = get_cursor_ground_point();
    uint8_t team;
    if (point.x < 0 || point.y < 0 || !find_standing_dropship(point, center, &team))
        return false;
    const void *player = read_pointer(game_interface, INTERFACE_PLAYER);
    const void *player_team = get_field_address(player, PLAYER_TEAM);
    IsAlliedTeamFunction is_allied_team = (IsAlliedTeamFunction)IS_ALLIED_TEAM_ADDRESS;
    return is_allied_team(&team, player_team) != 0;
}


// `draw_dropship_range_rings` draws the dropship range around the called dropship under the
// cursor: the ground range for selected ground squads, the aircraft range for selected
// aircraft, and both rings for a mixed selection.
static void draw_dropship_range_rings(const void *game_interface) {
    static void *ground_marker;
    static void *aircraft_marker;
    bool has_ground;          // a ground squad is selected
    bool has_aircraft;        // an aircraft squad is selected
    find_selected_kinds(game_interface, &has_ground, &has_aircraft);
    V2 center;
    bool is_hovering = (has_ground || has_aircraft) && find_hovered_dropship(game_interface,
                                                                             &center);
    // The game frees all textures at a renderer reset, as at a mission load. Each hover start
    // loads the texture again; a texture kept from before a reset could be freed memory.
    if (is_hovering && !was_hovering_dropship)
        range_ring_texture = NULL;
    was_hovering_dropship = is_hovering;
    if (!is_hovering)
        return;

    // Without its texture, no ring is drawn.
    if (!range_ring_texture)
        range_ring_texture = load_game_texture(RANGE_RING_TEXTURE);
    if (!range_ring_texture)
        return;
    if (has_ground) {
        if (!ground_marker)
            ground_marker = build_ground_ring(DROPSHIP_RANGE_METERS);
        draw_ground_ring(ground_marker, center.x, center.y, range_ring_texture);
    }
    if (has_aircraft) {
        if (!aircraft_marker)
            aircraft_marker = build_ground_ring(AIRCRAFT_RANGE_METERS);
        draw_ground_ring(aircraft_marker, center.x, center.y, range_ring_texture);
    }
}


// `log_landing_test` is a temporary log of the landing ring state, kept until a missing landing
// ring shows up again. It writes at most one line per second of game clock.
static void log_landing_test(bool is_view_cursor, int cursor_shape, bool is_drawn) {
    static double last_log_clock;
    double clock = get_game_clock();
    // When the game clock is below the last log time, a line is written at once. Otherwise,
    // the log would stay silent until the clock passed that time again.
    if (clock - last_log_clock < 1 && clock >= last_log_clock)
        return;
    last_log_clock = clock;
    V2 point = get_cursor_ground_point();
    write_log("TEST landing: view %d, shape %d (ground %d), drawn %d, point (%.1f, %.1f), "
              "free texture %p, taken texture %p", is_view_cursor, cursor_shape,
              CURSOR_SHAPE_GROUND, is_drawn, point.x, point.y, free_spot_texture,
              taken_spot_texture);
}


// `hook_cursor_update` turns the cursor into an aiming cursor while the player picks a landing
// point, shows the invalid shape where the dropship cannot land, and draws the landing ring.
// Otherwise, it draws the dropship range rings and the force-fire range rings, and shows the
// guard cursor over a called dropship while squads are selected.
static void THISCALL hook_cursor_update(void *cursor, uint32_t argument_1, uint32_t terrain_class,
                                        uint32_t argument_3, const void *minimap,
                                        uint32_t is_on_interface, const void *mode,
                                        uint32_t argument_7) {
    const void *game_interface = get_interface_of_cursor(cursor);
    bool is_normal_mode = read_int(mode, MODE_TYPE) == MODE_TYPE_NORMAL;
    bool is_waiting = is_normal_mode && find_active_dropship_button(game_interface);

    if (is_waiting)
        terrain_class = NO_SELECTION_TERRAIN_CLASS;
    original_cursor_update(cursor, argument_1, terrain_class, argument_3, minimap,
                           is_on_interface, mode, argument_7);

    // The flag fills only the low byte of `is_on_interface`.
    bool is_view_cursor = (uint8_t)is_on_interface == 0;
    bool is_ground_shape = read_int(cursor, CURSOR_SHAPE) == CURSOR_SHAPE_GROUND;

    // Outside the landing point choice, the range rings are drawn only while the cursor is over
    // the game view. The dropship range rings also need `dropship_reinforce`.
    bool is_ring_cursor = !is_waiting && is_normal_mode && is_view_cursor;
    if (is_ring_cursor && is_dropship_call_on())
        draw_dropship_range_rings(game_interface);
    if (is_ring_cursor)
        draw_force_fire_rings(game_interface);

    // A right click there gives the guard order of dropship_guard.c, which the cursor shows.
    bool can_guard = is_ring_cursor && is_guard_click_on;
    if (can_guard && has_selected_squad(game_interface) &&
        is_called_dropship_under_cursor(game_interface))
        write_int(cursor, CURSOR_SHAPE, CURSOR_SHAPE_GUARD);

    // Mark the landing point only when the cursor is over the game view and the game chose
    // the ground shape; the game keeps any other shape it chose.
    if (is_waiting && (!is_view_cursor || !is_ground_shape))
        log_landing_test(is_view_cursor, read_int(cursor, CURSOR_SHAPE), false);
    if (!is_waiting || !is_view_cursor || !is_ground_shape)
        return;
    V2 point = get_cursor_ground_point();
    bool can_land = !find_landing_problem(game_interface, point);
    if (!can_land)
        write_int(cursor, CURSOR_SHAPE, CURSOR_SHAPE_INVALID);
    draw_landing_marker(point, can_land);
    log_landing_test(is_view_cursor, read_int(cursor, CURSOR_SHAPE), true);
}


// `hook_collision_object_construct` scales down the collision radius while the mod places a
// called dropship, and leaves all other collision objects as they are.
static void *THISCALL hook_collision_object_construct(void *object, float x, float height, float y,
                                                      float radius, float size_1, float size_2,
                                                      uint32_t flag_1, uint32_t flag_2,
                                                      uint32_t flag_3, uint32_t value_object) {
    if (is_call_placing)
        radius *= CALLED_DROPSHIP_RADIUS_FACTOR;
    return original_collision_object_construct(object, x, height, y, radius, size_1, size_2,
                                               flag_1, flag_2, flag_3, value_object);
}


// `queue_dropship_call_badge` queues a badge with the calls left on the call button, if the
// widget update has shown the button since the last overlay frame. The badge takes the button
// box as it is: the 2D items of the game use interface coordinates too.
void queue_dropship_call_badge(void) {
    if (!is_call_button_shown)
        return;
    is_call_button_shown = false;
    char count_text[COUNT_TEXT_SIZE];
    snprintf(count_text, sizeof count_text, "%d", remaining_call_count);
    queue_badge_text(count_text, &call_button_box);
}


// `reset_dropship_calls` gives the mission its full number of dropship calls, by forgetting the
// calls made.
void reset_dropship_calls(void) {
    used_call_count = 0;
}


// `install_dropship_call_hooks` installs the cursor hook, the dropship call and reinforcement
// hooks, the dropship heal, and the guard order, also while `dropship_reinforce` is off. A failed
// optional hook only removes one effect, which the log names; a failed required hook stops the
// installation.
void install_dropship_call_hooks(InstallHookFunction install_hook, const ModConfig *config) {
    call_config = config;

    // The cursor hook also draws the force-fire range rings, which have no setting. With the
    // call off, no dropship button is ever active in the normal mode, which keeps the landing
    // point choice idle, and the dropship range rings are not drawn.
    original_cursor_update = install_hook(CURSOR_UPDATE_ADDRESS, CURSOR_UPDATE_STOLEN_BYTES,
                                          (const void *)hook_cursor_update);
    if (!original_cursor_update)
        write_log("hook of the cursor update failed: no aiming cursor for the landing point and "
                  "no force-fire range rings");
    reset_dropship_calls();

    // The reinforcement hook comes first: if it fails, the server hooks start with the
    // reinforcement turned off.
    bool is_reinforcement_on = install_reinforcement_hook(install_hook);
    if (!is_reinforcement_on)
        write_log("hook of the client member lists failed: no dropship reinforcement");

    // Server and client hooks of the called dropship; only the server update is required. The
    // heal is always on, whatever `is_reinforcement_on` says: it needs no client member list
    // hook, and a failed hook turns off only the reinforcement.
    if (!install_dropship_server_hooks(install_hook, is_reinforcement_on))
        return;
    const void *collision_hook = (const void *)hook_collision_object_construct;
    original_collision_object_construct = install_hook(COLLISION_OBJECT_CONSTRUCT_ADDRESS,
                                                       COLLISION_OBJECT_CONSTRUCT_STOLEN_BYTES,
                                                       collision_hook);
    if (!original_collision_object_construct)
        write_log("hook of the collision object failed: called dropships keep a 60 m radius");

    if (!install_dropship_visual_hook(install_hook))
        write_log("hook of the dropship visual update failed: called dropships take off");
    if (!install_building_model_hook(install_hook))
        write_log("hook of the client model creation failed: the building under a called "
                  "dropship shows its model");
    if (!install_dropship_wreck_hook(install_hook))
        write_log("hook of the client entity death failed: destroyed called dropships leave the "
                  "Crayven dropship wreck");
    is_guard_click_on = install_dropship_guard_hooks(install_hook);

    // Interface hooks; the call needs both normal mode handlers.
    original_widget_update = install_hook(WIDGET_UPDATE_ADDRESS, WIDGET_UPDATE_STOLEN_BYTES,
                                          (const void *)hook_widget_update);
    if (!original_widget_update)
        write_log("hook of the widget update failed: hidden dropship buttons stay hidden");
    original_normal_mode_input = install_hook(NORMAL_MODE_INPUT_ADDRESS,
                                              NORMAL_MODE_INPUT_STOLEN_BYTES,
                                              (const void *)hook_normal_mode_input);
    if (!original_normal_mode_input) {
        write_log("hook of the normal mode input failed: no dropship call");
        return;
    }
    original_normal_mode_events = install_hook(NORMAL_MODE_EVENTS_ADDRESS,
                                               NORMAL_MODE_EVENTS_STOLEN_BYTES,
                                               (const void *)hook_normal_mode_events);
    if (!original_normal_mode_events) {
        write_log("hook of the normal mode events failed: no dropship call");
        return;
    }
}
