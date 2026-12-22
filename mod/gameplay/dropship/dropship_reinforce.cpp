// This file adds reinforcement near a called dropship. While the dropship stands, player squads
// with a member in range get their lost members back, one at a time, while they stand idle,
// move, attack, or guard the ship. Each new member copies the type and weapon of the member in
// range, and appears on a free point next to the ship, on the side of that member. Because the
// formation bridge (mod/pathfinding/) starts each new unit stopped, a squad that neither attacks
// nor guards is given its current move order again after a member comes back. This order lays
// out every member in the formation, the new one included.
//
// Addresses are locations in the game executable, and offsets are byte positions inside game
// objects; the gc_*.h headers declare both, with the game functions that this file calls or
// hooks. `gc::setControlledEntitiesStolenBytes` is the length of the whole instructions that the
// hook overwrites at the start of the hooked function.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <tuple>

#include "mod.h"
#include "pathfinding.h"
#include "dropship.h"
#include "fast_math.h"
#include "gc_squads.h"
#include "gc_path_search.h"
#include "gc_sessions.h"
#include "gc_entities.h"

using namespace std;

namespace {

// Waits before a member comes back (TODO: confirm the source of the vehicle and infantry times).
constexpr double vehicleMemberIntervalSec = 10.0;         // vehicles
constexpr double footMemberIntervalSec = 2.0;             // infantry on foot
constexpr double aircraftMemberIntervalSec = 15.0;        // aircraft; chosen
// A wait not updated for this long restarts (chosen, longer than one server update).
constexpr double timerResetSec = 1.0;
constexpr int noOwner = 0;        // owner client given to a returning member at its creation
// Member lists sent at the same time beyond this count are handled by the game alone.
constexpr int maxPendingMemberLists = 32;
// Chosen distances for placing a returning member.
constexpr float shipGapM = 10.0f;             // least gap to the ship disc
constexpr float spawnSearchM = 100.0f;        // greatest distance from the ship center
constexpr float spawnGapM = 1.0f;             // least gap to obstacles and other units

// Wait of one squad slot for its next returning member, with times in game clock seconds.
struct MemberWait_ {
    const void *squad;         // squad for this wait; a new squad in the slot restarts it
    double startSec;           // wait start, moved later during combat pauses
    double seenSec;            // time of the most recent update of the wait
    double combatSec;          // most recent time the squad lost hit points or a member fired
    int hitPointSum;           // squad hit points at the most recent update
    double fireTimeSum;        // summed next fire times of the members at the most recent update
};

// Ids of squads that get their next member list on the client from a returning member.
struct PendingMemberLists_ {
    uint16_t squadIds[maxPendingMemberLists] = {};        // in no particular order
    int count = 0;                                        // used entries of `squadIds`
};

// Original game function that the hook of this file replaces.
struct Originals_ {
    gc::SetControlledEntitiesFunction setControlledEntities = nullptr;
};

constinit PendingMemberLists_ PendingMemberLists;
constinit Originals_ Orig;
// One wait per server squad slot, at the same index.
constinit MemberWait_ MemberWaits[gc::maxSquadSlots] = {};


// `findMemberInRange` returns the first member of `squad` within the dropship range of `center`,
// as for the heal and the range ring (farther for aircraft), or null.
const void *findMemberInRange(const void *squad, V2 center) {
    for (const void *member : gc::getSquadMembers(squad)) {
        V2 offset = vecSub(gc::readEntityPosition(member), center);
        bool isAircraft = drop::isAircraftType(gc::readPointer(member, gc::entityType));
        float rangeM = isAircraft ? drop::aircraftRangeM : drop::groundRangeM;
        if (vecLenSquared(offset) <= squared(rangeM))
            return member;
    }
    return nullptr;
}


// `overlapsMember` tells whether a disc of `radius` at `point` would come closer than the
// spawn gap to any squad member on the ground. Aircraft and carried members take no ground room.
bool overlapsMember(const void *session, V2 point, float radius) {
    for (const void *squad : drop::getSessionSquads(session)) {
        if (!squad)
            continue;
        for (const void *member : gc::getSquadMembers(squad)) {
            const void *type = gc::readPointer(member, gc::entityType);
            if (drop::isAircraftType(type) || gc::readPointer(member, gc::entityCarrier))
                continue;
            float reach = radius + gc::readFloat(type, gc::typeRadius) + spawnGapM;
            V2 offset = vecSub(gc::readEntityPosition(member), point);
            if (vecLenSquared(offset) < squared(reach))
                return true;
        }
    }
    return false;
}


// `findFreePoint` returns the first point on rings around the ship where a unit of `radius` fits,
// and its angle from `center`, or nothing. Ring tries alternate sides from `towardAngle`:
//
//          try 0                drawn for `towardAngle` = 0, with +x to the right and +y up;
//     try 2  |  try 1           angles grow from +y toward +x, and an angle `a` points
//         \  |  /               along (sin `a`, cos `a`)
//         center
//
[[nodiscard]] optional<tuple<V2, float>> findFreePoint(const void *session,
                                                       V2 center,
                                                       float towardAngle,
                                                       float radius,
                                                       int terrainClass) {

    float spacing = 2 * radius + spawnGapM;
    float firstRingRadius = drop::calledDropshipObstacleM + shipGapM + radius;
    int lastRingIndex = static_cast<int>(floor((spawnSearchM - firstRingRadius) / spacing));
    for (int i = 0; i <= lastRingIndex; i++) {
        float ringRadius = firstRingRadius + i * spacing;

        // Neighbor tries lie one spacing apart along the arc, up to half a turn on each side.
        float step = spacing / ringRadius;
        int sideTryCount = static_cast<int>(pi / step);
        for (int j = 0; j <= 2 * sideTryCount; j++) {
            const float sideSigns[2] = {-1.0f, 1.0f};
            int parity = j % 2;
            int stepCount = (j + 1) / 2;
            float side = sideSigns[parity];
            float tryAngle = towardAngle + side * stepCount * step;
            V2 direction = V2{
                .x = sin(tryAngle),
                .y = cos(tryAngle),
            };
            V2 candidate = vecAdd(center, vecMult(direction, ringRadius));
            if (!maps::isCircleClear(candidate, radius + spawnGapM, terrainClass))
                continue;
            if (overlapsMember(session, candidate, radius))
                continue;
            return tuple{candidate, tryAngle};
        }
    }
    return nullopt;
}


// `addMemberAt` creates a new member of `squad` with `type` and `weaponData` on the ground
// at `point`, facing the angle `facingAngle`, and sends it to the clients.
void addMemberAt(void *session,
                 void *squad,
                 const void *type,
                 const void *weaponData,
                 V2 point,
                 float facingAngle) {

    float height = gc::getGroundHeight(point.x, point.y);
    float position[3] = {point.x, height, point.y};
    auto teamField = static_cast<const uint8_t *>(gc::getSquadTeamField(squad));
    const gc::GameString_ *Name = gc::getFieldAddress(squad, gc::squadName);

    // As in the game squad fill, the entity is sent only once it has joined the squad.
    void *entity = gc::createEntity(session, noOwner, gc::noSquadId, type, position, teamField,
                                    weaponData, facingAngle, *Name, false);
    gc::addSquadMember(squad, entity);
    gc::sendEntity(session, entity);
}


// `repeatSquadOrder` gives `squad`, unless it attacks or guards, its move order again to lay out
// every member; `bridge::noteSquadRefilled` makes the bridge take it as a new order.
void repeatSquadOrder(void *squad) {
    // A pending order, such as a player order of the current frame, lays out every member too.
    if (gc::readInt(squad, gc::squadPendingOrderType) != gc::pendingOrderNone)
        return;

    // A move order would end the attack. TODO: confirm that the new member joins the attack.
    int state = gc::readInt(squad, gc::squadState);
    if (state == gc::squadStateAttacking)
        return;

    // A move order would end the guard once the squad reached its destination.
    if (state == gc::squadStateGuarding)
        return;

    // Written as `Squad::OrderMove` (0x50ab30) does, since a call would run its reverse_order
    // hook.
    gc::writeFloat(squad, gc::squadOrderDestinationX, gc::readFloat(squad, gc::squadDestinationX));
    gc::writeFloat(squad, gc::squadOrderDestinationY, gc::readFloat(squad, gc::squadDestinationY));
    gc::writeFloat(squad, gc::squadOrderFacingX, gc::readFloat(squad, gc::squadFacingX));
    gc::writeFloat(squad, gc::squadOrderFacingY, gc::readFloat(squad, gc::squadFacingY));
    gc::writeByte(squad, gc::squadOrderIsQuiet, 1);        // the order queue is not cleared
    gc::writeInt(squad, gc::squadPendingOrderType, gc::pendingOrderMove);
    bridge::noteSquadRefilled(squad);
}


// `bringBackMember` adds a copy of `member` to `squad` at a free point next to the ship
// around `center`, and notes the squad in `MemberLists`. Returns false if no free point is found.
[[nodiscard]] bool bringBackMember(void *session,
                                   void *squad,
                                   const void *member,
                                   V2 center,
                                   PendingMemberLists_ &MemberLists) {

    const void *type = gc::readPointer(member, gc::entityType);
    const void *weapon = gc::readPointer(member, gc::entityWeapon);
    const void *weaponData = nullptr;
    if (weapon)
        weaponData = gc::readPointer(weapon, gc::weaponRecord);

    // The search starts on the side of `member`, and the new member faces away from the ship.
    float radius = gc::readFloat(type, gc::typeRadius);
    int terrainClass = gc::readByte(type, gc::typeTerrainClass);
    V2 toMember = vecSub(gc::readEntityPosition(member), center);
    float towardAngle = atan2(toMember.x, toMember.y);
    optional<tuple<V2, float>> freePoint =
        findFreePoint(session, center, towardAngle, radius, terrainClass);
    if (!freePoint)
        return false;
    auto [point, angle] = *freePoint;

    // The join raises the filled count too; without the restore, the lost count would not drop.
    int filledCount = gc::readByte(squad, gc::squadFilledCount);
    addMemberAt(session, squad, type, weaponData, point, angle);
    gc::writeByte(squad, gc::squadFilledCount, filledCount);

    // Noted before the list is sent, so that the client hook restores charges and selection.
    if (MemberLists.count < maxPendingMemberLists) {
        MemberLists.squadIds[MemberLists.count] = gc::readU16(squad, gc::squadId);
        MemberLists.count++;
    }
    gc::sendSquadMemberIds(squad, gc::readPointer(squad, gc::squadClient));
    mod::writeLog("dropship: reinforcement: 1 member back at (%.1f, %.1f)", point.x, point.y);
    repeatSquadOrder(squad);
    return true;
}


// `takePendingMemberList` removes `id` from the pending member lists `MemberLists`, and tells
// whether it was there. The last entry fills the gap, since the order does not matter.
bool takePendingMemberList(uint16_t id, PendingMemberLists_ &MemberLists) {
    for (int i = 0; i < MemberLists.count; i++) {
        if (MemberLists.squadIds[i] != id)
            continue;
        MemberLists.count--;
        MemberLists.squadIds[i] = MemberLists.squadIds[MemberLists.count];
        return true;
    }
    return false;
}


// `getMemberIntervalSec` returns the wait before the next member of a squad comes back,
// picked by the type of `member`: aircraft wait the longest, and infantry on foot the shortest.
double getMemberIntervalSec(const void *member) {
    const void *type = gc::readPointer(member, gc::entityType);
    if (drop::isAircraftType(type))
        return aircraftMemberIntervalSec;
    bool isFoot = gc::readInt(type, gc::typeMoverType) == gc::moverTypeFoot;
    double intervalSec = isFoot ? footMemberIntervalSec : vehicleMemberIntervalSec;
    return intervalSec;
}


// `updateMemberWait` updates the `MemberWait` of `squad` at game time `clockSec`, and tells
// whether it is over. Its length depends on the type of `member` (`getMemberIntervalSec`).
bool updateMemberWait(const void *squad,
                      const void *member,
                      double clockSec,
                      MemberWait_ &MemberWait) {

    auto [hitPointSum, fireTimeSum] = drop::sumCombatTotals(squad);

    // The restart after a gap denies a head start to a squad that left the range and came back.
    double unseenSec = clockSec - MemberWait.seenSec;
    bool isStale = unseenSec > timerResetSec || unseenSec < 0;
    bool isNewWait = MemberWait.squad != squad || isStale;
    if (isNewWait) {
        MemberWait.squad = squad;
        MemberWait.startSec = clockSec;
        MemberWait.seenSec = clockSec;
        MemberWait.combatSec = clockSec - drop::combatPauseSec;        // outside a combat pause
        MemberWait.hitPointSum = hitPointSum;
        MemberWait.fireTimeSum = fireTimeSum;
    }
    if (hitPointSum < MemberWait.hitPointSum || fireTimeSum > MemberWait.fireTimeSum)
        MemberWait.combatSec = clockSec;
    MemberWait.hitPointSum = hitPointSum;
    MemberWait.fireTimeSum = fireTimeSum;

    // Shots land seconds apart, and a pause only in updates with a hit would let the wait run.
    if (clockSec - MemberWait.combatSec < drop::combatPauseSec)
        MemberWait.startSec += clockSec - MemberWait.seenSec;
    MemberWait.seenSec = clockSec;

    bool isWaitOver = clockSec - MemberWait.startSec >= getMemberIntervalSec(member);
    return isWaitOver;
}


// `isReinforcingState` tells whether a squad in `state` can get members back: while it stands
// idle, moves, searches a route, attacks, or guards the dropship.
bool isReinforcingState(int state) {
    bool isMoving = state == gc::squadStateMoving || state == gc::squadStateSearching;
    bool isIdleOrAttacking = state == gc::squadStateIdle || state == gc::squadStateAttacking;
    bool isGuarding = state == gc::squadStateGuarding;
    bool isReinforcing = isIdleOrAttacking || isMoving || isGuarding;
    return isReinforcing;
}


// `hookSetControlledEntities` runs the client handler of squad member lists, then restores the
// charges and selection for a returning member: the server refills charges only for whole squads.
void __thiscall hookSetControlledEntities(void *clientSquad,
                                          void *gameInterface,
                                          void *message,
                                          const void *teamField) {

    uint16_t id = gc::readU16(clientSquad, gc::clientSquadId);
    if (!takePendingMemberList(id, PendingMemberLists)) {
        Orig.setControlledEntities(clientSquad, gameInterface, message, teamField);
        return;
    }
    // The game handler changes the charges and clears the selection.
    uint8_t charges[gc::clientSquadChargesBytes];
    uint8_t *squadCharges = gc::getFieldAddress(clientSquad, gc::clientSquadCharges);
    memcpy(charges, squadCharges, sizeof charges);
    bool isSelected = gc::readByte(clientSquad, gc::clientSquadIsSelected) != 0;
    Orig.setControlledEntities(clientSquad, gameInterface, message, teamField);
    memcpy(squadCharges, charges, sizeof charges);
    if (isSelected)
        gc::setSelected(clientSquad, true);
}

}        // --------------------- END namespace ---------------------


