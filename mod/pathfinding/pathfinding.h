// This header declares what the rest of the mod uses from the pathfinding code in
// mod/pathfinding/: the unit and squad limits, the feature switches, the blocked map discs, and
// the functions that pass game events to the formation movement. sim.h declares the rest.
#ifndef PATHFINDING_H
#define PATHFINDING_H

#include <stdbool.h>
#include <stddef.h>

#include "core_api.h"
#include "vector.h"

// The mod build defines `GCSD`. The mod handles all ground squads of a mission, those of the
// player and of the computer, and needs higher limits than builds without `GCSD`.
#ifdef GCSD
#define MAX_UNITS 512
#define MAX_SQUADS 128
#else
#define MAX_UNITS 256
#define MAX_SQUADS 32
#endif

// Node expansions per frame of each squad route search, in the game and in the mod. The game's
// squad route search (0x50a6a0) runs 60; the mod raises that budget to this value, a mod
// choice, and its own route searches use it too.
#define SQUAD_SEARCH_EXPANSIONS 180

#define MAP_NAME_SIZE 64        // longest map name, with its terminator

// Factions of the unit types. `UnitType.faction` (sim.h) holds one of these values.
enum { FACTION_CRAYVEN, FACTION_ORDER, FACTION_PHOENIX, FACTION_COUNT };

// On/off switches of the mod features, listed in docs/SWITCHES.md. `switches_find_on_off_switch`
// returns the flag of the command line switch `name` (such as "--smoothdriving"), or NULL when
// there is none.
bool *switches_find_on_off_switch(const char *name);
extern bool switches_is_smooth_route_on;
extern bool switches_is_smooth_driving_on;
extern bool switches_is_full_search_on;
extern bool switches_is_set_up_threads_on;
extern bool switches_is_orca_on;
extern bool switches_is_squad_boarding_on;
extern bool switches_is_formation_boarding_on;
extern bool switches_is_parked_push_on;
extern bool switches_is_squad_friend_on;
extern bool switches_is_game_layout_on;
extern bool switches_is_squad_coordination_on;
extern bool switches_is_crush_on;
extern bool switches_is_neural_pathing_on;
extern bool switches_is_neural_parallel_on;

// Name of the loaded map.
extern char maps_map_name[MAP_NAME_SIZE];

// `maps_block_map_disc` turns the cells with centers within the disc into cliff cells, and
// updates the clearance fields to match. It records the disc and its old cells for
// `maps_unblock_map_disc`, for up to 32 discs, each in a box of at most 16 x 16 cells. A larger or
// extra disc is still blocked, but it is not recorded and cannot be unblocked.
void maps_block_map_disc(V2 center, float radius);

// `maps_unblock_map_disc` finds the recorded disc blocked within 1 m of `center`, and puts back
// its old cells, except those inside another blocked disc. It updates the clearance fields to
// match, and returns false if no such disc is recorded.
bool maps_unblock_map_disc(V2 center);

// `maps_get_blocked_disc_table` returns the table of disc records that `maps_block_map_disc`
// fills, and writes its size in bytes to `byte_count`. The mod copies the table across a core
// reload; the caller may overwrite it only with a copy of the same size.
void *maps_get_blocked_disc_table(size_t *byte_count);

// Rectangle on the map, aligned with the map axes, in meters. `min_corner` holds the smallest x
// and y, and `max_corner` the largest.
typedef struct {
    V2 min_corner;
    V2 max_corner;
} MapRect;

// `maps_unblock_map_rects` lowers each grid cell with its center in one of `rects` to the most
// common value of the nearby cells outside all rectangles, when that value is lower. It updates
// the clearance fields when a cell changes, and returns the number of changed cells.
int maps_unblock_map_rects(const MapRect *rects, int rect_count);

// `maps_is_circle_clear` tells whether a circle overlaps no cell that blocks `terrain_class`.
bool maps_is_circle_clear(V2 point, float radius, int terrain_class);

// `bridge_start` prepares the formation state when the core loads.
void bridge_start(void);
// `bridge_stop` hands the units of each squad in formation back to the game movement before a
// core unload.
void bridge_stop(void);
// `workers_stop` stops the worker threads and waits for them; extra calls do nothing.
void workers_stop(void);
// `bridge_note_squad_update` runs at each game update of a squad. It registers the squad and
// records that a mission is running.
void bridge_note_squad_update(void *squad_object);
// `bridge_note_route` copies the route that the game gave the squad, and ignores a repeat of the
// current order.
void bridge_note_route(void *squad_object, const void *route_list);
// `bridge_tick_formation_mover` moves the unit of `mover` in its formation. Returns false when the
// game should move it.
bool bridge_tick_formation_mover(void *mover);
// `bridge_install_hover_tick_hook` hooks the tick of hover movers (Order and Phoenix ground
// vehicles) with `bridge_tick_formation_mover`. A failed hook is only logged, and hover units then
// keep the game movement.
void bridge_install_hover_tick_hook(InstallHookFunction install_hook);
// `bridge_note_map_loaded` clears every squad, resets the dropship calls and the group focus, and
// selects the clearance data of `map_name`. It runs at each map load, and also when a new core
// loads during a mission.
void bridge_note_map_loaded(const char *map_name);
// `bridge_is_mission_running` returns whether a mission is running, that is, whether the game
// updated a squad within the last second. It also writes whether the mod is on to `is_on`.
bool bridge_is_mission_running(bool *is_on);
// `bridge_note_squad_destroyed` frees the slot of a squad that the game destroys.
void bridge_note_squad_destroyed(void *squad_object);
// `bridge_note_move_order` records whether the next route of the squad is a backward move. Only
// player squads get backward moves.
void bridge_note_move_order(void *squad_object, bool is_reverse_order);
// `bridge_note_squad_refilled` records that a member joined the squad. The next order then starts
// a new formation set-up that includes the new member, even when it repeats the current order.
void bridge_note_squad_refilled(void *squad_object);
// `bridge_get_game_squad` returns the game squad object in slot `slot_index`, or NULL for a free
// slot.
void *bridge_get_game_squad(int slot_index);
// `groups_note_group_positions` runs after the game places the squads of a group order, and keeps
// each squad on its own side of the row.
void groups_note_group_positions(void *game_interface);

#endif
