// This file repeats the game's APC boarding steps for the mod code that boards units itself:
// the squad boarding (squad_boarding.cpp) and the formation movement (bridge.cpp).
#include "gc_entities.h"
#include "gc_sessions.h"

using namespace std;


// `gc::boardMember` boards `entity` into `carrier` as `Mover::Update` (0x50eec0, from 0x50f61d to
// 0x50f64d) does: it sets the carrier, adds a reference to it, and sends the boarding to clients.
void gc::boardMember(void *entity, void *carrier, void *session) {
    gc::writePointer(entity, gc::entityCarrier, carrier);
    gc::addReference(carrier);

    // `gc::findServerSquad` calls `SV_Session::FindSquad`, as the game's mover tick does.
    void *squad = gc::findServerSquad(session, gc::readU16(entity, gc::entitySquadId));
    if (squad)
        gc::sendApcEntry(session, squad);
}
