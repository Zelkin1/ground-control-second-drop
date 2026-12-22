#pragma once

#include <cstdint>
#include <span>

#include "game_object.h"
#include "gc_application.h"
#include "vector.h"

namespace gc {

constexpr uintptr_t dropshipVisualUpdateAddress = 0x4da510;
constexpr int dropshipVisualUpdateStolenBytes = 6;
constexpr uintptr_t addSpecialObjectAddress = 0x500050;
constexpr uintptr_t serverDropshipConstructAddress = 0x50c970;
constexpr int serverDropshipConstructStolenBytes = 7;
constexpr uintptr_t serverDropshipUpdateAddress = 0x50cb70;
constexpr int serverDropshipUpdateStolenBytes = 6;
constexpr uintptr_t landingSearchAddress = 0x50cca0;
constexpr uintptr_t serverDropshipVtableAddress = 0x6133e0;
constexpr uintptr_t specialObjectContainerAddress = 0x893618;
constexpr int specialObjectId = 4;
constexpr int containerFirstNode = 0;
constexpr int serverDropshipTeam = 0xc;
constexpr int serverDropshipClientId = 0xc;
constexpr gc::Field_<const gc::GameString_> serverDropshipName{.offset = 0x10};
constexpr gc::Field_<const float> serverDropshipPosition{.offset = 0x18};
constexpr int serverDropshipDirection = 0x24;
constexpr int serverDropshipTimer = 0x28;
constexpr int serverDropshipBytes = 0x34;
constexpr float dropshipRadiusM = 60.0f;
constexpr int dropshipVisualEmitter = 0xc;
constexpr int dropshipVisualModel = 0x10;
constexpr int dropshipVisualShadowModel = 0x14;
constexpr int dropshipVisualAgeSec = 0x24;
constexpr int dropshipVisualState = 0x4c;
constexpr float dropshipVisualTouchdownSec = 6.5f;
constexpr float dropshipVisualTakeoffSec = 12.0f;
constexpr const char *calledDropshipName = "gcsd dropship";

bool isCalledServerDropship(const void *dropship);

int findLandingGameDropships(int team, std::span<V2> Points);

int findDropZones(int team, std::span<V2> Points);

using LandingSearchFunction = bool (*)(float *point);

using AddSpecialObjectFunction = int(__thiscall *)(void *container, void *specialObject);

using SpecialObjectUpdateFunction = bool(__thiscall *)(void *specialObject);

using ServerDropshipConstructFunction = void *(__thiscall *)(void *dropship,
                                                             const float *position,
                                                             float direction,
                                                             int faction,
                                                             int team,
                                                             const gc::GameString_ *Name,
                                                             int flag,
                                                             int spawnFlag);


inline int addSpecialObject(void *container, void *object) {
    int id =
        reinterpret_cast<AddSpecialObjectFunction>(addSpecialObjectAddress)(container, object);
    return id;
}


inline bool moveToLandingSpot(float *point) {
    bool isFound = reinterpret_cast<LandingSearchFunction>(landingSearchAddress)(point);
    return isFound;
}


inline void *constructServerDropship(void *dropship,
                                     const float *position,
                                     float direction,
                                     int faction,
                                     int team,
                                     const gc::GameString_ &Name,
                                     int flag,
                                     int spawnFlag) {

    auto constructor =
        reinterpret_cast<ServerDropshipConstructFunction>(serverDropshipConstructAddress);
    void *constructedDropship =
        constructor(dropship, position, direction, faction, team, &Name, flag, spawnFlag);
    return constructedDropship;
}


inline void *getSpecialObjectContainer() {
    auto container = reinterpret_cast<void *>(specialObjectContainerAddress);
    return container;
}

}
