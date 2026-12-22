// Run-over kills (`--crush`): a moving ground vehicle kills enemy foot units that touch it.
// Contacts are found in a hook on the game's unit physics and recorded; the recorded units
// are killed at the end of the frame, with the kill credited to the vehicle's squad.
//
// The hooked physics step (`gc::physicsAddress`) runs after each move, in both integrate
// functions (vehicles have their own). It pushes the unit out of every unit body that it
// overlaps, to 0.3 m apart, and takes away its speed toward that unit.
//
// `contactMarginM` widens the touch distance, because with the radii alone, the physics step
// pushed the units apart before they overlapped in nearly every contact. The physics step most
// likely tests larger bodies (TODO: confirm the radius that it reads at +0xc of the collision
// object).

#include "mod.h"
#include "gameplay.h"
#include "gc_entities.h"
#include "gc_movement.h"
#include "gc_squads.h"
#include "pathfinding.h"
#include "fast_math.h"

using namespace std;

namespace {

constexpr float minCrushSpeedMPerSec = 1.0f;        // slower vehicles kill nobody
constexpr float contactMarginM = 0.5f;              // added to the sum of both radii

// Copy of the unit values that the contact test needs, taken at the end of a frame.
struct CrushUnit_ {
    void *entity;              // only compared until `killRunOverUnits` finds it in its squad
    int squadSlotIndex;        // slot of the unit's squad in the game's squad list
    V2 position;
    float radiusM;
    float speedMPerSec;
    uint8_t team;              // `gc::isAlliedTeam` reads one team byte through a pointer
    bool canTakeDamage;        // whether the game damage function would hit the unit
    int squadId;               // squad id stored in the unit
    int squadClient;           // owning client of the squad, 0 when no player controls it
};

// Foot unit to kill at the end of the frame, with the killer values for the kill credit.
struct RunOver_ {
    void *footEntity;
    int squadSlotIndex;
    int killerSquadSlotIndex;
    int killerSquadId;
    int killerClient;
};

// Entry counts of `Vehicles`, `FootUnits`, and `RunOvers`.
struct CrushListLengths_ {
    int vehicleCount = 0;
    int footUnitCount = 0;
    int runOverCount = 0;
};

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::PhysicsFunction physics = nullptr;
};

constinit CrushListLengths_ CrushListLengths;
constinit Originals_ Orig;

// Units listed at the end of the previous frame, and run-overs found during the current frame.
constinit CrushUnit_ Vehicles[sim::maxUnits] = {};        // ground vehicles and hovercraft
constinit CrushUnit_ FootUnits[sim::maxUnits] = {};
constinit RunOver_ RunOvers[sim::maxUnits] = {};


// `readEntitySpeedMPerSec` returns the speed of a unit, from the velocity of its mover.
float readEntitySpeedMPerSec(const void *entity) {
    const void *mover = gc::readPointer(entity, gc::entityMover);
    V2 velocity = {
        .x = gc::readFloat(mover, gc::moverVelocityX),
        .y = gc::readFloat(mover, gc::moverVelocityY),
    };
    float speedMPerSec = vecLen(velocity);
    return speedMPerSec;
}


