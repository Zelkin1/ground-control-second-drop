#pragma once

#include <cstdint>
#include <span>

#include "game_object.h"
#include "gc_application.h"

namespace gc {

constexpr uintptr_t calculateFormationPointsAddress = 0x4e7be0;
constexpr uintptr_t moverTickAddress = 0x50e5b0;
constexpr int moverTickStolenBytes = 7;
constexpr uintptr_t stopMoverAddress = 0x50e690;
constexpr uintptr_t setMoveAddress = 0x50e7e0;
constexpr int setMoveStolenBytes = 7;
constexpr uintptr_t applyPendingVelocityAddress = 0x50ee80;
constexpr uintptr_t physicsAddress = 0x510b20;
constexpr int physicsStolenBytes = 6;
constexpr uintptr_t hoverMoverTickAddress = 0x513f50;
constexpr int hoverMoverTickStolenBytes = 6;

using PhysicsFunction = uint8_t(__thiscall *)(void *mover, void *startPos);

constexpr int moverVelocityX = 0x08;
constexpr int moverVelocityY = 0x0c;
constexpr int moverHeadingX = 0x18;
constexpr int moverHeadingY = 0x1c;
constexpr int moverTopSpeed = 0x40;
constexpr int moverBaseTopSpeed = 0x44;
constexpr int moverAcceleration = 0x48;
constexpr int moverTarget = 0x50;
constexpr int moverIsStopped = 0x54;
constexpr int moverIsBoarding = 0x5c;
constexpr int moverFacingX = 0x60;
constexpr int moverFacingY = 0x64;
constexpr int moverEntity = 0x74;
constexpr int moverAvoidTicksLeft = 0x98;
constexpr int moverFrictionSlot = 1;
constexpr int moverIntegrateSlot = 2;
constexpr int moverTurnSlot = 3;
constexpr float mapEdgeMarginM = 10.0f;
constexpr float boardingRadiusFactor = 2.0f;

using MoverFunction = void(__thiscall *)(void *mover);
using TurnFunction = void(__thiscall *)(void *mover, float steering);
using StopMoverFunction = void(__thiscall *)(void *mover, const void *point);

using SetMoveFunction = void(
    __thiscall *)(void *mover, const void *routeList, float facingX, float facingY, void *squad);

using FormationPointsFunction = char (*)(float rowCenterX,
                                         float rowCenterY,
                                         float directionX,
                                         float directionY,
                                         gc::PointList_ *Positions,
                                         int positionCount,
                                         float unitRadius,
                                         int terrainClass,
                                         int formationType);

constexpr int lineFormationType = 0;
constexpr int squareFormationType = 1;
constexpr int groupFormationType = 5;

inline void applyPendingVelocity(void *mover) {
    reinterpret_cast<MoverFunction>(applyPendingVelocityAddress)(mover);
}


inline void stopMover(void *mover, const void *point) {
    reinterpret_cast<StopMoverFunction>(stopMoverAddress)(mover, point);
}


inline void applyFriction(void *mover) {
    readMethod<MoverFunction>(mover, moverFrictionSlot)(mover);
}


inline void integrateMover(void *mover) {
    readMethod<MoverFunction>(mover, moverIntegrateSlot)(mover);
}


inline void turnMover(void *mover, float steering) {
    readMethod<TurnFunction>(mover, moverTurnSlot)(mover, steering);
}


[[nodiscard]] inline bool layOutFormation(float rowCenterX,
                                          float rowCenterY,
                                          float directionX,
                                          float directionY,
                                          float radius,
                                          int terrainClass,
                                          int type,
                                          std::span<float> positions) {

    PointList_ List = {};
    int positionCount = std::ssize(positions) / 2;
    auto formationLayout =
        reinterpret_cast<FormationPointsFunction>(calculateFormationPointsAddress);
    bool isLaidOut = formationLayout(rowCenterX, rowCenterY, directionX, directionY, &List,
                                     positionCount, radius, terrainClass, type) != 0;

    int count = copyAndFreePointList(List, positions);
    bool isComplete = isLaidOut && count == positionCount;
    return isComplete;
}

}
