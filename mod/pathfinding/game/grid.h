#pragma once

// These functions read and write the terrain values of the cells in the game's terrain grid, or
// in a copy that the calling thread selects. A unit can enter the cells whose value is at most
// its terrain class. The functions also work in builds outside mod/ that map `gc.exe` at its
// base address.

#include <cstdint>
#include <tuple>

namespace grid {

// `grid::isOutside` returns true when the cell lies outside the 1024 x 1024 grid.
bool isOutside(int x, int y);

// `grid::setCell` writes the terrain value of one cell, from 0 to 3 (cliffs), in the grid that
// `grid::getActive` returns. Cells outside the grid are ignored.
void setCell(int x, int y, int value);

// `grid::getCell` returns the terrain value of one cell, from 0 to 3 (cliffs), in the grid that
// `grid::getActive` returns. Cells outside the grid read as `gc::cliffCellValue`.
int getCell(int x, int y);

// `grid::useCopy` selects `copy`, `gc::gridBytes` bytes owned by the caller, for the calling
// thread, or the game grid for `nullptr`. Game functions such as `gc::castRay` ignore the copy.
void useCopy(uint8_t *copy);

// `grid::getActive` returns the grid used by the cell functions on the calling thread, with four
// cells per byte (docs/game/path_search.md).
const uint8_t *getActive();

// `grid::getCellAt` returns the terrain value at a map point in meters, or `gc::outsideCellValue`
// when the point lies on or outside the map edge.
int getCellAt(float x, float y);

// `grid::getCellAndCoordinatesAt` returns the value of `grid::getCellAt`, then the x and y
// coordinates of the cell, which are both 0 when the point lies on or outside the map edge.
std::tuple<int, int, int> getCellAndCoordinatesAt(float x, float y);

}