// `listCrushUnits` lists the vehicles (ground vehicles and hovercraft) and foot units of all
// squads for the contact tests of the next frame, with their counts in `CrushListLengths`.
void listCrushUnits(CrushListLengths_ &CrushListLengths,
                    span<CrushUnit_, sim::maxUnits> ListedVehicles,
                    span<CrushUnit_, sim::maxUnits> ListedFootUnits) {

    CrushListLengths.vehicleCount = 0;
    CrushListLengths.footUnitCount = 0;
    bool isDamageLimited = gc::isDamageLimited();
    for (int i = 0; i < sim::maxSquads; i++) {
        const void *squad = bridge::getGameSquad(i);
        if (!squad)
            continue;

        // Only the units that the game damage function would hit can be run over.
        uint8_t team = gc::readByte(squad, gc::squadTeam);
        int client = gc::readInt(squad, gc::squadClient);
        bool canSquadTakeDamage = !isDamageLimited || gc::isComputerSquad(squad);
        for (void *entity : gc::getSquadMembers(squad)) {
            if (!gc::isOnGround(entity))
                continue;
            int moverType = gc::readMoverType(entity);
            bool isFootUnit = moverType == gc::moverTypeFoot;
            bool isVehicle = gc::isVehicleMoverType(moverType);
            bool isVulnerable = gc::readByte(entity, gc::entityIsInvulnerable) == 0;

            CrushUnit_ Unit = CrushUnit_{
                .entity = entity,
                .squadSlotIndex = i,
                .position = gc::readEntityPosition(entity),
                .radiusM = gc::readFloat(entity, gc::entityRadius),
                .speedMPerSec = readEntitySpeedMPerSec(entity),
                .team = team,
                .canTakeDamage = canSquadTakeDamage && isVulnerable,
                .squadId = gc::readU16(entity, gc::entitySquadId),
                .squadClient = client,
            };

            // Units beyond `maxUnits` in a list, and other mover types, are left out.
            if (isVehicle && CrushListLengths.vehicleCount < sim::maxUnits) {
                ListedVehicles[CrushListLengths.vehicleCount] = Unit;
                CrushListLengths.vehicleCount++;
            } else if (isFootUnit && CrushListLengths.footUnitCount < sim::maxUnits) {
                ListedFootUnits[CrushListLengths.footUnitCount] = Unit;
                CrushListLengths.footUnitCount++;
            }
        }
    }
}


// `findCrushUnit` returns the index of a unit in a crush unit list, or -1 when it is not
// listed.
int findCrushUnit(span<const CrushUnit_> Units, const void *entity) {
    for (int i = 0; i < ssize(Units); i++) {
        if (Units[i].entity == entity)
            return i;
    }
    return -1;
}


// `isRunningOver` tells whether a fast enough vehicle closer than both radii plus
// `contactMarginM` kills a foot unit that can take damage and is not allied.
bool isRunningOver(const CrushUnit_ &Vehicle, const CrushUnit_ &FootUnit) {
    float touchDistM = Vehicle.radiusM + FootUnit.radiusM + contactMarginM;
    float dist2 = vecLenSquared(vecSub(FootUnit.position, Vehicle.position));
    bool isTouching = dist2 < squared(touchDistM);
    bool isFastEnough = Vehicle.speedMPerSec >= minCrushSpeedMPerSec;
    if (!isTouching || !isFastEnough || !FootUnit.canTakeDamage)
        return false;

    bool isEnemy = !gc::isAlliedTeam(&Vehicle.team, &FootUnit.team);
    return isEnemy;
}


// `addRunOver` adds the run-over of `FootUnit` by `Vehicle` to `RecordedRunOvers`, once per foot
// unit: the kill is credited to the first vehicle that touches it.
void addRunOver(const CrushUnit_ &FootUnit,
                const CrushUnit_ &Vehicle,
                span<RunOver_, sim::maxUnits> RecordedRunOvers,
                int &recordedCount) {

    // No bounds check: at most `maxUnits` foot units are listed, and each is added once.
    for (int i = 0; i < recordedCount; i++) {
        if (RecordedRunOvers[i].footEntity == FootUnit.entity)
            return;
    }
    RecordedRunOvers[recordedCount] = RunOver_{
        .footEntity = FootUnit.entity,
        .squadSlotIndex = FootUnit.squadSlotIndex,
        .killerSquadSlotIndex = Vehicle.squadSlotIndex,
        .killerSquadId = Vehicle.squadId,
        .killerClient = Vehicle.squadClient,
    };
    recordedCount++;
}


// `recordRunOvers` records the run-overs between the unit that has just moved, at its current
// position and speed, and the units of the other kind listed at the end of the previous frame.
void recordRunOvers(const void *entity,
                    span<const CrushUnit_> ListedVehicles,
                    span<const CrushUnit_> ListedFootUnits,
                    span<RunOver_, sim::maxUnits> RecordedRunOvers,
                    int &recordedCount) {

    // The copy of the listed unit holds the current position and speed of the moved unit.
    int vehicleIndex = findCrushUnit(ListedVehicles, entity);
    if (vehicleIndex >= 0) {
        CrushUnit_ Vehicle = ListedVehicles[vehicleIndex];
        Vehicle.position = gc::readEntityPosition(entity);
        Vehicle.speedMPerSec = readEntitySpeedMPerSec(entity);
        for (const CrushUnit_ &FootUnit : ListedFootUnits) {
            if (isRunningOver(Vehicle, FootUnit))
                addRunOver(FootUnit, Vehicle, RecordedRunOvers, recordedCount);
        }
        return;
    }
    // Moved foot unit; units in neither list are not tested.
    int footIndex = findCrushUnit(ListedFootUnits, entity);
    if (footIndex < 0)
        return;
    CrushUnit_ FootUnit = ListedFootUnits[footIndex];
    FootUnit.position = gc::readEntityPosition(entity);
    for (const CrushUnit_ &Vehicle : ListedVehicles) {
        if (isRunningOver(Vehicle, FootUnit))
            addRunOver(FootUnit, Vehicle, RecordedRunOvers, recordedCount);
    }
}


