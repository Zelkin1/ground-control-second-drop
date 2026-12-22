// This file adds healing near called dropships (part of the `dropship_reinforce` setting).
// Command APCs have the `healer` key in their entity file, and they no longer heal. Instead,
// each standing called dropship heals the damaged units of allied squads around it once per
// second, and the clients draw a heal ray to each healed unit. A client hook also clears the
// hurt smoke of healed aircraft.
//
// The gc.exe addresses, the stolen byte counts of the hooks, and the byte offsets inside game
// objects are in the gc_*.h headers (mod/game/).
#include <algorithm>
#include <cfloat>
#include <cstdint>

#include "mod.h"
#include "dropship.h"
#include "fast_math.h"
#include "gc_dropships.h"
#include "gc_sessions.h"
#include "gc_entities.h"
#include "gc_drawing.h"
#include "settings.h"

using namespace std;

namespace {

// Aircraft models have `STAND` and `HURT`, with smoke, but no `UNHURT`.
constexpr const char *aircraftUnhurtAnimation = "STAND";
constexpr double healIntervalSec = 1.0;        // period of the heal rounds, as the game healer
constexpr int healHitPoints = 100;             // per unit and round, as the game healer
constexpr int maxHealRays = 64;                // per dropship and round; chosen
// A damage record that no heal round has updated for this time starts over.
constexpr double damageRecordResetSec = 2 * healIntervalSec;

// Damage record of one squad slot; clocks are game clock times in seconds.
struct SquadDamage_ {
    const void *squad;         // squad that owns the record; a new squad in the slot resets it
    int hitPointSum;           // summed member hit points after the most recent round
    double seenSec;            // most recent round that updated the record
    double combatSec;          // most recent loss of hit points or shot of a member
    double fireTimeSum;        // summed next fire times of the members after that round
};

// Heal rays of one called dropship in the current round: game healer objects.
struct HealRays_ {
    void *landedDropship;           // owner of the rays; `nullptr` while it is not found
    void *rays[maxHealRays];        // found in the special objects, then created
    int rayCount;
    int usedRayCount;        // rays pointed at a unit in the current round
};

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::SpecialObjectUpdateFunction healerUpdate = nullptr;
    gc::SetPowerFunction setPower = nullptr;
};

constinit Originals_ Orig;
// One damage record per server squad slot, at the same index.
constinit SquadDamage_ SquadsDamage[gc::maxSquadSlots] = {};

// The log notes only the first Command APC heal that the mod skips.
constinit bool HasLoggedCommandApcSkip = false;
// Game clock time at the start of the current heal round.
constinit double HealRoundStartSec = 0;


// `hookHealerUpdate` skips the healer update of living Command APCs, whose entity has a mover,
// while `dropship_reinforce` is on; the repair station, a building, still heals.
bool __thiscall hookHealerUpdate(void *healer) {
    const void *entity = gc::readPointer(healer, gc::healerEntity);

    // For a dead entity, the game update runs, so that the container deletes the healer.
    bool hasMover = gc::readPointer(entity, gc::entityMover) != nullptr;
    bool isLivingCommandApc = hasMover && (gc::readByte(entity, gc::entityIsAlive) != 0);
    if (!isLivingCommandApc || !settings::getConfig().areCalledDropshipsOn) {
        bool isHealerKept = Orig.healerUpdate(healer);
        return isHealerKept;
    }

    if (!HasLoggedCommandApcSkip) {
        mod::writeLog("dropship: heal: a Command APC heals no unit");
        HasLoggedCommandApcSkip = true;
    }
    return true;
}


// `startModelAnimation` starts the animation `animationName` of a client model.
void startModelAnimation(void *model, const char *animationName) {
    gc::GameString_ Name;
    gc::makeGameString(Name, animationName);
    gc::startAnimation(model, &Name);
    gc::freeGameString(Name);
}


// `hookSetPower` runs the hit point setter, and starts `STAND` for an aircraft rising above half
// its hit points: the setter starts `UNHURT` to remove the smoke, but aircraft models lack it.
uint32_t __thiscall hookSetPower(void *clientEntity, int hitPoints) {
    int oldHitPoints = gc::readI16(clientEntity, gc::clientEntityHitPoints);
    uint32_t result = Orig.setPower(clientEntity, hitPoints);
    void *model = gc::readPointer(clientEntity, gc::clientEntityModel);

    // With `dropship_reinforce` off, the setter runs alone, as in the base game.
    const void *type = gc::readPointer(clientEntity, gc::clientEntityType);
    if (!settings::getConfig().areCalledDropshipsOn || !model || !drop::isAircraftType(type))
        return result;

    int maxHitPoints = gc::readI16(clientEntity, gc::clientEntityMaxHitPoints);
    float hurtHitPoints = maxHitPoints * gc::hurtHitPointFraction;
    int newHitPoints = gc::readI16(clientEntity, gc::clientEntityHitPoints);

    // Hit points of 0 or less before the setter call mark a new client entity, not a heal.
    bool wasHurt = oldHitPoints > 0 && oldHitPoints <= hurtHitPoints;
    if (wasHurt && newHitPoints > hurtHitPoints)
        startModelAnimation(model, aircraftUnhurtAnimation);
    return result;
}


