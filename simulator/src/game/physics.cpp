#include "simulator.h"
#include "grid.h"
#include "gc_path_search.h"
#include "fast_math.h"
#include "gc_movement.h"
#include "segment.h"

using namespace std;

// This file copies the base game unit physics (docs/game/movement.md): turning, friction and the
// speed cap, then the collision push, the blocking terrain slide and the slope rescue. Two
// fixes and one change of the formation modes differ from the game; their comments say so.

namespace {

constexpr float pushGapM = 0.3f;        // gap between bodies after a push
constexpr float minPushSpeed = 0.2f;
constexpr float slowPushSpeed = 0.1f;                  // slower units get `minPushSpeed`
constexpr float minPushedAwaySpeed = -0.1f;            // see `pushOut()`
constexpr float minPushDistanceSquared = 1e-5f;        // closer centers give no push direction
constexpr int slopeRescueDirectionCount = 4;           // +x, -x, +y and -y
constexpr float slopeRescueStepCells = 0.5f;
constexpr float slopeRescueMaxCells = 20.0f;        // fix: the game searches without end
constexpr float slideOffsetCells = 0.55f;           // slide end, from the blocking cell center
constexpr float sideCooldownSec = 2.0f;             // shortest time between two side flips
constexpr float hitReachCells = 1.0f;               // see `tryMoveWithoutSlide()`
constexpr int noUnit = -1;


// `findOverlappingUnit` returns the first unit whose body overlaps the body of `index`,
// or `noUnit`. Carried units are skipped.
int findOverlappingUnit(int index) {
    const sim::Unit_ &unit = sim::Units[index];
    for (int i = 0; i < sim::UnitCount; i++) {
        const sim::Unit_ &other = sim::Units[i];
        if (i == index || other.isCarried)
            continue;
        float r = unit.type->radius + other.type->radius;
        float d2 = vecLenSquared(vecSub(other.position, unit.position));
        if (d2 < squared(r))
            return i;
    }
    return noUnit;
}


// `getSlideCoordinate` returns where a blocking terrain slide puts the unit on one axis: just
// outside the cell, `slideOffsetCells` from its center, on the side that `move` came from.
//
//   One axis, for a move toward higher coordinates (`move` > 0):
//
//     slide end          blocking cell
//         x     [------------o------------]
//         |<-- 0.55 cell --->|
//                        cell center
//
float getSlideCoordinate(float center, float move) {
    float offset = gc::cellSideM * slideOffsetCells;
    if (move <= 0)
        return center + offset;
    return center - offset;
}


// `tryMoveWithoutSlide` returns whether the game's ray from `old_position` to `new_position` is
// clear, else slides like `WallSlide` (0x511170): beside the hit cell side, with no speed across.
bool tryMoveWithoutSlide(sim::Unit_ &unit, V2 old_position, V2 &new_position) {
    V2 from = old_position;
    V2 to = new_position;
    int terrain_class = unit.type->terrainClass;
    int index = gc::castRay(from.x, from.y, to.x, to.y, terrain_class);
    if (index == gc::noHitCellIndex)
        return true;

    // Fix: for a tiny move along a cell edge, the game's ray can return a blocking cell hundreds
    // of meters away. The formation modes treat a move as clear when the hit cell is that far.
    int x = sim::getCellX(index);
    int y = sim::getCellY(index);
    V2 center = sim::getCellCenter(x, y);
    float reach = hitReachCells * gc::cellSideM;
    bool is_hit_off_ray = segment::measureDistance(center, from, to) > reach;
    if (sim::isFormationMode() && is_hit_off_ray)
        return true;

    // A last ray step along y means that the ray entered the cell across an edge of constant y.
    if (gc::readLastRaySide() == gc::yBorderRaySide) {
        unit.velocity.y = 0;
        new_position.y = getSlideCoordinate(center.y, new_position.y - old_position.y);
    } else {
        unit.velocity.x = 0;
        new_position.x = getSlideCoordinate(center.x, new_position.x - old_position.x);
    }
    return false;
}


// `pushOut` pushes the unit `index` out of `other` to touching distance plus `pushGapM`, like
// the game's collision push, or back to `old_position` with false when it then overlaps a unit.
bool pushOut(int index, const sim::Unit_ &other, V2 old_position) {
    // With coincident centers, `away` stays zero and the unit lands on the center of `other`.
    sim::Unit_ &unit = sim::Units[index];
    V2 offset = vecSub(unit.position, other.position);
    float d = vecLen(offset);        // center distance
    V2 away = V2{
        .x = 0,
        .y = 0,
    };
    if (squared(d) > minPushDistanceSquared)
        away = vecMult(offset, 1 / d);
    float r = other.type->radius + unit.type->radius;        // sum of radii
    float d_push = r + pushGapM;                             // distance after push
    unit.position = vecAdd(other.position, vecMult(away, d_push));

    // A unit that moves toward `other` faster than 0.1 m/s loses that velocity component.
    // Otherwise it gains its own speed away from `other`, or `minPushSpeed` when nearly still.
    float v_away = vecDot(away, unit.velocity);        // speed away from `other`
    if (v_away >= minPushedAwaySpeed) {
        float speed = vecLen(unit.velocity);
        float v_push = speed < slowPushSpeed ? minPushSpeed : speed;
        unit.velocity = vecAdd(unit.velocity, vecMult(away, v_push));
    } else {
        unit.velocity = vecSub(unit.velocity, vecMult(away, v_away));
    }
    if (findOverlappingUnit(index) != noUnit) {
        unit.position = old_position;
        return false;
    }
    return true;
}


// `rescueFromSlope` moves a unit off a blocking cell to the first free point of the axis lines,
// in half-cell steps like the game (0x511000), but stops after `slopeRescueMaxCells` cells.
//
//   Order of the candidates at each distance, in map view with north up:
//
//             3 (+y)
//      2 (-x) o  1 (+x)
//             4 (-y)
//
void rescueFromSlope(sim::Unit_ &unit) {
    int terrain_class = unit.type->terrainClass;
    float d_cells = slopeRescueStepCells;        // search distance in cells
    while (d_cells < slopeRescueMaxCells) {
        float d = gc::cellSideM * d_cells;
        V2 position = unit.position;
        V2 candidates[slopeRescueDirectionCount] = {
            V2{
                .x = position.x + d,
                .y = position.y,
            },
            V2{
                .x = position.x - d,
                .y = position.y,
            },
            V2{
                .x = position.x,
                .y = position.y + d,
            },
            V2{
                .x = position.x,
                .y = position.y - d,
            },
        };
        for (int i = 0; i < slopeRescueDirectionCount; i++) {
            V2 candidate = candidates[i];
            if (grid::getCellAt(candidate.x, candidate.y) <= terrain_class) {
                unit.position = candidate;
                return;
            }
        }
        d_cells += slopeRescueStepCells;
    }
}


// `applyPhysics` resolves the collisions of `index` after its move from `old_position`,
// like the game's `Physics` (0x510b20): collision push, blocking terrain slide, slope rescue.
void applyPhysics(int index, V2 old_position) {
    // Change of the formation modes: units of parked squads are never pushed, unless
    // `--parkedpush` is on. A failed push ends the physics of this tick.
    sim::Unit_ &unit = sim::Units[index];
    int other_index = findOverlappingUnit(index);
    bool is_parked = !sim::isSquadBusy(sim::Squads[unit.squadIndex]);
    bool is_never_pushed = !switches::IsParkedPushOn && sim::isFormationMode() && is_parked;
    bool must_push = other_index != noUnit && !is_never_pushed;
    if (must_push && !pushOut(index, sim::Units[other_index], old_position))
        return;

    // As in the game, the slide is tried up to three times. When the third try is still
    // blocked, the integrated position stays and the slope rescue is skipped. TODO: confirm.
    V2 new_position = unit.position;
    unit.isTerrainSliding = false;
    if (!tryMoveWithoutSlide(unit, old_position, new_position)) {
        unit.isTerrainSliding = true;
        bool is_clear = tryMoveWithoutSlide(unit, old_position, new_position);
        if (!is_clear)
            is_clear = tryMoveWithoutSlide(unit, old_position, new_position);
        if (!is_clear)
            return;

        // A slide flips the preferred avoidance side, at most once per `sideCooldownSec`;
        // `!` swaps `avoidanceTurnLeft` (0) and `avoidanceTurnRight` (1) of movement.cpp.
        if (unit.sideCooldownSec < 0) {
            unit.sideCooldownSec = sideCooldownSec;
            unit.avoidanceTurnSide = unit.avoidanceTurnSide == 0 ? 1 : 0;
        }
        unit.avoidTicks = sim::avoidTicks;
        unit.position = new_position;
    }
    // A cell value above the terrain class of the unit blocks it.
    int cell = grid::getCellAt(unit.position.x, unit.position.y);
    if (cell > unit.type->terrainClass)
        rescueFromSlope(unit);
}

}        // --------------------- END namespace ---------------------