// `hookPhysics` tests the moved unit for run-overs before the game physics step, which would push
// the bodies apart and take the vehicle speed away.
uint8_t __thiscall hookPhysics(void *mover, void *startPos) {
    if (CrushListLengths.vehicleCount > 0 && CrushListLengths.footUnitCount > 0) {
        const void *entity = gc::readPointer(mover, gc::moverEntity);
        span<const CrushUnit_> ListedVehicles(Vehicles, CrushListLengths.vehicleCount);
        span<const CrushUnit_> ListedFootUnits(FootUnits, CrushListLengths.footUnitCount);
        recordRunOvers(entity, ListedVehicles, ListedFootUnits, RunOvers,
                       CrushListLengths.runOverCount);
    }
    uint8_t result = Orig.physics(mover, startPos);
    return result;
}


// `isSquadMember` tells whether a unit is still in the member list of the squad in a slot.
bool isSquadMember(const void *entity, int slotIndex) {
    const void *squad = bridge::getGameSquad(slotIndex);
    if (!squad)
        return false;
    for (const void *member : gc::getSquadMembers(squad)) {
        if (member == entity)
            return true;
    }
    return false;
}


// `killRunOverUnits` kills the foot units in `RecordedRunOvers` with the game's kill function,
// after writing the killer fields that the game reads for the kill credit, and empties the list.
void killRunOverUnits(span<const RunOver_, sim::maxUnits> RecordedRunOvers, int &recordedCount) {
    for (const RunOver_ &RunOver : RecordedRunOvers.first(recordedCount)) {
        // A unit that died in the current frame may have left its squad, which may be gone too.
        bool isMember = isSquadMember(RunOver.footEntity, RunOver.squadSlotIndex);
        if (!isMember || gc::readByte(RunOver.footEntity, gc::entityIsAlive) == 0)
            continue;

        uint16_t *killerSquadIdField =
            gc::getFieldAddress(RunOver.footEntity, gc::entityKillerSquadId);
        *killerSquadIdField = static_cast<uint16_t>(RunOver.killerSquadId);
        gc::writeInt(RunOver.footEntity, gc::entityKillerClient, RunOver.killerClient);
        gc::killEntity(RunOver.footEntity, gc::isDeathEffectShown);
        mod::writeLog("crush: a unit of the squad in slot %d was run over by the one in slot %d",
                      RunOver.squadSlotIndex, RunOver.killerSquadSlotIndex);
    }
    recordedCount = 0;
}

}        // --------------------- END namespace ---------------------


// `crush::noteFrame` kills the units run over during the current frame, then lists the units for
// the next frame. While `isActive` is false, it clears the lists, and no tests run.
void crush::noteFrame(bool isActive) {
    if (!isActive) {
        CrushListLengths = {};
        return;
    }
    // A kill can delete the squad of the unit, and no squad update runs at the frame end.
    killRunOverUnits(RunOvers, CrushListLengths.runOverCount);
    listCrushUnits(CrushListLengths, Vehicles, FootUnits);
}


// `crush::installHook` hooks the game physics step, also while the run-over kills are off. The
// hook then tests no contacts, because `crush::noteFrame` clears the unit lists.
void crush::installHook(api::InstallHookFunction installGameHook) {
    Orig.physics = mod::installTypedHook<&hookPhysics>(installGameHook, gc::physicsAddress,
                                                       gc::physicsStolenBytes);
    if (!Orig.physics)
        mod::writeLog("crush: hook of the unit physics failed: no run-over kills");
}