// `findLandedDropship` returns the living landed dropship at `center`, or null, from the building
// lists, because a ship called under an older core has no heal ray that leads to it.
void *findLandedDropship(const void *session, V2 center) {
    for (int relativeOffset : {gc::unarmedFixedEntityList, gc::armedFixedEntityList}) {
        int offset = gc::serverSessionEntityLists + relativeOffset;
        const void *node = gc::readPointer(session, offset);
        while (node) {
            void *entity = gc::readPointer(node, gc::nodeObject);
            node = gc::readPointer(node, gc::nodeNext);
            bool isOnSpot = drop::isSameSpot(gc::readEntityPosition(entity), center);
            if (isOnSpot && (gc::readByte(entity, gc::entityIsAlive) != 0))
                return entity;
        }
    }
    return nullptr;
}


// `createHealRay` adds to the special objects a game healer owned by `dropship`, with an inert
// collision object (flags 0x20, no owner), and returns it; the clients draw it as a heal ray.
void *createHealRay(void *dropship) {
    void *ray = gc::allocateMemory(gc::healerBytes);
    gc::constructHealer(ray, dropship, gc::gameHealRangeM, 0);

    // The game update never heals with this wait, but deletes the ray with its dropship.
    gc::writeFloat(ray, gc::healerHealWaitSec, FLT_MAX);
    void *container = gc::getSpecialObjectContainer();
    gc::addSpecialObject(container, ray);
    return ray;
}


// `findHealRays` returns, up to `maxHealRays`, the heal rays of the called dropship at `center`
// from the special objects, which hold them also after a core reload.
HealRays_ findHealRays(V2 center) {
    HealRays_ HealRays = {};
    const void *container = gc::getSpecialObjectContainer();
    const void *node = gc::readPointer(container, gc::containerFirstNode);
    while (node && HealRays.rayCount < maxHealRays) {
        void *object = gc::readPointer(node, gc::nodeObject);
        node = gc::readPointer(node, gc::nodeNext);
        if (!gc::hasVtable(object, gc::healerVtableAddress))
            continue;

        // An entity with a mover is a Command APC on the spot; the landed dropship is a building.
        void *entity = gc::readPointer(object, gc::healerEntity);
        bool isOnSpot = drop::isSameSpot(gc::readEntityPosition(entity), center);
        if (!isOnSpot || gc::readPointer(entity, gc::entityMover))
            continue;
        HealRays.landedDropship = entity;
        HealRays.rays[HealRays.rayCount] = object;
        HealRays.rayCount++;
    }
    return HealRays;
}


// `showHealRay` points the next unused heal ray at `member`, or a new one, and sends it to the
// clients; past `maxHealRays` in a round, or without a landed dropship, it shows none.
void showHealRay(void *session, HealRays_ &HealRays, V2 center, const void *member) {
    if (HealRays.usedRayCount == maxHealRays)
        return;
    if (HealRays.usedRayCount == HealRays.rayCount) {
        if (!HealRays.landedDropship)
            HealRays.landedDropship = findLandedDropship(session, center);
        if (!HealRays.landedDropship)
            return;
        HealRays.rays[HealRays.rayCount] = createHealRay(HealRays.landedDropship);
        HealRays.rayCount++;
    }
    void *ray = HealRays.rays[HealRays.usedRayCount];
    HealRays.usedRayCount++;

    // The client draws one line per healer object; each healed unit needs its own ray.
    uint16_t *healedIdField = gc::getFieldAddress(ray, gc::healerHealedId);
    *healedIdField = gc::readU16(member, gc::entityId);
    gc::sendSpecialObject(session, ray);
}


