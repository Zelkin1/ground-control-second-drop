// This header exposes squad coordination to the other pathfinding files: the stamps of parked
// squads in the grid (stamping.cpp), the early re-routes around other squads (reroute.cpp and
// moving_ahead.cpp), and the speed caps of squads that yield (coordination.cpp).
#pragma once

#include <span>
#include <tuple>

#include "sim.h"

namespace coord {

// `coord::stampParked` marks the cells under parked units (or, in a re-route of `MovingSquad`,
// parked and move-ahead discs) as cliffs, except `start` and `end` and crushable infantry.
void stampParked(const sim::Squad_ &MovingSquad, V2 start, V2 end);

// `coord::stampParkedForSearch` does the same with the search radii of the move-ahead discs.
void stampParkedForSearch(const sim::Squad_ &MovingSquad, V2 start, V2 end);

// `coord::unstampParked` restores the stamped cells.
void unstampParked();

// Undo log of the stamps of one thread.
struct UndoLog_ {
    int count;              // stamped cells that `coord::unstampParked` will restore
    int nestedCount;        // stamps that started while cells were still stamped
};

// `coord::takeStampCounts` returns the undo log counts of the current thread, and resets the
// nested count, so that each call counts the nested stamps since the previous one.
UndoLog_ takeStampCounts();

// `coord::freeParkingPositions` moves each final parking position that overlaps a parked
// unit to the nearest free spot (part of `--smoothroute`).
void freeParkingPositions(const sim::Squad_ &Squad, std::span<float> parkingPos);

// `coord::shiftParkingPositions` moves the final formation and route end to the nearest spot
// within 50 m clear of the parked squads (part of `--smoothroute`), else moves nothing.
void shiftParkingPositions(sim::Squad_ &Squad, std::span<float> parkingPos);

// Box of the cells stamped on the current thread; a worker of `--setupthreads` takes a copy.
extern thread_local sim::StampBox_ StampBox;

// `coord::getStampDistanceCells` returns the larger of the x and y cell distances from a cell
// to the stamp box, a lower bound on the distance to any stamped cell.
int getStampDistanceCells(int x, int y);

// `coord::rerouteAroundParked` re-routes the moving squads whose routes pass `ParkedSquad` (part
// of `--smoothroute`).
void rerouteAroundParked(const sim::Squad_ &ParkedSquad);

// `coord::avoidParkingAhead` re-routes `Squad` early around a squad that will park on its way
// (part of `--smoothroute`).
void avoidParkingAhead(sim::Squad_ &Squad);

// `coord::updateSettled` marks a squad settled once all its members park at the route end, and
// then re-routes the moving squads that would pass it.
void updateSettled(sim::Squad_ &Squad);

// `coord::avoidMovingAhead` predicts the waits of `Squad` for other moving squads, and
// re-routes it or slows it down early (`--squadscoordination`, with `--smoothroute`).
void avoidMovingAhead(sim::Squad_ &Squad);


// `coord::measureShape` returns the forward reach and half width of the slots of `Squad`, the
// route distance of its rear member edge, and the top speed of its slowest member.
std::tuple<float, float, float, float> measureShape(const sim::Squad_ &Squad);

// `coord::coordinateSquads` sets the speed cap of each squad for the current tick from its yield
// speed cap, and pauses coordination for a squad that the cap held nearly still for too long.
void coordinateSquads();

}
