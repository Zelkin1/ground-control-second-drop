#include "grid.h"

#include "gc_path_search.h"

using namespace std;

namespace {

// Grid copy that the current thread reads and writes, or `nullptr` for the shared game grid.
constinit thread_local uint8_t *ThreadGrid = nullptr;


// `getCellShift` returns the bit position of a cell's value inside its byte. The cell with the
// lowest x coordinate of each byte sits in the two highest bits.
//
//   bit:     7 6     5 4     3 2     1 0
//          [ x+0 ] [ x+1 ] [ x+2 ] [ x+3 ]     x = lowest x coordinate in the byte
//
int getCellShift(int x) {
    int indexInByte = x % gc::cellsPerByte;
    int shift = (gc::cellsPerByte - 1 - indexInByte) * gc::bitsPerCell;
    return shift;
}


// `getCellGrid` returns the grid that the current thread reads and writes: the copy selected with
// `grid::useCopy`, or the game grid when none is selected.
uint8_t *getCellGrid() {
    if (ThreadGrid)
        return ThreadGrid;

    uint8_t *gameGrid = gc::getTerrainGrid();
    return gameGrid;
}


// `getCellByte` returns the address of the grid byte that holds the value of a cell. The grid
// stores its rows in the order of increasing y coordinates, with four cells per byte.
uint8_t *getCellByte(int x, int y) {
    uint8_t *grid = getCellGrid();
    int index = y * gc::gridRowBytes + x / gc::cellsPerByte;
    return &grid[index];
}


// `readCellValue` returns the terrain value of a cell inside the grid, from 0 to 3 (cliffs). A
// unit can enter the cells whose value is at most its terrain class.
int readCellValue(int x, int y) {
    int cellByte = *getCellByte(x, y);
    int value = (cellByte >> getCellShift(x)) & gc::cellValueMask;
    return value;
}

}        // --------------------- END namespace ---------------------


// `grid::isOutside` checks the cell coordinates against all four edges of the grid.
bool grid::isOutside(int x, int y) {
    bool isNegative = x < 0 || y < 0;
    bool isTooLarge = x >= gc::gridCellsPerSide || y >= gc::gridCellsPerSide;
    bool isOutsideGrid = isNegative || isTooLarge;
    return isOutsideGrid;
}


// `grid::setCell` replaces the two bits of one cell, without a change to the other three cells
// in its byte.
void grid::setCell(int x, int y, int value) {
    if (grid::isOutside(x, y))
        return;

    uint8_t *byteSlot = getCellByte(x, y);
    int shift = getCellShift(x);
    int mask = gc::cellValueMask << shift;
    int otherBits = *byteSlot & ~mask;
    int valueBits = (value & gc::cellValueMask) << shift;
    *byteSlot = static_cast<uint8_t>(otherBits | valueBits);
}


// `grid::getCell` reads one cell. Cells outside the grid read as cliffs, which block every
// ground unit.
int grid::getCell(int x, int y) {
    if (grid::isOutside(x, y))
        return gc::cliffCellValue;

    int value = readCellValue(x, y);
    return value;
}


// `grid::useCopy` selects the grid of the current thread, so that a formation set-up on a worker
// thread reads a copy while the main thread changes the game grid.
void grid::useCopy(uint8_t *copy) {
    ThreadGrid = copy;
}


// `grid::getActive` gives read access to the grid that the cell functions use on the current
// thread.
const uint8_t *grid::getActive() {
    const uint8_t *activeGrid = getCellGrid();
    return activeGrid;
}


// `grid::getCellAt` looks up the terrain value at a map point and discards its cell coordinates.
int grid::getCellAt(float x, float y) {
    int value = get<0>(grid::getCellAndCoordinatesAt(x, y));
    return value;
}


// `grid::getCellAndCoordinatesAt` converts a map point to cell coordinates and reads that cell.
// Points on the map edge count as outside, as in the point lookup of the game (0x4e82e0).
tuple<int, int, int> grid::getCellAndCoordinatesAt(float x, float y) {
    bool isXInside = x > 0 && x < gc::mapSideM;
    bool isYInside = y > 0 && y < gc::mapSideM;
    if (!isXInside || !isYInside)
        return {gc::outsideCellValue, 0, 0};

    // A float product, unlike the double one of the game, could round up to the next cell.
    double cellsPerMeter = gc::readCellsPerMeter();
    int cellX = static_cast<int>(x * cellsPerMeter);
    int cellY = static_cast<int>(y * cellsPerMeter);
    int value = readCellValue(cellX, cellY);
    return {value, cellX, cellY};
}