// `updateSquadDamage` stores in `SquadDamage` the hit point and next fire time sums of `squad`,
// and as its combat clock the game clock `clockSec` when the squad lost hit points or fired.
void updateSquadDamage(const void *squad, double clockSec, SquadDamage_ &SquadDamage) {
    auto [hitPointSum, fireTimeSum] = drop::sumCombatTotals(squad);
    double unseenSec = clockSec - SquadDamage.seenSec;
    bool isStale = unseenSec > damageRecordResetSec || unseenSec < 0;

    // Sums stored for another squad, or at an unrelated clock, start no combat pause.
    if (SquadDamage.squad != squad || isStale) {
        SquadDamage.squad = squad;
        SquadDamage.combatSec = clockSec - drop::combatPauseSec;
    } else if (hitPointSum < SquadDamage.hitPointSum || fireTimeSum > SquadDamage.fireTimeSum) {
        SquadDamage.combatSec = clockSec;
    }
    SquadDamage.hitPointSum = hitPointSum;
    SquadDamage.fireTimeSum = fireTimeSum;
    SquadDamage.seenSec = clockSec;
}


// `healMember` heals a damaged `member` in range of `center` by `healHitPoints`, up to full,
// and sends its hit points to the clients. Returns whether it healed it.
bool healMember(void *session, void *member, V2 center) {
    int16_t *hitPointsField =
        static_cast<int16_t *>(gc::getFieldAddress(member, gc::entityHitPoints));
    int maxHitPoints = gc::readI16(member, gc::entityMaxHitPoints);
    if (*hitPointsField >= maxHitPoints)
        return false;

    V2 offset = vecSub(gc::readEntityPosition(member), center);
    bool isAircraft = drop::isAircraftType(gc::readPointer(member, gc::entityType));
    float rangeM = isAircraft ? drop::aircraftRangeM : drop::groundRangeM;
    if (vecLenSquared(offset) > squared(rangeM))
        return false;

    int healedHitPoints = min(*hitPointsField + healHitPoints, maxHitPoints);
    *hitPointsField = static_cast<int16_t>(healedHitPoints);
    gc::sendHitPoints(session, gc::getFieldAddress(member, gc::entityTeam),
                      gc::readU16(member, gc::entityId), healedHitPoints);
    return true;
}

}        // --------------------- END namespace ---------------------


// `drop::healNear` skips the allied squads in combat and heals the members of the others, with
// one heal ray per healed member. `center` is a game position, in (x, height, y) order.
void drop::healNear(void *session, const float *center, uint8_t team) {
    double clockSec = gc::readGameClockSec();

    // A clock below the round start comes from a mission restart or a saved game load.
    bool isDue = clockSec - HealRoundStartSec >= healIntervalSec || clockSec < HealRoundStartSec;

    // All called dropships update in the same frame, with the same clock, and heal in one round.
    if (clockSec != HealRoundStartSec && !isDue)
        return;

    HealRoundStartSec = clockSec;

    // Each dropship heals on its own; two ships near one unit both heal it.
    V2 centerPoint = V2{
        .x = center[0],
        .y = center[2],
    };
    HealRays_ HealRays = findHealRays(centerPoint);
    int healedCount = 0;
    span squads = drop::getSessionSquads(session);
    for (int i = 0; i < gc::maxSquadSlots; i++) {
        const void *squad = squads[i];
        if (!squad || !gc::isAlliedTeam(gc::getSquadTeamField(squad), &team))
            continue;
        updateSquadDamage(squad, clockSec, SquadsDamage[i]);
        bool isInCombat = clockSec - SquadsDamage[i].combatSec < drop::combatPauseSec;
        if (isInCombat)
            continue;

        for (void *member : gc::getSquadMembers(squad)) {
            if (!healMember(session, member, centerPoint))
                continue;
            showHealRay(session, HealRays, centerPoint, member);
            healedCount++;
        }
        // Without the healed hit points, the next round would miss damage smaller than this heal.
        SquadsDamage[i].hitPointSum = get<0>(drop::sumCombatTotals(squad));
    }
    if (healedCount > 0)
        mod::writeLog("dropship: heal: %d units healed near (%.1f, %.1f), %d heal rays",
                      healedCount, center[0], center[2], HealRays.usedRayCount);
}


// `drop::installHealHooks` hooks the healer update and the client hit points, also while
// `dropship_reinforce` is off. Each failed hook is logged, and only its change is skipped.
void drop::installHealHooks(api::InstallHookFunction installGameHook) {
    Orig.healerUpdate = mod::installTypedHook<&hookHealerUpdate>(
        installGameHook, gc::healerUpdateAddress, gc::healerUpdateStolenBytes);
    if (!Orig.healerUpdate)
        mod::writeLog("dropship: hook of the healer update failed: Command APCs still heal");
    Orig.setPower = mod::installTypedHook<&hookSetPower>(installGameHook, gc::setPowerAddress,
                                                         gc::setPowerStolenBytes);
    if (!Orig.setPower)
        mod::writeLog("dropship: hook of the client hit points failed: the smoke of healed "
                      "aircraft is not removed");
}
