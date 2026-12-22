#pragma once

#include <cstdint>
#include <span>

#include "game_object.h"
#include "gc_application.h"

namespace gc {

constexpr uintptr_t getGroundHeightAddress = 0x4e5e60;
constexpr uintptr_t staticInitializerAddress = 0x4e8130;
constexpr uintptr_t loadGridAddress = 0x4e8200;
constexpr int loadGridStolenBytes = 6;
constexpr uintptr_t raycastAddress = 0x4e8400;
constexpr uintptr_t pathfinderUpdateAddress = 0x4e8760;
constexpr int pathfinderUpdateStolenBytes = 7;
constexpr uintptr_t requestConstructorAddress = 0x4eb800;
constexpr uintptr_t requestDestructorAddress = 0x4eb820;
constexpr uintptr_t startForwardSearchAddress = 0x4eb8d0;
constexpr uintptr_t startBackwardSearchAddress = 0x4eb9a0;
constexpr uintptr_t getPathAddress = 0x4ebbb0;
constexpr uintptr_t pathfinderAddress = 0x6eb470;
constexpr uintptr_t terrainGridAddress = 0x6eb47c;
constexpr uintptr_t expandGuardAddress = 0x82f4e8;
constexpr uintptr_t cellsPerMeterAddress = 0x82f4ec;
constexpr float cellSideM = 6.25f;
constexpr int gridCellsPerSide = 1024;
constexpr int bitsPerCell = 2;
constexpr int cellsPerByte = 4;
constexpr int cliffCellValue = 3;
constexpr int cellValueMask = 3;
constexpr float mapSideM = gridCellsPerSide * cellSideM;
constexpr int gridRowBytes = gridCellsPerSide / cellsPerByte;
constexpr int gridBytes = gridCellsPerSide * gridRowBytes;

using GroundHeightFunction = float (*)(float x, float y);

using LoadGridFunction = int(__thiscall *)(void *pathfinder, const char *mapName);

constexpr int outsideCellValue = 4;
constexpr int aircraftTerrainClass = 4;
constexpr int cellYShift = 10;
constexpr int cellXMask = gridCellsPerSide - 1;
constexpr int noHitCellIndex = -1;
constexpr int yBorderRaySide = 0;
constexpr int requestBytes = 0x40;
constexpr int pathfinderLastRaySide = 0x00;
constexpr int pathfinderGrid = 0x0c;
static_assert(terrainGridAddress == pathfinderAddress + pathfinderGrid);
constexpr int requestIsFound = 0x38;
constexpr int requestIsSearching = 0x3a;
constexpr bool searchForward = true;
constexpr bool searchBackward = false;

enum class SearchStatus {
    FAILED = -1,
    RUNNING = 0,
    FOUND = 1,
};

struct SearchRequest_ {
    uint8_t bytes[requestBytes];
};

using RaycastFunction = int(__thiscall *)(void *pathfinder,
                                          float fromX,
                                          float fromY,
                                          float toX,
                                          float toY,
                                          int terrainClass);
using PathfinderUpdateFunction = int(__thiscall *)(void *pathfinder, void *request, int budget);
using RequestFunction = void(__thiscall *)(void *request);
using StartSearchFunction = void(__thiscall *)(void *request,
                                               float fromX,
                                               float fromY,
                                               float toX,
                                               float toY,
                                               int terrainClass,
                                               float cornerGap,
                                               float tolerance);
using GetPathFunction = void(__thiscall *)(void *request, gc::PointList_ *Path);

inline float getGroundHeight(float x, float y) {
    float height = reinterpret_cast<GroundHeightFunction>(getGroundHeightAddress)(x, y);
    return height;
}


inline uint8_t *getTerrainGrid() {
    auto grid = reinterpret_cast<uint8_t *>(terrainGridAddress);
    return grid;
}


inline void *getPathfinder() {
    auto pathfinder = reinterpret_cast<void *>(pathfinderAddress);
    return pathfinder;
}


inline float readCellsPerMeter() {
    float cellsPerMeter = readGlobal<float>(cellsPerMeterAddress);
    return cellsPerMeter;
}


inline void initSearch(SearchRequest_ &Request) {
    Request = SearchRequest_{};
    reinterpret_cast<RequestFunction>(requestConstructorAddress)(&Request);
}


inline void releaseSearch(SearchRequest_ &Request) {
    reinterpret_cast<RequestFunction>(requestDestructorAddress)(&Request);
}


inline void startSearch(SearchRequest_ &Request,
                        bool isForward,
                        float fromX,
                        float fromY,
                        float toX,
                        float toY,
                        int terrainClass,
                        float gap,
                        float tolerance) {

    uintptr_t address = isForward ? startForwardSearchAddress : startBackwardSearchAddress;
    auto searchStart = reinterpret_cast<StartSearchFunction>(address);
    searchStart(&Request, fromX, fromY, toX, toY, terrainClass, gap, tolerance);
}


inline SearchStatus updateSearch(SearchRequest_ &Request, int budget) {
    auto pathfinderUpdate = reinterpret_cast<PathfinderUpdateFunction>(pathfinderUpdateAddress);
    pathfinderUpdate(getPathfinder(), &Request, budget);
    if (Request.bytes[requestIsFound] != 0)
        return SearchStatus::FOUND;

    bool isSearching = Request.bytes[requestIsSearching] != 0;
    SearchStatus status = isSearching ? SearchStatus::RUNNING : SearchStatus::FAILED;
    return status;
}


inline int getSearchPath(SearchRequest_ &Request, std::span<float> points) {
    PointList_ List = {};
    reinterpret_cast<GetPathFunction>(getPathAddress)(&Request, &List);
    int count = copyAndFreePointList(List, points);
    return count;
}


inline int castRay(float fromX, float fromY, float toX, float toY, int terrainClass) {
    auto gameRaycast = reinterpret_cast<RaycastFunction>(raycastAddress);
    int cellIndex = gameRaycast(getPathfinder(), fromX, fromY, toX, toY, terrainClass);
    return cellIndex;
}


inline int readLastRaySide() {
    int side = readByte(getPathfinder(), pathfinderLastRaySide);
    return side;
}

}
