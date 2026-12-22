#pragma once

#include <cstddef>
#include <span>

#include "game_object.h"

namespace gc {

constexpr uint32_t exeTimestamp = 0x3a19640b;
constexpr uintptr_t windowProcedureAddress = 0x403280;
constexpr int windowProcedureStolenBytes = 8;
constexpr uintptr_t updateFrameAddress = 0x4085c4;
constexpr int updateFrameStolenBytes = 5;
constexpr uintptr_t loggerAddress = 0x4e13c0;
constexpr uintptr_t stringDestroyAddress = 0x5e852b;
constexpr uintptr_t stringConstructAddress = 0x5e8599;
constexpr uintptr_t stringAssignAddress = 0x5e8668;
constexpr uintptr_t gameNewAddress = 0x5e89be;
constexpr uintptr_t gameDeleteAddress = 0x5e89e7;
constexpr uintptr_t createFileImportAddress = 0x60d124;
constexpr uintptr_t applicationPointerAddress = 0x6997cc;
constexpr uintptr_t gameFrameSecAddress = 0x82f5cc;
constexpr int applicationMovie = 0;
constexpr int applicationState = 4;
constexpr int applicationNextState = 8;
constexpr uintptr_t settingsPointerAddress = 0x6a8094;
constexpr int settingsPolygonVertices = 0;
constexpr int settingsPolygonVertexCount = 0x190;
constexpr gc::Field_<double> settingsGameClockSec{.offset = 0x198};
constexpr gc::Field_<double> settingsTimeStepSec{.offset = 0x1a0};
constexpr int settingsFrameSec = 0x1a8;
constexpr gc::Field_<const uint8_t> settingsWorldColorTable{.offset = 0x5c0};
constexpr int settingsMenuDeviceIndex = 0x7c4;
constexpr int settingsMenuSizeIndex = 0x7c8;
constexpr int settingsMenuIsFullscreen = 0x7cc;
constexpr int settingsIsBumpOn = 0x7dd;
constexpr int settingsIsCloudOn = 0x7e4;
constexpr int settingsTexelOffset = 0x7ec;
constexpr int settingsMenuIs32Bit = 0x818;
constexpr int settingsMenuOriginX = 0x82c;
constexpr int settingsMenuOriginY = 0x830;
constexpr int settingsTerrain = 0x850;
constexpr int settingsFirstTexture = 0x868;
constexpr int settingsSceneModelCount = 0x88c;
constexpr gc::Field_<void **> settingsSceneModels{.offset = 0x894};
constexpr int settingsStaticModelCount = 0x8f0;
constexpr gc::Field_<void **> settingsStaticModels{.offset = 0x8f8};
constexpr int settingsDeviceTable = 0x98c;
constexpr int settingsAppliedDeviceIndex = 0xd00;
constexpr int settingsAppliedWidth = 0xd08;
constexpr int settingsAppliedIsWindowed = 0xd0c;
constexpr int settingsAppliedIs32Bit = 0xd0d;
constexpr int maxPolygonVertices = 100;
constexpr int deviceEntryBytes = 0x10;
constexpr int deviceMaxWidth = 0xc;
constexpr int nodeObject = 0;
constexpr int nodeNext = 4;
constexpr int vectorBegin = 0x00;
constexpr int vectorEnd = 0x0c;

struct PointNode_ {
    float x;
    float y;
    PointNode_ *next;
    PointNode_ *previous;
};

struct PointList_ {
    PointNode_ *head;
    PointNode_ *iterator;
    PointNode_ *tail;
    int count;
};

static_assert(sizeof(PointNode_) == 0x10);
static_assert(sizeof(PointList_) == 0x10);

constexpr int pointListHead = offsetof(PointList_, head);
constexpr int pointNodeX = offsetof(PointNode_, x);
constexpr int pointNodeY = offsetof(PointNode_, y);
constexpr int pointNodeNext = offsetof(PointNode_, next);

struct GameString_ {
    char *text;
};

struct PolygonVertex_;
struct Terrain_;

struct GameSettings_ {
    const PolygonVertex_ *polygonVertices[maxPolygonVertices];
    int polygonVertexCount;
    std::byte gap1[0x650];
    uint8_t isCloudOn;
    std::byte gap2[0x6b];
    Terrain_ *terrain;
};

static_assert(offsetof(GameSettings_, polygonVertices) == settingsPolygonVertices);
static_assert(offsetof(GameSettings_, polygonVertexCount) == settingsPolygonVertexCount);
static_assert(offsetof(GameSettings_, isCloudOn) == settingsIsCloudOn);
static_assert(offsetof(GameSettings_, terrain) == settingsTerrain);

using GameNewFunction = void *(*)(unsigned size);
using GameDeleteFunction = void (*)(void *object);
using StringConstructFunction = void(__thiscall *)(GameString_ *String, const char *text);
using StringDestroyFunction = void(__thiscall *)(GameString_ *String);
using StringAssignFunction = void(__thiscall *)(GameString_ *String, const char *text);

using UpdateFrameFunction = int(__stdcall *)(void *context, uint32_t flags);

inline void makeGameString(GameString_ &String, const char *text) {
    reinterpret_cast<StringConstructFunction>(stringConstructAddress)(&String, text);
}


inline void freeGameString(GameString_ &String) {
    reinterpret_cast<StringDestroyFunction>(stringDestroyAddress)(&String);
}


inline GameSettings_ *readSettings() {
    auto GameSettings = gc::readGlobal<GameSettings_ *>(settingsPointerAddress);
    return GameSettings;
}


inline double readGameClockSec() {
    double clockSec = *gc::getFieldAddress(readSettings(), settingsGameClockSec);
    return clockSec;
}


inline void freeMemory(void *object) {
    reinterpret_cast<GameDeleteFunction>(gameDeleteAddress)(object);
}


inline int copyAndFreePointList(const PointList_ &List, std::span<float> points) {
    int count = 0;
    PointNode_ *Node = List.head;
    while (Node) {
        PointNode_ *Next = Node->next;
        if (count < std::ssize(points) / 2) {
            int xIndex = 2 * count;
            points[xIndex] = Node->x;
            points[xIndex + 1] = Node->y;
            count++;
        }
        freeMemory(Node);
        Node = Next;
    }
    return count;
}


inline void *allocateMemory(int size) {
    void *memory = reinterpret_cast<GameNewFunction>(gameNewAddress)(static_cast<unsigned>(size));
    return memory;
}


inline void assignGameString(GameString_ &String, const char *text) {
    reinterpret_cast<StringAssignFunction>(stringAssignAddress)(&String, text);
}


inline void *readApplication() {
    auto application = gc::readGlobal<void *>(applicationPointerAddress);
    return application;
}


inline float readFrameSec() {
    float frameSec = gc::readGlobal<float>(gameFrameSecAddress);
    return frameSec;
}


inline void **getCreateFileSlot() {
    auto createFileSlot = reinterpret_cast<void **>(createFileImportAddress);
    return createFileSlot;
}

}