// `drop::installReinforceHook` hooks the client handler of squad member lists, and returns
// whether the hook is in place.
bool drop::installReinforceHook(api::InstallHookFunction installGameHook) {
    Orig.setControlledEntities = mod::installTypedHook<&hookSetControlledEntities>(
        installGameHook, gc::setControlledEntitiesAddress, gc::setControlledEntitiesStolenBytes);
    bool isInstalled = Orig.setControlledEntities != nullptr;
    return isInstalled;
}


// `drop::reinforceNear` updates the wait of each qualifying squad slot, and brings back a member
// once that wait is over. `center` is a game position in (x, height, y) order.
void drop::reinforceNear(void *session, const float *center, uint8_t team) {
    V2 centerPoint = V2{
        .x = center[0],
        .y = center[2],
    };
    double clockSec = gc::readGameClockSec();
    span squads = drop::getSessionSquads(session);
    for (int i = 0; i < gc::maxSquadSlots; i++) {
        // Only squads of the dropship team with a client (player squads) qualify.
        void *squad = squads[i];
        if (!squad || gc::readByte(squad, gc::squadTeam) != team ||
            !gc::readPointer(squad, gc::squadClient))
            continue;
        if (!isReinforcingState(gc::readInt(squad, gc::squadState)))
            continue;

        // A squad with no member left has none to copy, and a full squad needs none.
        int memberCount = ssize(gc::getSquadMembers(squad));
        int lostCount = gc::readByte(squad, gc::squadFilledCount) - memberCount;
        if (memberCount == 0 || lostCount <= 0)
            continue;

        // Without a free point, the wait is not restarted, and the next update tries again.
        const void *member = findMemberInRange(squad, centerPoint);
        if (!member)
            continue;
        bool isWaitOver = updateMemberWait(squad, member, clockSec, MemberWaits[i]);
        if (!isWaitOver)
            continue;
        if (bringBackMember(session, squad, member, centerPoint, PendingMemberLists))
            MemberWaits[i].startSec = clockSec;
    }
}
