#ifndef GC_ENTITIES_H
#define GC_ENTITIES_H

// This header defines field offsets in the game's entity, unit type, and mover objects, the
// gc.exe 1.0.1.1 addresses of the entity and healer functions, and helpers that read unit
// states. Offsets are in bytes from the object start. They were found by reverse engineering
// gc.exe; docs/game/entities.md and movement.md describe them. Squads are in gc_squads.h, the
// server session in gc_sessions.h, and the game clock in gc_application.h. Each
// `*_STOLEN_BYTES` value is the length of the whole instructions at the start of a hooked
// function that the hook moves to its trampoline.

#include <stdbool.h>

#include "game_object.h"

// Entity fields. `ENTITY_X` and `ENTITY_Y` hold the map position as floats. The map plane is the
// game's (x, z) plane, and `ENTITY_Y` holds the game's z. `ENTITY_TYPE` points to the unit type
// (`TYPE_*` fields), and `ENTITY_MOVER` to the mover (`MOVER_*` fields) or NULL.
// `ENTITY_ACTIVE` is a byte flag; the game's `Update` and `Steer` skip the unit while it is 0
// (inferred from the code). `ENTITY_CARRIER` points to the carrying APC, or is NULL. The game's
// mover tick (0x50f634) sets it when a unit driving to an APC comes within twice the APC radius,
// and setting it boards the unit.
#define ENTITY_X 0x0c
#define ENTITY_Y 0x14
#define ENTITY_HEADING_ANGLE 0x1c        // the mover heading is (sin, cos) of this angle
#define ENTITY_RADIUS 0x24               // float collision radius, copied from `TYPE_RADIUS`
#define ENTITY_HIT_POINTS 0x32           // signed 16-bit hit points
#define ENTITY_ALIVE 0x3c                // byte flag, 0 once the unit is dead
#define ENTITY_SQUAD_ID 0x3e             // 16-bit squad id
#define ENTITY_ID 0x4c                   // entity id, sent in the squad member lists
#define ENTITY_TYPE 0x54
#define ENTITY_MOVER 0x58
#define ENTITY_ACTIVE 0x88
#define ENTITY_CARRIER 0xac

// Unit type fields come from the unit's ENT file. `EntityData::LoadMe` (0x4212c0) reads it.
#define TYPE_RADIUS 0x88               // float unit radius, in meters
#define TYPE_MOVER_TYPE 0x38           // int `MOVER_TYPE_*`; 2 is air
#define TYPE_TERRAIN_CLASS 0xb0        // byte: highest grid cell value the unit crosses
#define MOVER_TYPE_BUILDING 0
#define MOVER_TYPE_FOOT 1
#define MOVER_TYPE_VEHICLE 3
#define MOVER_TYPE_HOVER 4

// Mover fields: float ground-plane velocity and heading, the entity that the mover chases or
// NULL, and a pointer to the entity that the mover moves.
#define MOVER_VELOCITY_X 0x08
#define MOVER_VELOCITY_Y 0x0c
#define MOVER_HEADING_X 0x18
#define MOVER_HEADING_Y 0x1c
#define MOVER_TARGET 0x50
#define MOVER_ENTITY 0x74

// Game functions and data. The type lookup (0x420cd0) finds an entity type by file name, and
// destroys the game string that it takes by value. The collision object constructor is at
// 0x4efb60. *Die* (0x4fa0f0, thiscall: entity, effect byte) kills a server entity, and the
// speed effects function (0x4fb940) applies the active effects and the hit slowdown in each
// entity update. The add reference function (0x50de30, thiscall:
// entity) runs on an APC when a unit boards it. A healer is a special object (constructor
// 0x50df70, thiscall: healer, entity, range, hit points; vtable 0x613464), and its update
// (0x50e100) heals at most once per second. The damage functions skip a unit when the damage
// flag of its squad is 0 and the byte at `DAMAGE_LIMIT_ADDRESS` is set. TODO: confirm what
// both bytes mean.
#define FIND_ENTITY_TYPE_ADDRESS 0x420cd0
#define COLLISION_OBJECT_CONSTRUCT_ADDRESS 0x4efb60
#define COLLISION_OBJECT_CONSTRUCT_STOLEN_BYTES 7
#define ENTITY_DIE_ADDRESS 0x4fa0f0
#define ENTITY_DIE_STOLEN_BYTES 6
#define SPEED_EFFECTS_ADDRESS 0x4fb940
#define SPEED_EFFECTS_STOLEN_BYTES 6
#define ADD_REFERENCE_ADDRESS 0x50de30
#define HEALER_CONSTRUCT_ADDRESS 0x50df70
#define HEALER_UPDATE_ADDRESS 0x50e100
#define HEALER_UPDATE_STOLEN_BYTES 6
#define HEALER_VTABLE_ADDRESS 0x613464
#define DAMAGE_LIMIT_ADDRESS 0x6eb424


// `gc_is_on_ground` tells whether a unit can run over units or trample grass: it is alive, active,
// has a mover, and is not carried by another unit. The callers test the mover type themselves.
static inline bool gc_is_on_ground(const void *entity) {
    bool is_alive = gc_read_byte(entity, ENTITY_ALIVE) != 0;
    bool is_active = gc_read_byte(entity, ENTITY_ACTIVE) != 0;
    bool is_carried = gc_read_pointer(entity, ENTITY_CARRIER) != NULL;
    bool has_mover = gc_read_pointer(entity, ENTITY_MOVER) != NULL;
    return is_alive && is_active && has_mover && !is_carried;
}


// `gc_read_mover_type` returns the `MOVER_TYPE_*` value in the unit type of `entity`.
static inline int gc_read_mover_type(const void *entity) {
    const void *type_object = gc_read_pointer(entity, ENTITY_TYPE);
    return gc_read_int(type_object, TYPE_MOVER_TYPE);
}


// `gc_is_vehicle_mover_type` tells whether `mover_type` belongs to a vehicle or a hovercraft.
static inline bool gc_is_vehicle_mover_type(int mover_type) {
    return mover_type == MOVER_TYPE_VEHICLE || mover_type == MOVER_TYPE_HOVER;
}


// `gc_board_member` puts `entity` into `carrier` with the steps that the game's mover tick
// (0x50f61d to 0x50f64d) takes when a unit reaches its carrier. It sets the carrier, adds a
// reference to it, and sends the APC entry of the unit's server squad through the server
// `session`.
void gc_board_member(void *entity, void *carrier, void *session);

#endif
