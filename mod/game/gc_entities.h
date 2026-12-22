#pragma once

#include <cstddef>

#include "game_object.h"
#include "gc_application.h"
#include "vector.h"

namespace gc {

constexpr uintptr_t findEntityTypeAddress = 0x420cd0;
constexpr uintptr_t collisionObjectConstructAddress = 0x4efb60;
constexpr int collisionObjectConstructStolenBytes = 7;
constexpr uintptr_t entityDieAddress = 0x4fa0f0;
constexpr int entityDieStolenBytes = 6;
constexpr uintptr_t speedEffectsAddress = 0x4fb940;
constexpr int speedEffectsStolenBytes = 6;
constexpr uintptr_t addReferenceAddress = 0x50de30;
constexpr uintptr_t healerConstructAddress = 0x50df70;
constexpr uintptr_t healerUpdateAddress = 0x50e100;
constexpr int healerUpdateStolenBytes = 6;
constexpr uintptr_t healerVtableAddress = 0x613464;
constexpr uintptr_t damageLimitAddress = 0x6eb424;

using FindEntityTypeFunction = void *(*)(gc::GameString_ FileName);

using CollisionObjectConstructFunction = void *(__thiscall *)(void *object,
                                                              float x,
                                                              float height,
                                                              float y,
                                                              float radius,
                                                              float size1,
                                                              float size2,
                                                              uint32_t flag1,
                                                              uint32_t flag2,
                                                              uint32_t flag3,
                                                              uint32_t valueObject);

using EntityDieFunction = void(__thiscall *)(void *entity, int isEffectShown);

using SpeedEffectsFunction = void(__thiscall *)(void *entity);

using AddReferenceFunction = void(__thiscall *)(void *entity);

using HealerConstructFunction = void *(__thiscall *)(void *healer,
                                                     void *entity,
                                                     float rangeM,
                                                     float healHitPoints);

constexpr bool isDeathEffectShown = true;
constexpr int entityTeam = 8;
constexpr int entityX = 0x0c;
constexpr int entityY = 0x14;
constexpr int entityHeadingAngle = 0x1c;
constexpr int entityRadius = 0x24;
constexpr int entityHitPoints = 0x32;
constexpr int entityIsAlive = 0x3c;
constexpr int entitySquadId = 0x3e;
constexpr int entityId = 0x4c;
constexpr int entityType = 0x54;
constexpr int entityMover = 0x58;
constexpr int entityWeapon = 0x60;
constexpr int entitySlowSec = 0x84;
constexpr int entityIsActive = 0x88;
constexpr int entityMaxHitPoints = 0x94;
constexpr int entityIsInvulnerable = 0xa8;
constexpr int entityCarrier = 0xac;
constexpr gc::Field_<uint16_t> entityKillerSquadId{.offset = 0xb8};
constexpr int entityKillerClient = 0xbc;
constexpr float runOutSlowSec = -1.0f;
constexpr int weaponRecord = 0;
constexpr int weaponNextFireTime = 0x0c;
constexpr int weaponRecordRange = 0x20;
constexpr int weaponRecordMover = 0x98;
constexpr int moverDataKind = 4;
constexpr int ballisticMoverKind = 4;
constexpr int typeWreckModelCount = 0x24;
constexpr int typeMoverType = 0x38;
constexpr int typeChildOffsetHeight = 0x44;
constexpr int typeBarrelOffsetHeight = 0x50;
constexpr int typeHasBarrel = 0x58;
constexpr int typeFireOffsets = 0x5c;
constexpr int typeFaction = 0x70;
constexpr int typeRadius = 0x88;
constexpr int typeAcceleration = 0x94;
constexpr int typeFriction = 0x98;
constexpr int typeTopSpeed = 0x9c;
constexpr int typeTurnRate = 0xa4;
constexpr int typeTerrainClass = 0xb0;
constexpr int typeViewRange = 0xb4;
constexpr int typeCloseRange = 0xc0;
constexpr int typeAnimalKind = 0x120;
constexpr int fireOffsetHeight = 4;
constexpr int moverTypeBuilding = 0;
constexpr int moverTypeFoot = 1;
constexpr int moverTypeVehicle = 3;
constexpr int moverTypeHover = 4;
constexpr int healerBytes = 0x20;
constexpr gc::Field_<uint16_t> healerHealedId{.offset = 0x0c};
constexpr int healerEntity = 0x14;
constexpr int healerHealWaitSec = 0x1c;
constexpr float gameHealRangeM = 40.0f;

struct UnitType_ {
    std::byte gap1[0x38];
    int moverType;
    std::byte gap2[0x78];
    float viewRange;
    std::byte gap3[0x68];
    uint8_t animalKind;
};

struct Entity_ {
    std::byte gap1[0xc];
    float x;
    std::byte gap2[4];
    float y;
    std::byte gap3[0x24];
    uint8_t isAlive;
    std::byte gap4[0x17];
    UnitType_ *type;
    std::byte gap5[0x30];
    uint8_t isActive;
    std::byte gap6[0x23];
    Entity_ *carrier;
};

static_assert(offsetof(UnitType_, moverType) == typeMoverType);
static_assert(offsetof(UnitType_, viewRange) == typeViewRange);
static_assert(offsetof(UnitType_, animalKind) == typeAnimalKind);
static_assert(offsetof(Entity_, x) == entityX);
static_assert(offsetof(Entity_, y) == entityY);
static_assert(offsetof(Entity_, isAlive) == entityIsAlive);
static_assert(offsetof(Entity_, type) == entityType);
static_assert(offsetof(Entity_, isActive) == entityIsActive);
static_assert(offsetof(Entity_, carrier) == entityCarrier);


inline bool isOnGround(const void *entity) {
    bool isAlive = gc::readByte(entity, entityIsAlive) != 0;
    bool isActive = gc::readByte(entity, entityIsActive) != 0;
    bool hasMover = gc::readPointer(entity, entityMover) != nullptr;
    bool isCarried = gc::readPointer(entity, entityCarrier) != nullptr;

    bool isGrounded = isAlive && isActive && hasMover && !isCarried;
    return isGrounded;
}


inline V2 readEntityPosition(const void *entity) {
    float x = gc::readFloat(entity, entityX);
    float y = gc::readFloat(entity, entityY);
    return V2{
        .x = x,
        .y = y,
    };
}


inline int readMoverType(const void *entity) {
    const void *unitType = gc::readPointer(entity, entityType);
    int moverType = gc::readInt(unitType, typeMoverType);
    return moverType;
}


inline bool isVehicleMoverType(int moverType) {
    bool isVehicle = moverType == moverTypeVehicle || moverType == moverTypeHover;
    return isVehicle;
}


void boardMember(void *entity, void *carrier, void *session);


inline void addReference(void *entity) {
    reinterpret_cast<AddReferenceFunction>(addReferenceAddress)(entity);
}


inline void killEntity(void *entity, bool isEffectShown) {
    auto die = reinterpret_cast<EntityDieFunction>(entityDieAddress);
    die(entity, static_cast<int>(isEffectShown));
}


inline void *findEntityType(gc::GameString_ FileName) {
    void *type = reinterpret_cast<FindEntityTypeFunction>(findEntityTypeAddress)(FileName);
    return type;
}


inline void *constructHealer(void *healer, void *entity, float rangeM, float healHitPoints) {
    auto construct = reinterpret_cast<HealerConstructFunction>(healerConstructAddress);
    void *builtHealer = construct(healer, entity, rangeM, healHitPoints);
    return builtHealer;
}


inline bool isDamageLimited() {
    bool isLimited = gc::readGlobal<uint8_t>(damageLimitAddress) != 0;
    return isLimited;
}

}
