// This file handles the server side of the dropship call. The ship of a called dropship does
// not take off. Once it lands, the server creates its landed dropship; this building gives it hit
// points (see `dropship.h`). While the dropship stands, it can bring lost squad members back
// and heal units, and once it is destroyed, the server marks it for removal. The dropship timer
// holds the state of each called dropship as one of the marks of `dropship.h`.
//
// Across a core reload, the landed dropship spots are rebuilt from the server dropships, and the
// blocked-disc table, which the core unload empties, is copied to the process heap.
//
// The gc.exe addresses, the stolen byte counts of the hooks, and the server dropship offsets are
// in the gc_*.h headers (mod/game/).

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <tuple>
#include <windows.h>

#include "mod.h"
#include "gameplay.h"
#include "pathfinding.h"
#include "dropship.h"
#include "gc_dropships.h"
#include "gc_sessions.h"
#include "gc_entities.h"

using namespace std;

namespace {

// Building type of the landed dropship; the game finds it by its file name.
constexpr const char *landedDropshipType = "building_cc_dropship";
constexpr int maxLandedDropships = 32;        // spots recorded for `drop::isLanded`; chosen
// Bound of the squad ids that `findPlayerClient` searches. TODO: confirm that ids stay below.
constexpr int squadIdLimit = 1024;
// Address of the disc table copy as text, across a core reload, and its buffer size.
constexpr const char *keptDiscsVariable = "GCSD_KEPT_DISCS";
constexpr int addressTextSize = 32;

// Type and ground center of a landed dropship that the server created.
struct LandedDropshipSpot_ {
    const void *type;
    V2 center;
};

// Copy of the blocked-disc table in the process heap, kept across a core reload.
struct KeptDiscTable_ {
    int byteCount;        // table size in the core that made the copy
    std::byte bytes[];
};

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::SpecialObjectUpdateFunction serverDropshipUpdate = nullptr;
    gc::EntityDieFunction entityDie = nullptr;
};

constinit Originals_ Orig;
// Ring buffer of landed dropship spots; the oldest spot is replaced once it is full.
constinit LandedDropshipSpot_ Spots[maxLandedDropships] = {};

constinit int NextSpotIndex = 0;        // slot of `Spots` that the next spot overwrites
// Whether called dropships bring lost squad members back; their heal has no switch.
constinit bool IsReinforcementActive = false;


// `findPlayerClient` returns the client that controls the first owned squad of `team` in the
// server `session`, or 0 if no player controls a squad of that team.
uint32_t findPlayerClient(void *session, uint8_t team) {
    for (int i = 0; i < squadIdLimit; i++) {
        const void *squad = gc::findServerSquad(session, i);
        if (!squad || gc::readByte(squad, gc::squadTeam) != team)
            continue;
        uint32_t client = gc::readU32(squad, gc::squadClient);
        if (client != 0)
            return client;
    }
    return 0;
}


// `findLandedDropshipType` returns the building type of the landed dropship, or null if the
// game does not know it.
void *findLandedDropshipType() {
    gc::GameString_ Name;
    gc::makeGameString(Name, landedDropshipType);

    // The game function destroys `Name`; freeing it here too would free it twice.
    void *type = gc::findEntityType(Name);
    return type;
}


// `recordLandedSpot` stores the building type and the ground point of a called dropship at
// `nextIndex` in the ring buffer `LandedSpots`, in place of the oldest spot once it is full.
void recordLandedSpot(const void *type,
                      const void *dropship,
                      span<LandedDropshipSpot_, maxLandedDropships> LandedSpots,
                      int &nextIndex) {

    const float *position = gc::getFieldAddress(dropship, gc::serverDropshipPosition);
    V2 center = V2{
        .x = position[0],
        .y = position[2],
    };
    LandedSpots[nextIndex] = LandedDropshipSpot_{
        .type = type,
        .center = center,
    };
    nextIndex = (nextIndex + 1) % maxLandedDropships;
}


// `createLandedDropship` creates the building under a called dropship that just landed, owned by
// a player of its team. The client model hook hides the building model at the recorded spot.
void createLandedDropship(const void *dropship,
                          span<LandedDropshipSpot_, maxLandedDropships> LandedSpots,
                          int &nextIndex) {

    void *type = findLandedDropshipType();
    if (!type) {
        mod::writeLog("dropship: call: entity type %s not found", landedDropshipType);
        return;
    }
    // The spot is recorded before the entity exists, because in single player the client could
    // create its entity and model while the server still creates the building.
    recordLandedSpot(type, dropship, LandedSpots, nextIndex);

    const float *position = gc::getFieldAddress(dropship, gc::serverDropshipPosition);
    void *session = gc::findServerSession();
    uint8_t team = gc::readByte(dropship, gc::serverDropshipTeam);
    float direction = gc::readFloat(dropship, gc::serverDropshipDirection);
    uint32_t owner = findPlayerClient(session, team);

    // The final argument makes the game send the building to the clients.
    gc::GameString_ Name;
    gc::makeGameString(Name, gc::calledDropshipName);
    void *entity = gc::createEntity(session, owner, gc::noSquadId, type, position, &team, nullptr,
                                    direction, Name, true);
    gc::freeGameString(Name);
    mod::writeLog("dropship: call: landed dropship at (%.1f, %.1f) %s, team %d, owner %#x",
                  position[0], position[2], entity ? "created" : "not created", team, owner);
}


