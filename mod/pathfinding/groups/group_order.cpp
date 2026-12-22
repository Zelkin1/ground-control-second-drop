// This file matches the squads of a group order to its target positions by their places in the
// group. When the player sends several selected squads to one point,
// `Ingameinterface::CalculateSquadFormationPoints` (0x4b1020) lays out one target position per
// squad, in rows of up to 4 across the facing of the order. The game pairs the positions with
// the squads in list order, wherever the squads stand, so that squads could cross each other on
// the way. `groups::noteGroupPositions` reassigns the positions: the front squads get the front
// row, and the squads on the left get the left positions. The order preview and the order builder
// of the game both read the reassigned positions.

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>

#include "mod.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_interface.h"
#include "gc_sessions.h"
#include "group_places.h"
#include "pathfinding.h"

using namespace std;

namespace {

constexpr int logCharsPerSquad = 4;        // space and two digits, plus room for the terminator

// Target positions given to the squads in the most recently logged group order.
struct LoggedAssignment_ {
    int positionIndexes[groups::maxGroupSquads] = {};        // target position of each squad
    int squadCount = 0;                                      // squads in the order
};

constinit LoggedAssignment_ LoggedAssignment;


// `readPoint` reads a game point, an x and y pair of floats, at `offset` in `object`.
V2 readPoint(const void *object, int offset) {
    float x = gc::readFloat(object, offset);
    float y = gc::readFloat(object, offset + gc::pointY);
    return V2{
        .x = x,
        .y = y,
    };
}


// `findSquadPoint` returns the shown position of the first member of `squad`, or `nullopt` when
// the squad has no member or the client has no entity with the id of that member.
[[nodiscard]] optional<V2> findSquadPoint(void *squad) {
    // Without a member, the id is `gc::noEntityId`, which no entity has.
    const void *entity = gc::findClientEntity(gc::getFirstMember(squad));
    if (!entity)
        return nullopt;

    V2 point = gc::readShownPosition(entity);
    return point;
}


// `logNewAssignment` logs the target position index of each squad, unless the indexes match the
// pairing by the game or the assignment in `Logged`, the most recently logged one.
void logNewAssignment(span<const int> indexes, LoggedAssignment_ &Logged) {
    // The game pairs squad `i` with position `i`, so that its pairing is the sorted one.
    bool isGamePairing = ranges::is_sorted(indexes);
    bool isLogged = ranges::equal(indexes, span(Logged.positionIndexes, Logged.squadCount));
    if (isGamePairing || isLogged)
        return;

    char text[groups::maxGroupSquads * logCharsPerSquad];
    int length = 0;
    for (int index : indexes) {
        length += snprintf(&text[length], sizeof text - static_cast<size_t>(length), " %d", index);
    }
    ranges::copy(indexes, Logged.positionIndexes);
    Logged.squadCount = ssize(indexes);
    mod::writeLog("groups: group order: %d squads, position of each selected squad:%s",
                  Logged.squadCount, text);
}

}        // --------------------- END namespace ---------------------


// `groups::noteGroupPositions` gives each selected squad the target position that fits its place
// in the group, unless the game data lacks a facing, a squad point, or one position per squad.
void groups::noteGroupPositions(void *gameInterface) {
    int positionCount = gc::readInt(gameInterface, gc::interfacePositionCount);
    if (positionCount < 2 || positionCount > groups::maxGroupSquads)
        return;

    // `groups::matchPlaces` needs a facing of length 1, and the game stores any length.
    V2 origin = readPoint(gameInterface, gc::interfaceOrderPoint);
    V2 facing = vecNormalize(readPoint(gameInterface, gc::interfaceFacing), 0.0f, V2{});
    if (facing == V2{})
        return;

    // The game pairs target position `i` with the `i`-th selected squad of its squad list.
    V2 squadPoints[groups::maxGroupSquads];
    int squadCount = 0;
    const void *squadNode = gc::readPointer(gameInterface, gc::interfaceSquadList);
    for (; squadNode; squadNode = gc::readPointer(squadNode, gc::nodeNext)) {
        void *squad = gc::readPointer(squadNode, gc::nodeObject);
        if (gc::readByte(squad, gc::clientSquadIsSelected) == 0)
            continue;
        if (squadCount == positionCount)
            return;

        optional<V2> point = findSquadPoint(squad);
        if (!point)
            return;

        squadPoints[squadCount] = *point;
        squadCount++;
    }
    if (squadCount != positionCount)
        return;

    // The positions are copied, because each write below replaces one that another squad may get.
    void *positionNodes[groups::maxGroupSquads];
    V2 positions[groups::maxGroupSquads];
    void *node = gc::readPointer(gameInterface, gc::interfacePositionList);
    for (int i = 0; i < positionCount; i++) {
        if (!node)
            return;

        positionNodes[i] = node;
        positions[i] = readPoint(node, gc::pointNodeX);
        node = gc::readPointer(node, gc::pointNodeNext);
    }
    array<int, groups::maxGroupSquads> indexes = groups::matchPlaces(
        span(squadPoints, positionCount), span(positions, positionCount), origin, facing);
    for (int i = 0; i < positionCount; i++) {
        int index = indexes[i];
        gc::writeFloat(positionNodes[i], gc::pointNodeX, positions[index].x);
        gc::writeFloat(positionNodes[i], gc::pointNodeY, positions[index].y);
    }
    logNewAssignment(span(indexes.data(), positionCount), LoggedAssignment);
}
