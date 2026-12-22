#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gc_application.h"

namespace gc {

constexpr uintptr_t isAlliedTeamAddress = 0x4e6840;
constexpr uintptr_t squadDestructorAddress = 0x504510;
constexpr int squadDestructorStolenBytes = 7;
constexpr uintptr_t squadUpdateAddress = 0x504950;
constexpr int squadUpdateStolenBytes = 6;
constexpr uintptr_t addSquadMemberAddress = 0x504af0;
constexpr uintptr_t squadMoveAddress = 0x504df0;
constexpr int squadMoveStolenBytes = 6;
constexpr uintptr_t queueMoveAddress = 0x505110;
constexpr int queueMoveStolenBytes = 6;
constexpr uintptr_t attackOrderAddress = 0x5056d0;
constexpr int attackOrderStolenBytes = 5;
constexpr uintptr_t attackUnloadReturnAddress = 0x5056ea;
constexpr uintptr_t unloadSquadAddress = 0x5063a0;
constexpr int unloadSquadStolenBytes = 6;
constexpr uintptr_t sendSquadMemberIdsAddress = 0x507c60;
constexpr uintptr_t guardUpdateStartAddress = 0x50a270;
constexpr uintptr_t guardUpdateEndAddress = 0x50a5a0;
constexpr uintptr_t squadSearchReturnAddress = 0x50a6b8;
constexpr uintptr_t orderMoveAddress = 0x50ab30;
constexpr int orderMoveStolenBytes = 6;
constexpr uintptr_t moveUnloadReturnAddress = 0x50ace8;

using IsAlliedTeamFunction = uint8_t(__thiscall *)(const void *teamField,
                                                   const void *otherTeamField);

using SquadDestructorFunction = void(__thiscall *)(void *squad);
using SquadUpdateFunction = int(__thiscall *)(void *squad);

using AddSquadMemberFunction = int(__thiscall *)(void *squad, void *entity);
using SendSquadMemberIdsFunction = void(__thiscall *)(void *squad, void *client);

using SquadMoveFunction = uint32_t(__thiscall *)(void *squad,
                                                 const float *point,
                                                 int isQueueCleared,
                                                 float facingX,
                                                 float facingY,
                                                 uint32_t flag);

using OrderMoveFunction = void(__thiscall *)(void *squad,
                                             const void *destination,
                                             float facingX,
                                             float facingY,
                                             uint8_t isQuiet);
using QueueMoveFunction = uint8_t(__thiscall *)(void *squad,
                                                const void *point,
                                                const void *facing);

using UnloadSquadFunction = bool(__thiscall *)(void *squad);
using AttackOrderFunction = bool(__thiscall *)(void *squad, void *target, int isQueueCleared);

constexpr gc::Field_<const gc::GameString_> squadName{.offset = 4};
constexpr int squadMemberVector = 0x14;
constexpr int squadTeam = 0x18;
constexpr int squadIsComputerControlled = 0x19;
constexpr int squadDestinationX = 0x1c;
constexpr int squadDestinationY = 0x24;
constexpr int squadParkingList = 0x28;
constexpr int squadState = 0x30;
constexpr int squadQueueTail = 0x40;
constexpr int squadFormationType = 0x91;
constexpr int squadFacingX = 0x94;
constexpr int squadFacingY = 0x98;
constexpr int squadClient = 0xa4;
constexpr int squadId = 0xa8;
constexpr int squadFilledCount = 0xac;
constexpr int squadGuardedEntity = 0x1e0;
constexpr int squadPendingOrderType = 0x1f0;
constexpr int squadOrderDestinationX = 0x1f4;
constexpr int squadOrderDestinationY = 0x1f8;
constexpr int squadOrderFacingX = 0x1fc;
constexpr int squadOrderFacingY = 0x200;
constexpr int squadOrderIsQuiet = 0x250;
constexpr int squadStateIdle = 0;
constexpr int squadStateMoving = 1;
constexpr int squadStateAttacking = 3;
constexpr int squadStateBoarding = 10;
constexpr int squadStateGuarding = 12;
constexpr int squadStateSearching = 13;
constexpr int pendingOrderNone = 0;
constexpr int pendingOrderMove = 1;

struct Squad_ {
    std::byte gap1[0x18];
    uint8_t team;
};

static_assert(offsetof(Squad_, team) == squadTeam);


inline std::span<void *> getSquadMembers(const void *squad) {
    const void *memberVector = gc::readPointer(squad, squadMemberVector);
    auto begin = static_cast<void **>(gc::readPointer(memberVector, gc::vectorBegin));
    auto end = static_cast<void **>(gc::readPointer(memberVector, gc::vectorEnd));
    std::span<void *> members(begin, end);
    return members;
}


inline const void *getSquadTeamField(const void *squad) {
    const void *teamField = gc::getFieldAddress(squad, squadTeam);
    return teamField;
}


inline bool isComputerSquad(const void *squad) {
    bool isComputer = gc::readByte(squad, squadIsComputerControlled) != 0;
    return isComputer;
}


inline void addSquadMember(void *squad, void *entity) {
    reinterpret_cast<AddSquadMemberFunction>(addSquadMemberAddress)(squad, entity);
}


inline bool isAlliedTeam(const void *teamField, const void *otherTeamField) {
    auto allianceTest = reinterpret_cast<IsAlliedTeamFunction>(isAlliedTeamAddress);
    bool isAllied = allianceTest(teamField, otherTeamField) != 0;
    return isAllied;
}


inline void sendSquadMemberIds(void *squad, void *client) {
    reinterpret_cast<SendSquadMemberIdsFunction>(sendSquadMemberIdsAddress)(squad, client);
}

}
