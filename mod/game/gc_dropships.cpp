// This file reads the dropships and drop zones of the server session for the rest of the mod:
// the dropship code (dropship_server.cpp) tells the dropships that it called apart, and the fog of
// war (fog_of_war.cpp) reveals the ground around the drop zones and the landing points.
#include <algorithm>
#include <cstring>
#include <optional>
#include <span>

#include "gc_application.h"
#include "gc_dropships.h"
#include "gc_sessions.h"

using namespace std;

namespace {

// `findClientTeam` returns the team byte of the client whose id is `id` in `clientTable`, the
// client table of the server session, or nothing when the table has no such client.
[[nodiscard]] optional<int> findClientTeam(const void *clientTable, int id) {
    // The count byte is capped, so that a corrupt count reads no pointer past the client slots.
    int storedCount = gc::readByte(clientTable, gc::clientTableSlotCount);
    void *const *clients = gc::getPointerArray(clientTable, gc::clientTableClients);
    for (int i = 0; i < min(storedCount, gc::maxClientSlots); i++) {
        if (clients[i] && gc::readByte(clients[i], gc::serverClientId) == id) {
            int team = gc::readByte(clients[i], gc::serverClientTeam);
            return team;
        }
    }
    return nullopt;
}

}        // --------------------- END namespace ---------------------


// `gc::isCalledServerDropship` tells whether the special object `dropship` is a server
// dropship that the mod created, by its virtual function table and its name.
bool gc::isCalledServerDropship(const void *dropship) {
    if (!gc::hasVtable(dropship, gc::serverDropshipVtableAddress))
        return false;

    const gc::GameString_ *Name = gc::getFieldAddress(dropship, gc::serverDropshipName);
    bool isCalled = Name->text != nullptr && strcmp(Name->text, gc::calledDropshipName) == 0;
    return isCalled;
}


// `gc::findLandingGameDropships` writes into `Points`, up to its length, the map positions of
// the game dropships of `team` that the mod did not call, and returns their count.
int gc::findLandingGameDropships(int team, span<V2> Points) {
    // Without a server session or its client table, no dropship has an owner client.
    const void *session = gc::findServerSession();
    if (!session)
        return 0;

    const void *clientTable = gc::readPointer(session, gc::serverSessionClientTable);
    if (!clientTable)
        return 0;

    // The special object container holds a game dropship until the dropship creates its squads.
    int count = 0;
    const void *container = gc::getSpecialObjectContainer();
    const void *node = gc::readPointer(container, gc::containerFirstNode);
    while (node && count < ssize(Points)) {
        const void *dropship = gc::readPointer(node, gc::nodeObject);
        node = gc::readPointer(node, gc::nodeNext);

        bool isServerDropship = gc::hasVtable(dropship, gc::serverDropshipVtableAddress);
        if (!isServerDropship || gc::isCalledServerDropship(dropship))
            continue;

        // The team of a game dropship is the team of its owner client, if any.
        int clientId = gc::readByte(dropship, gc::serverDropshipClientId);
        if (findClientTeam(clientTable, clientId) != team)
            continue;

        // The position field holds x, height, and y.
        const float *pos = gc::getFieldAddress(dropship, gc::serverDropshipPosition);

        Points[count] = V2{
            .x = pos[0],
            .y = pos[2],
        };

        count++;
    }
    return count;
}


// `gc::findDropZones` writes into `Points`, up to its length, the map positions of the drop zones
// that the mission script added for `team` or all teams, and returns their count.
int gc::findDropZones(int team, span<V2> Points) {
    const void *session = gc::findServerSession();
    if (!session)
        return 0;

    const void *node = gc::readPointer(session, gc::serverSessionDropZoneList);
    int count = 0;
    while (node && count < ssize(Points)) {
        const void *zone = gc::readPointer(node, gc::nodeObject);
        node = gc::readPointer(node, gc::nodeNext);

        int zoneTeam = gc::readByte(zone, gc::dropZoneTeam);
        if (zoneTeam != team && zoneTeam != gc::everyTeam)
            continue;

        Points[count] = V2{
            .x = gc::readFloat(zone, gc::dropZoneX),
            .y = gc::readFloat(zone, gc::dropZoneY),
        };

        count++;
    }
    return count;
}