// `hookServerDropshipUpdate` moves called dropships through the states of the dropship timer, and
// returns false to remove one; the game updates the other dropships.
bool __thiscall hookServerDropshipUpdate(void *dropship) {
    if (!gc::isCalledServerDropship(dropship))
        return Orig.serverDropshipUpdate(dropship);

    // The game update would place squads and take off; the landed ship blocks later landings.
    float timer = gc::readFloat(dropship, gc::serverDropshipTimer);
    const float *position = gc::getFieldAddress(dropship, gc::serverDropshipPosition);
    if (timer == drop::touchdownMark) {
        createLandedDropship(dropship, Spots, NextSpotIndex);
        gc::writeFloat(dropship, gc::serverDropshipTimer, drop::standingMark);
    } else if (timer == drop::standingMark) {
        uint8_t team = gc::readByte(dropship, gc::serverDropshipTeam);
        void *session = gc::findServerSession();
        if (IsReinforcementActive)
            drop::reinforceNear(session, position, team);
        drop::healNear(session, position, team);
    } else if (timer == drop::removedMark) {
        mod::writeLog("dropship: call: dropship at (%.1f, %.1f) removed", position[0],
                      position[2]);
        return false;
    }
    return true;
}


// `markDestroyedDropship` marks the called dropship of a landed dropship `entity` as destroyed,
// and unblocks the ground disc under it; other entities, even on its spot, change nothing.
void markDestroyedDropship(const void *entity) {
    V2 point = gc::readEntityPosition(entity);
    const void *container = gc::getSpecialObjectContainer();
    const void *node = gc::readPointer(container, gc::containerFirstNode);
    while (node) {
        void *dropship = gc::readPointer(node, gc::nodeObject);
        node = gc::readPointer(node, gc::nodeNext);
        if (!gc::isCalledServerDropship(dropship))
            continue;
        if (gc::readFloat(dropship, gc::serverDropshipTimer) != drop::standingMark)
            continue;

        const float *position = gc::getFieldAddress(dropship, gc::serverDropshipPosition);
        V2 shipCenter = V2{
            .x = position[0],
            .y = position[2],
        };
        if (!drop::isSameSpot(point, shipCenter))
            continue;

        // No other dropship stands on the same spot, so that another entity there ends the search.
        if (gc::readPointer(entity, gc::entityType) != findLandedDropshipType())
            return;

        gc::writeFloat(dropship, gc::serverDropshipTimer, drop::destroyedMark);

        // The disc record of a ship called before the most recent map load was cleared.
        bool isUnblocked = maps::unblockMapDisc(shipCenter);
        const char *state = isUnblocked ? "free again" : "still blocked";
        mod::writeLog("dropship: call: dropship at (%.1f, %.1f) destroyed, ground %s",
                      shipCenter.x, shipCenter.y, state);
        return;
    }
}


// `hookEntityDie` checks whether a dying server entity is a landed dropship, only while it is
// alive, so that a second death call does not count (TODO: confirm such calls).
void __thiscall hookEntityDie(void *entity, int isShown) {
    if (gc::readByte(entity, gc::entityIsAlive) != 0)
        markDestroyedDropship(entity);
    Orig.entityDie(entity, isShown);
}


// `restoreLandedSpots` rebuilds the landed dropship spots after a core reload, so that the ships
// called before it leave no wreck and accept the guard order.
void restoreLandedSpots(span<LandedDropshipSpot_, maxLandedDropships> LandedSpots,
                        int &nextIndex) {

    void *type = nullptr;
    int restoredCount = 0;
    const void *container = gc::getSpecialObjectContainer();
    const void *node = gc::readPointer(container, gc::containerFirstNode);

    // Spots past the size of the ring buffer would replace the first ones.
    while (node && restoredCount < maxLandedDropships) {
        const void *dropship = gc::readPointer(node, gc::nodeObject);
        node = gc::readPointer(node, gc::nodeNext);
        if (!gc::isCalledServerDropship(dropship))
            continue;
        float timer = gc::readFloat(dropship, gc::serverDropshipTimer);
        if (timer != drop::standingMark && timer != drop::destroyedMark)
            continue;

        // A core load in the menus must not look up the entity type (TODO: confirm why).
        if (!type)
            type = findLandedDropshipType();
        if (!type)
            return;
        recordLandedSpot(type, dropship, LandedSpots, nextIndex);
        restoredCount++;
    }
    if (restoredCount > 0)
        mod::writeLog("dropship: call: %d landed dropships found after the core load",
                      restoredCount);
}

}        // --------------------- END namespace ---------------------