// `physics::turn` turns `unit` by `steering` times its turn rate, like the game's `Turn`
// (0x511560). The steering is clamped to full lock, -1 to 1, and the angle wraps around at 2 pi.
void physics::turn(sim::Unit_ &unit, float steering) {
    float s = clampFloat(steering, -1, 1);
    unit.recentTurnRate = unit.type->turnRate * s;
    unit.angle += unit.type->turnRate * sim::TickSec * s;
    if (unit.angle >= 2 * pi)
        unit.angle -= 2 * pi;
    if (unit.angle < 0)
        unit.angle += 2 * pi;

    // The angle runs from +y toward +x, clockwise in map view with north up:
    //
    //        +y (angle 0)
    //         ^    / heading
    //         |   /
    //         |  /  angle
    //         | /
    //         o------> +x (angle pi / 2)
    //
    unit.heading = V2{
        .x = sin(unit.angle),
        .y = cos(unit.angle),
    };
}


// `physics::applyFriction` slows `unit` by its friction and caps its speed at its top speed, like
// the game's `Friction` (0x50fdf0). A velocity component that friction would reverse becomes 0.
void physics::applyFriction(sim::Unit_ &unit) {
    float speed = vecLen(unit.velocity);
    if (speed > 0) {
        V2 direction = vecMult(unit.velocity, 1 / speed);
        float loss = unit.type->friction * sim::TickSec;
        V2 v = vecSub(unit.velocity, vecMult(direction, loss));        // velocity after friction
        if (v.x * unit.velocity.x <= 0)
            v.x = 0;
        if (v.y * unit.velocity.y <= 0)
            v.y = 0;
        unit.velocity = v;
    }
    float top_speed = unit.topSpeed;
    if (vecLenSquared(unit.velocity) > squared(top_speed))
        unit.velocity = vecMult(unit.velocity, top_speed / vecLen(unit.velocity));
}


// `physics::integrate` moves `index` by its velocity for one tick, keeps it within the map
// bounds like the game's `Integrate` (0x5109e0), and then resolves its collisions.
void physics::integrate(int index) {
    sim::Unit_ &unit = sim::Units[index];
    V2 old_position = unit.position;
    unit.position = vecAdd(unit.position, vecMult(unit.velocity, sim::TickSec));
    float low = gc::mapEdgeMarginM;
    float high = gc::mapSideM - gc::mapEdgeMarginM;
    unit.position.x = clampFloat(unit.position.x, low, high);
    unit.position.y = clampFloat(unit.position.y, low, high);
    applyPhysics(index, old_position);
}
