// This file measures squad shapes and applies the speed caps that coordinate moving squads with
// each other.

#include "sim.h"
#include "coordination.h"
#include "tuning.h"

using namespace std;

namespace {

constexpr float suspensionSec = 5.0f;              // length of each coordination suspension
constexpr float waitingSpeedCap = 0.2f;            // speed caps below this count as waiting
constexpr float maxSpeedCapWaitSec = 15.0f;        // longest wait before a suspension

}        // --------------------- END namespace ---------------------


// `coord::measureShape` measures the squad, member radii included: the front edge and half width
// in the formation frame, the rear edge as a route distance, and the slowest member's top speed.
//
//   Formation frame of the member slots o, facing along the route, with the anchor A at the
//   origin:
//
//                ^ y (ahead)
//         o      |      o   <- frontM: largest y + radius
//                A-------> x
//         o      |      o
//      |<------->|<------->|   halfWidthM: largest |x| + radius, on either side
//
tuple<float, float, float, float> coord::measureShape(const sim::Squad_ &Squad) {
    float frontM = 0;
    float halfWidthM = 0;
    float topSpeed = tuning::largeValue;
    float rearProgress = tuning::largeValue;

    for (const sim::Unit_ &Member : sim::getSquadMembers(Squad)) {
        float radius = Member.type->radius;
        topSpeed = fmin(topSpeed, Member.topSpeed);
        frontM = fmax(frontM, Member.slotOffset.y + radius);
        rearProgress = fmin(rearProgress, Member.routeProgress - radius);
        halfWidthM = fmax(halfWidthM, fabs(Member.slotOffset.x) + radius);
    }
    return {frontM, halfWidthM, rearProgress, topSpeed};
}


// `coord::coordinateSquads` caps the speed of each squad in the current tick at the yield cap of
// `coord::avoidMovingAhead()`; no cap with `--squadscoordination` off or coordination suspended.
void coord::coordinateSquads() {
    for (sim::Squad_ &Squad : span(sim::Squads, sim::SquadCount)) {
        Squad.ignoreCoordinationSec -= sim::TickSec;
        Squad.speedCap = switches::IsSquadCoordinationOn ? Squad.yieldSpeedCap : tuning::noLimit;

        // The wait timer runs on the yield cap even while coordination is suspended.
        if (Squad.speedCap < waitingSpeedCap)
            Squad.speedCapWaitSec += sim::TickSec;
        else
            Squad.speedCapWaitSec = 0;

        // Suspending after a long wait keeps two yielding squads from blocking each other.
        if (Squad.speedCapWaitSec > maxSpeedCapWaitSec) {
            Squad.speedCapWaitSec = 0;
            Squad.ignoreCoordinationSec = suspensionSec;
        }
        if (Squad.ignoreCoordinationSec > 0)
            Squad.speedCap = tuning::noLimit;
    }
}