optional<tuple<V2, uint8_t>> drop::findStanding(V2 point) {
    constexpr float radius2 = squared(drop::calledDropshipObstacleM);
    const void *container = gc::getSpecialObjectContainer();
    const void *node = gc::readPointer(container, gc::containerFirstNode);
    while (node) {
        const void *dropship = gc::readPointer(node, gc::nodeObject);
        node = gc::readPointer(node, gc::nodeNext);
        if (!gc::isCalledServerDropship(dropship))
            continue;
        if (gc::readFloat(dropship, gc::serverDropshipTimer) != drop::standingMark)
            continue;
        const float *position = gc::getFieldAddress(dropship, gc::serverDropshipPosition);
        V2 shipCenter = V2{
            .x = position[0],
            .y = position[2],
        };
        if (vecLenSquared(vecSub(point, shipCenter)) > radius2)
            continue;
        uint8_t team = gc::readByte(dropship, gc::serverDropshipTeam);
        return tuple{shipCenter, team};
    }
    return nullopt;
}


void *drop::findCalledServerShip(int id) {
    const void *container = gc::getSpecialObjectContainer();
    const void *node = gc::readPointer(container, gc::containerFirstNode);
    while (node) {
        void *object = gc::readPointer(node, gc::nodeObject);
        bool isSameId = gc::readU16(object, gc::specialObjectId) == id;
        if (isSameId && gc::isCalledServerDropship(object))
            return object;

        // Ids are unique; the object with this id is not a called dropship.
        if (isSameId)
            return nullptr;
        node = gc::readPointer(node, gc::nodeNext);
    }
    return nullptr;
}


bool drop::isLanded(const void *type, const float *position) {
    V2 point = V2{
        .x = position[0],
        .y = position[2],
    };

    for (const LandedDropshipSpot_ &Spot : Spots) {
        // Unused slots have a null type; it must not match an entity without a type.
        if (!Spot.type || Spot.type != type)
            continue;
        if (drop::isSameSpot(point, Spot.center))
            return true;
    }
    return false;
}


// `drop::storeBlockedDiscs` copies the blocked-disc table, which the core unload empties, to the
// process heap, with its address in the `GCSD_KEPT_DISCS` environment variable.
void drop::storeBlockedDiscs() {
    // Without a map, the copy would be restored at the next map load, into another grid.
    if (maps::getMapName()[0] == 0)
        return;

    span<std::byte> table = maps::getBlockedDiscTable();
    void *allocation = HeapAlloc(GetProcessHeap(), 0, sizeof(KeptDiscTable_) + table.size());
    auto Copy = static_cast<KeptDiscTable_ *>(allocation);
    if (!Copy) {
        mod::writeLog("dropship: call: no memory to keep the blocked ground records across the "
                      "core reload");
        return;
    }
    Copy->byteCount = ssize(table);
    memcpy(Copy->bytes, table.data(), table.size());

    // The address is stored as text, since environment variables hold strings.
    char text[addressTextSize];
    snprintf(text, sizeof text, "%p", static_cast<void *>(Copy));
    SetEnvironmentVariableA(keptDiscsVariable, text);
}


// `drop::restoreBlockedDiscs` moves the copy left by `drop::storeBlockedDiscs` into the table that
// `bridge::noteMapLoaded` cleared, and frees it; only the first call after a reload finds one.
void drop::restoreBlockedDiscs() {
    char text[addressTextSize];
    int length = static_cast<int>(GetEnvironmentVariableA(keptDiscsVariable, text, sizeof text));
    if (length == 0 || length >= addressTextSize)
        return;

    // Cleared first, so that a later map load cannot find the address of the freed copy.
    SetEnvironmentVariableA(keptDiscsVariable, nullptr);
    void *address = nullptr;
    if (sscanf(text, "%p", &address) != 1 || !address)
        return;
    auto Copy = static_cast<KeptDiscTable_ *>(address);

    // A copy from a core built with another table layout would be misread; it is dropped.
    span<std::byte> table = maps::getBlockedDiscTable();
    bool isSameLayout = Copy->byteCount == ssize(table);
    if (isSameLayout)
        memcpy(table.data(), Copy->bytes, table.size());
    HeapFree(GetProcessHeap(), 0, Copy);
    mod::writeLog("dropship: call: blocked ground records %s after the core load",
                  isSameLayout ? "restored" : "dropped (other layout)");
}


bool drop::installServerHooks(api::InstallHookFunction installGameHook, bool isReinforcementOn) {
    IsReinforcementActive = isReinforcementOn;
    restoreLandedSpots(Spots, NextSpotIndex);
    Orig.serverDropshipUpdate = mod::installTypedHook<&hookServerDropshipUpdate>(
        installGameHook, gc::serverDropshipUpdateAddress, gc::serverDropshipUpdateStolenBytes);
    if (!Orig.serverDropshipUpdate) {
        mod::writeLog("dropship: hook of the server dropship update failed: no dropship call");
        return false;
    }
    // A failed death hook is not fatal: only the ships of destroyed landed dropships remain.
    Orig.entityDie = mod::installTypedHook<&hookEntityDie>(installGameHook, gc::entityDieAddress,
                                                           gc::entityDieStolenBytes);
    if (!Orig.entityDie)
        mod::writeLog("dropship: hook of the entity death failed: the ship of a destroyed called "
                      "dropship is not removed");
    return true;
}
