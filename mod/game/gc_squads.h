// This header defines the gc.exe addresses of the game's squad functions, field offsets in the
// squad object, and helpers that read the squad members and team. They were found by reverse
// engineering gc.exe, and docs/game/squads.md describes them. Offsets are in bytes from the
// object start.
#ifndef GC_SQUADS_H
#define GC_SQUADS_H

#include "gc_application.h"

// Game squad functions, and code addresses inside them. Each stolen byte count is the length of
// the whole instructions at the function start that the 5-byte hook jump overwrites, read from
// the disassembly; a wrong count would cut an instruction.
#define IS_ALLIED_TEAM_ADDRESS 0x4e6840          // alliance test of two teams, see `SQUAD_TEAM`
#define SQUAD_DESTRUCTOR_ADDRESS 0x504510        // `Squad::~Squad`, also run for computer squads
#define SQUAD_DESTRUCTOR_STOLEN_BYTES 7
#define SQUAD_UPDATE_ADDRESS 0x504950        // `Squad::Update`, once per squad per game tick
#define SQUAD_UPDATE_STOLEN_BYTES 6
#define ADD_MEMBER_ADDRESS 0x504af0        // adds an entity to a squad
#define SQUAD_MOVE_ADDRESS 0x504df0        // `Squad::MoveTo`
#define SQUAD_MOVE_STOLEN_BYTES 6
#define QUEUE_MOVE_ADDRESS 0x505110        // appends a move to the squad order queue
#define QUEUE_MOVE_STOLEN_BYTES 6
// Attack order (thiscall: squad, target entity, clear-queue byte), and the return address of
// its unload call.
#define ATTACK_ORDER_ADDRESS 0x5056d0
#define ATTACK_ORDER_STOLEN_BYTES 5
#define ATTACK_ORDER_UNLOAD_RETURN 0x5056ea
// Unload (thiscall: squad; returns 1 when the members left the carrier).
#define UNLOAD_SQUAD_ADDRESS 0x5063a0
#define UNLOAD_SQUAD_STOLEN_BYTES 6
#define SEND_MEMBER_IDS_ADDRESS 0x507c60        // sends the squad member ids to its client
// The guard update calls `Squad::MoveTo` to send a guarding squad to a random point near the
// guarded entity. The two addresses delimit its code.
#define GUARD_UPDATE_START 0x50a270
#define GUARD_UPDATE_END 0x50a5a0
// Return address of the pathfinder update call (at 0x50a6b3) in the squad route search
// (0x50a6a0).
#define SQUAD_SEARCH_RETURN_ADDRESS 0x50a6b8
// `Squad::OrderMove` starts a squad move. `MOVE_ORDER_UNLOAD_RETURN` is the return address of
// the unload call on the move-order path of `Squad::ProcessOrder` (0x50ac20).
#define ORDER_MOVE_ADDRESS 0x50ab30
#define ORDER_MOVE_STOLEN_BYTES 6
#define MOVE_ORDER_UNLOAD_RETURN 0x50ace8

// Squad fields. `SQUAD_MEMBER_VECTOR` points to the member list. The list is a game
// vector of entity pointers (`VECTOR_BEGIN`, `VECTOR_END`). `SQUAD_TEAM` is the team byte, from 0
// to 9. `IS_ALLIED_TEAM_ADDRESS` takes pointers to two such team fields, as
// `Squad::LogAlliedAndEnemyStats` (0x5099a0) does. It returns nonzero when the teams are allied,
// and counts a team as its own ally. Its table of allied teams depends on the game mode (global
// 0x67faa4).
#define SQUAD_MEMBER_VECTOR 0x14
#define SQUAD_TEAM 0x18
// This byte is nonzero while the computer commands the squad, and `AiSquad::TakeControl` clears
// it.
#define SQUAD_IS_COMPUTER_CONTROLLED 0x19
#define SQUAD_STATE 0x30           // current squad activity
#define SQUAD_FACING_X 0x94        // current squad facing
#define SQUAD_FACING_Y 0x98
#define SQUAD_CLIENT 0xa4        // owner client, 0 when no player controls it
// `Squad::OrderMove` fills the destination of the pending move order.
#define SQUAD_ORDER_DESTINATION_X 0x1f4
#define SQUAD_ORDER_DESTINATION_Y 0x1f8

typedef uint8_t(THISCALL *IsAlliedTeamFunction)(const void *team, const void *other_team);


// `gc_get_members` returns the entity pointers of the squad members and stores their number in
// `member_count`. The array belongs to the game and is not copied.
static inline void **gc_get_members(const void *squad_object, int *member_count) {
    const void *vector = gc_read_pointer(squad_object, SQUAD_MEMBER_VECTOR);
    void **begin = gc_read_pointer(vector, VECTOR_BEGIN);
    void **end = gc_read_pointer(vector, VECTOR_END);
    *member_count = (int)(end - begin);
    return begin;
}


// `gc_get_squad_team` returns the address of the squad's team field. `IsAlliedTeamFunction` takes
// the team in this form.
static inline const void *gc_get_squad_team(const void *squad_object) {
    return gc_get_field_address(squad_object, SQUAD_TEAM);
}

#endif
