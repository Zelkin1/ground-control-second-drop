// Squad boarding (`squadboarding` in gcsd_settings.ini, set on the "second drop" tab of the game
// options): once one member of a squad rides in a carrier, the other members that drive to the
// same carrier board it at once, instead of each driving up to it first.

#include "mod.h"
#include "gameplay.h"
#include "gc_entities.h"
#include "gc_movement.h"
#include "gc_sessions.h"
#include "gc_squads.h"
#include "pathfinding.h"

using namespace std;

namespace {

// `isDrivingTo` tells whether a unit is alive, rides in no carrier, and has `carrier` as the
// target of its mover. With `isActiveTestOn`, the unit must also be active.
bool isDrivingTo(const void *entity, const void *carrier, bool isActiveTestOn) {
    const void *mover = gc::readPointer(entity, gc::entityMover);
    if (mover == nullptr)
        return false;

    bool isOnGround = gc::isOnGround(entity);
    if (!isActiveTestOn) {
        // The test of the earlier releases, kept for comparison, skips the active flag.
        bool isAlive = gc::readByte(entity, gc::entityIsAlive) != 0;
        bool isCarried = gc::readPointer(entity, gc::entityCarrier) != nullptr;
        isOnGround = isAlive && !isCarried;
    }
    if (!isOnGround)
        return false;

    bool isDriving = gc::readPointer(mover, gc::moverTarget) == carrier;
    return isDriving;
}


// `boardWholeSquad` boards each squad member that drives to a carrier in which another member
// already rides, and returns how many members it boarded.
int boardWholeSquad(const void *squad, void *session, bool isActiveTestOn) {
    span<void *> members = gc::getSquadMembers(squad);
    int boardedCount = 0;
    for (const void *member : members) {
        void *carrier = gc::readPointer(member, gc::entityCarrier);
        if (!carrier)
            continue;
        for (void *entity : members) {
            if (!isDrivingTo(entity, carrier, isActiveTestOn))
                continue;
            gc::boardMember(entity, carrier, session);
            boardedCount++;
        }
    }
    return boardedCount;
}

}        // --------------------- END namespace ---------------------


// `boarding::noteFrame` boards the rest of each squad with a member in a carrier, once per
// frame while `isActive`.
void boarding::noteFrame(bool isActive, bool isActiveTestOn) {
    if (!isActive)
        return;

    void *session = gc::findServerSession();
    if (!session)
        return;

    for (int i = 0; i < sim::maxSquads; i++) {
        const void *squad = bridge::getGameSquad(i);
        if (!squad)
            continue;
        int boardedCount = boardWholeSquad(squad, session, isActiveTestOn);
        if (boardedCount > 0)
            mod::writeLog("squad_boarding: %d members boarded in squad slot %d", boardedCount, i);
    }
}
