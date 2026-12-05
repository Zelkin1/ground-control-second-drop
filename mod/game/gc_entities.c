// This file repeats the game's APC boarding steps for the mod code that boards units itself:
// the squad boarding (squad_boarding.c) and the formation movement (bridge.c).
#include "gc_entities.h"
#include "gc_sessions.h"

typedef void(THISCALL *AddReferenceFunction)(void *entity);
typedef void(THISCALL *SendApcEntryFunction)(void *session, void *squad);


// `gc_board_member` puts a unit into `carrier` with the steps that the game's mover tick (0x50f61d
// to 0x50f64d) takes when a unit reaches its carrier: it sets the carrier, adds a reference to
// it, and calls the APC entry function (0x4f1cf0) on the server `session` for the server copy of
// the unit's squad.
void gc_board_member(void *entity, void *carrier, void *session) {
    gc_write_pointer(entity, ENTITY_CARRIER, carrier);
    ((AddReferenceFunction)ADD_REFERENCE_ADDRESS)(carrier);
    // The game's mover tick finds the squad through a server function (0x4ee960) that calls the
    // same `SV_Session::FindSquad` on the server session (docs/game/sessions.md).
    void *squad = gc_find_server_squad(gc_read_u16(entity, ENTITY_SQUAD_ID));
    if (squad)
        ((SendApcEntryFunction)SEND_APC_ENTRY_ADDRESS)(session, squad);
}
