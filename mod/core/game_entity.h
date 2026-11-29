#ifndef GAME_ENTITY_H
#define GAME_ENTITY_H

// STALE: docs/PATHFINDING.md is now split into the files of docs/game/
// Field offsets in the game's entity, unit type, mover, and squad objects, and helpers that read
// squad members and teams. Offsets are in bytes from the object start. They were found by
// reverse engineering gc.exe; docs/PATHFINDING.md describes them.

#include "game_object.h"

// Game methods use the MSVC `thiscall` convention, which passes the object pointer in `ECX`.
#define THISCALL __attribute__((thiscall))

// Entity fields. `ENTITY_X` and `ENTITY_Y` hold the map position as floats. The map plane is the
// game's (x, z) plane, and `ENTITY_Y` holds the game's z. `ENTITY_TYPE` points to the unit type
// (`TYPE_*` fields), and `ENTITY_MOVER` to the mover (`MOVER_*` fields) or NULL.
// `ENTITY_ACTIVE` is a byte flag; the game's `Update` and `Steer` skip the unit while it is 0
// (inferred from the code). `ENTITY_CARRIER` points to the carrying APC, or is NULL. The game's
// mover tick (0x50f634) sets it when a unit driving to an APC comes within twice the APC radius,
// and setting it boards the unit.
#define ENTITY_X 0x0c
#define ENTITY_Y 0x14
#define ENTITY_HIT_POINTS 0x32          // signed 16-bit hit points
#define ENTITY_ALIVE 0x3c               // byte flag, 0 once the unit is dead
#define ENTITY_TYPE 0x54
#define ENTITY_MOVER 0x58
#define ENTITY_ACTIVE 0x88
#define ENTITY_CARRIER 0xac

// Unit type fields come from the unit's ENT file, which `EntityData::LoadMe` (0x4212c0) reads.
#define TYPE_RADIUS 0x88                        // float unit radius, in meters

// Mover fields: float ground-plane velocity, and a pointer to the entity that the mover moves.
#define MOVER_VELOCITY_X 0x08
#define MOVER_VELOCITY_Y 0x0c
#define MOVER_ENTITY 0x74

// `SQUAD_MEMBER_VECTOR` points to the squad member list. In it, `VECTOR_BEGIN` holds a pointer
// to the first entry of an array of entity pointers, and `VECTOR_END` a pointer just past the
// last entry.
#define SQUAD_MEMBER_VECTOR 0x14
#define VECTOR_BEGIN 0x00
#define VECTOR_END 0x0c

// `SQUAD_TEAM` is the team byte inside the squad, from 0 to 9. The game's alliance test at
// `IS_ALLIED_TEAM_ADDRESS` takes pointers to two such team fields, as
// `Squad::LogAlliedAndEnemyStats` (0x5099a0) does. It returns nonzero when the teams are allied,
// and counts a team as its own ally. Its table of allied teams depends on the game mode (global
// 0x67faa4).
#define SQUAD_TEAM 0x18
#define IS_ALLIED_TEAM_ADDRESS 0x4e6840

typedef uint8_t(THISCALL *IsAlliedTeamFunction)(const void *team, const void *other_team);

// Game memory allocator (`operator new`); objects handed over to the game come from its heap.
#define GAME_NEW_ADDRESS 0x5e89be
// Constructor and destructor of the game string class.
#define STRING_CONSTRUCT_ADDRESS 0x5e8599
#define STRING_DESTROY_ADDRESS 0x5e852b

// Game string object, built and freed only through the game string functions.
typedef struct {
    char *text;
} GameString;

typedef void *(*GameNewFunction)(unsigned size);
typedef void(THISCALL *StringConstructFunction)(GameString *string, const char *text);
typedef void(THISCALL *StringDestroyFunction)(GameString *string);


// `make_game_string` builds a game string that holds a copy of `text`. The caller frees it with
// `free_game_string`, unless a game function takes it over.
static inline void make_game_string(GameString *string, const char *text) {
    ((StringConstructFunction)STRING_CONSTRUCT_ADDRESS)(string, text);
}


// `free_game_string` frees a string built by `make_game_string`.
static inline void free_game_string(GameString *string) {
    ((StringDestroyFunction)STRING_DESTROY_ADDRESS)(string);
}


// `get_members` returns the entity pointers of the squad members and stores their number in
// `member_count`. The array belongs to the game and is not copied.
static inline void **get_members(const void *squad_object, int *member_count) {
    const void *vector = read_pointer(squad_object, SQUAD_MEMBER_VECTOR);
    void **begin = read_pointer(vector, VECTOR_BEGIN);
    void **end = read_pointer(vector, VECTOR_END);
    *member_count = (int)(end - begin);
    return begin;
}


// `get_squad_team` returns the address of the squad's team field, the form that
// `IsAlliedTeamFunction` takes.
static inline const void *get_squad_team(const void *squad_object) {
    return get_field_address(squad_object, SQUAD_TEAM);
}

#endif
