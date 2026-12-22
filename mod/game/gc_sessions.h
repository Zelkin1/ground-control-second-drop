#pragma once

#include <cstddef>
#include <span>

#include "game_object.h"
#include "gc_application.h"
#include "vector.h"

namespace gc {

constexpr uintptr_t sessionDestroyAddress = 0x4a0640;
constexpr int sessionDestroyStolenBytes = 7;
constexpr uintptr_t sessionInitAddress = 0x4a0dd0;
constexpr int sessionInitStolenBytes = 7;
constexpr uintptr_t clientEntityDeathAddress = 0x4a3ea0;
constexpr int clientEntityDeathStolenBytes = 7;

using SessionDestroyFunction = void(__thiscall *)(void *session);
using SessionInitFunction = uint32_t(__thiscall *)(void *session,
                                                   uint32_t argument1,
                                                   uint32_t argument2,
                                                   uint32_t argument3,
                                                   uint32_t argument4,
                                                   uint32_t argument5,
                                                   uint32_t argument6,
                                                   uint32_t argument7,
                                                   uint32_t argument8);
using ClientEntityDeathFunction = void(__thiscall *)(void *session,
                                                     void *entity,
                                                     const float *position);

constexpr uintptr_t clientModelCreateAddress = 0x4bb730;
constexpr int clientModelCreateStolenBytes = 6;
constexpr uintptr_t setPowerAddress = 0x4bcce0;
constexpr int setPowerStolenBytes = 7;
constexpr uintptr_t setControlledEntitiesAddress = 0x4c66b0;
constexpr int setControlledEntitiesStolenBytes = 6;
constexpr uintptr_t setSelectedAddress = 0x4c6870;
constexpr uintptr_t hasMembersAddress = 0x4c6920;
constexpr uintptr_t getFirstMemberAddress = 0x4c6930;

using ClientModelCreateFunction = bool(__thiscall *)(void *entity);
using SetPowerFunction = uint32_t(__thiscall *)(void *clientEntity, int hitPoints);
using SetControlledEntitiesFunction = void(__thiscall *)(void *clientSquad,
                                                         void *gameInterface,
                                                         void *message,
                                                         const void *teamSlot);
using SetSelectedFunction = void(__thiscall *)(void *clientSquad, int isSelected);
using HasMembersFunction = uint8_t(__thiscall *)(const void *squad);
using GetFirstMemberFunction = uint16_t(__thiscall *)(void *squad);

constexpr uintptr_t sendHitPointsAddress = 0x4f0480;
constexpr uintptr_t sendSpecialObjectAddress = 0x4f05d0;
constexpr uintptr_t createEntityAddress = 0x4f0bc0;
constexpr uintptr_t sendApcEntryAddress = 0x4f1cf0;
constexpr uintptr_t findServerSquadAddress = 0x4f2ea0;
constexpr uintptr_t sendEntityAddress = 0x4f5690;

using SendHitPointsFunction = void(__thiscall *)(void *session,
                                                 const void *teamSlot,
                                                 int entityId,
                                                 int hitPoints);
using SendSpecialObjectFunction = void(__thiscall *)(void *session, void *specialObject);

using CreateEntityFunction = void *(__thiscall *)(void *session,
                                                  uint32_t ownerClient,
                                                  int squadId,
                                                  const void *unitType,
                                                  const float *position,
                                                  const uint8_t *teamSlot,
                                                  const void *weaponData,
                                                  float direction,
                                                  const gc::GameString_ *Name,
                                                  int isSent);
using SendApcEntryFunction = void(__thiscall *)(void *session, void *squad);
using FindServerSquadFunction = void *(__thiscall *)(void *session, int squadId);
using SendEntityFunction = void(__thiscall *)(void *session, void *entity);

constexpr int noSquadId = -1;
constexpr uintptr_t sessionClientPointerAddress = 0x6e611c;
constexpr uintptr_t clientEntityTableAddress = 0x6e6320;
constexpr uintptr_t serverPointerAddress = 0x82f504;
constexpr int clientLoadingMusic = 0x0;
constexpr int clientIsFadeOutStarted = 0x4;
constexpr int clientSession = 0xac;
constexpr int clientSessionSoundtrack = 0x24;
constexpr int clientSessionInterface = 0x38;
constexpr int clientSessionEnvironment = 0x6c;
constexpr int environmentPlayfieldX = 0x40;
constexpr int environmentPlayfieldY = 0x44;
constexpr int environmentPlayfieldWidth = 0x48;
constexpr int clientEntityType = 4;
constexpr int clientEntityWeaponData = 8;
constexpr int clientEntityModel = 0xc;
constexpr int clientEntityTeam = 0x21;
constexpr int clientEntityMaxHitPoints = 0x28;
constexpr int clientEntityHitPoints = 0x2a;
constexpr gc::Field_<const float> clientEntityShownPosition{.offset = 0x44};
constexpr int maxClientEntities = 600;
constexpr int noEntityId = maxClientEntities;
constexpr float hurtHitPointFraction = 0.5f;
constexpr int clientSquadId = 2;
constexpr int clientSquadTerrainClass = 4;
constexpr gc::Field_<uint8_t> clientSquadCharges{.offset = 0xc};
constexpr int clientSquadChargesBytes = 0x1c;
constexpr int clientSquadNumber = 0x28;
constexpr int clientSquadEntityIds = 0x2c;
constexpr int clientSquadIcon = 0x30;
constexpr int clientSquadIsSelected = 0x34;
constexpr int serverSession = 0x3c;
constexpr int serverSessionClientTable = 0;
constexpr int serverSessionSquadSlots = 0x30;
constexpr int serverSessionEntityLists = 0x350;
constexpr int serverSessionDropZoneList = 0x3b8;
constexpr int maxSquadSlots = 200;
constexpr int clientTableClients = 0;
constexpr int clientTableSlotCount = 0x20;
constexpr int maxClientSlots = 8;
constexpr int serverClientId = 0x40;
constexpr int serverClientTeam = 0x7d;
constexpr int unarmedFixedEntityList = 0x1c;
constexpr int armedFixedEntityList = 0x2c;
constexpr int dropZoneTeam = 4;
constexpr int dropZoneX = 8;
constexpr int dropZoneY = 0xc;
constexpr int everyTeam = 0xff;

struct UnitType_;
struct Interface_;

struct ClientEntity_ {
    std::byte gap1[4];
    UnitType_ *type;
    std::byte gap2[4];
    void *model;
    std::byte gap3[0x11];
    uint8_t team;
    std::byte gap4[0x22];
    float shownX;
    float shownHeight;
    float shownY;
};

static_assert(offsetof(ClientEntity_, type) == clientEntityType);
static_assert(offsetof(ClientEntity_, model) == clientEntityModel);
static_assert(offsetof(ClientEntity_, team) == clientEntityTeam);
static_assert(offsetof(ClientEntity_, shownX) == clientEntityShownPosition.offset);


inline void *readServer() {
    auto server = gc::readGlobal<void *>(serverPointerAddress);
    return server;
}


inline void *findServerSession() {
    const void *server = readServer();
    if (!server)
        return nullptr;

    void *session = gc::readPointer(server, serverSession);
    return session;
}


inline void *findServerSquad(void *session, int id) {
    auto findSquad = reinterpret_cast<FindServerSquadFunction>(findServerSquadAddress);
    void *squad = findSquad(session, id);
    return squad;
}


inline ClientEntity_ *const *getClientEntities() {
    auto Entities = reinterpret_cast<ClientEntity_ *const *>(clientEntityTableAddress);
    return Entities;
}


inline const void *findClientEntity(int id) {
    if (id < 0 || id >= maxClientEntities)
        return nullptr;

    const void *entity = getClientEntities()[id];
    return entity;
}


inline V2 readShownPosition(const void *clientEntity) {
    const float *shownPos = gc::getFieldAddress(clientEntity, clientEntityShownPosition);
    float x = shownPos[0];
    float y = shownPos[2];
    return V2{
        .x = x,
        .y = y,
    };
}


inline std::span<const uint16_t> getMemberIds(const void *squad) {
    const void *idVector = gc::readPointer(squad, clientSquadEntityIds);
    auto begin = static_cast<const uint16_t *>(gc::readPointer(idVector, gc::vectorBegin));
    auto end = static_cast<const uint16_t *>(gc::readPointer(idVector, gc::vectorEnd));
    std::span<const uint16_t> memberIds(begin, end);
    return memberIds;
}


inline void *createEntity(void *session,
                          uint32_t ownerClient,
                          int squadId,
                          const void *unitType,
                          const float *position,
                          const uint8_t *teamSlot,
                          const void *weaponData,
                          float direction,
                          const gc::GameString_ &Name,
                          bool isSent) {

    auto scriptCreateEntity = reinterpret_cast<CreateEntityFunction>(createEntityAddress);
    void *entity = scriptCreateEntity(session, ownerClient, squadId, unitType, position, teamSlot,
                                      weaponData, direction, &Name, static_cast<int>(isSent));
    return entity;
}


inline int getFirstMember(void *squad) {
    auto getFirst = reinterpret_cast<GetFirstMemberFunction>(getFirstMemberAddress);
    int memberId = getFirst(squad);
    return memberId;
}


inline bool hasMembers(const void *squad) {
    bool hasAnyMember = reinterpret_cast<HasMembersFunction>(hasMembersAddress)(squad) != 0;
    return hasAnyMember;
}


inline void sendApcEntry(void *session, void *squad) {
    reinterpret_cast<SendApcEntryFunction>(sendApcEntryAddress)(session, squad);
}


inline void sendEntity(void *session, void *entity) {
    reinterpret_cast<SendEntityFunction>(sendEntityAddress)(session, entity);
}


inline void sendHitPoints(void *session, const void *teamSlot, int id, int hitPoints) {
    reinterpret_cast<SendHitPointsFunction>(sendHitPointsAddress)(session, teamSlot, id,
                                                                  hitPoints);
}


inline void sendSpecialObject(void *session, void *specialObject) {
    auto send = reinterpret_cast<SendSpecialObjectFunction>(sendSpecialObjectAddress);
    send(session, specialObject);
}


inline void setSelected(void *squad, bool isSelected) {
    auto select = reinterpret_cast<SetSelectedFunction>(setSelectedAddress);
    select(squad, static_cast<int>(isSelected));
}


inline void *readSessionClient() {
    auto client = gc::readGlobal<void *>(sessionClientPointerAddress);
    return client;
}


inline void *findClientSession() {
    const void *client = readSessionClient();
    if (!client)
        return nullptr;

    void *session = gc::readPointer(client, clientSession);
    return session;
}


inline Interface_ *findIngameInterface() {
    const void *session = findClientSession();
    if (!session)
        return nullptr;

    auto GameInterface =
        static_cast<Interface_ *>(gc::readPointer(session, clientSessionInterface));
    return GameInterface;
}
}
