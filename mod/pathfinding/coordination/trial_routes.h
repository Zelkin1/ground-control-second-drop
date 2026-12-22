// This header exposes the trial reroutes (trial_routes.cpp) to squad coordination
// (moving_ahead.cpp). In a trial, blocking discs ("stamps") are placed on the grid, and a trial
// route that avoids them is searched for one squad, or for both squads of a head-on pair, so that
// a squad is rerouted only when the new route helps. After a trial route is taken, the caller
// starts the real route search with the stamps of that trial.
#pragma once

#include "sim.h"
#include "motion_prediction.h"

namespace coord {

constexpr int trialRouteCount = 2;               // one trial route per squad of a head-on pair
constexpr int firstSquadTrialIndex = 0;          // index of the first squad in trial arrays
constexpr int secondSquadTrialIndex = 1;         // index of the second squad in trial arrays
constexpr float corridorMarginSec = 2.0f;        // corridor time added at both ends of the waits

// `coord::addCorridorStamps` adds stamps for the route searches of `ReroutingSquad` along the
// stretch of the `AvoidedSquad` route covered by its formation around the predicted waits.
void addCorridorStamps(sim::Squad_ &ReroutingSquad,
                       const sim::Squad_ &AvoidedSquad,
                       const PredictedMotion_ &AvoidedSquadMotion,
                       const WaitPrediction_ &Prediction);

// `coord::beginTrial` stores the arrival time on the current route, with `waitSec` of waits,
// and starts a move-ahead reroute without stamps, which overwrites `Squad.isRerouting`.
void beginTrial(sim::Squad_ &Squad, const PredictedMotion_ &Motion, float waitSec);

// `coord::endRejectedTrial` sets `Squad.isRerouting` back to `wasRerouting`, saved before
// `coord::beginTrial`, and turns the move-ahead stamps off.
void endRejectedTrial(sim::Squad_ &Squad, bool wasRerouting);

// `coord::runTrialSearches` returns the taken trial route of `FirstSquad`, stored until the next
// call, or `nullptr`. A search that meets another squad stamps its corridor and runs again.
const TrialRoute_ *runTrialSearches(sim::Squad_ &FirstSquad,
                                    sim::Squad_ *SecondSquad,        // nullptr for a lone squad
                                    const PredictedMotion_ &FirstSquadMotion,
                                    const PredictedMotion_ &SecondSquadMotion,
                                    float sideSign,        // pass side: 1 right, -1 left, 0 both
                                    // per squad: its final trial route lies on the wrong side
                                    std::span<bool, trialRouteCount> areRoutesOnWrongSide);

// `coord::addSideStamps` stamps discs beside the route of `Squad`, opposite to `sideSign`, that
// push the route `shift` aside, from a fixed distance ahead of the front with `isEarlyStart`.
void addSideStamps(sim::Squad_ &Squad,
                   const PredictedMotion_ &Motion,
                   const WaitPrediction_ &Prediction,
                   float sideSign,        // pass side: 1 right of the route, -1 left
                   float shift,
                   bool isEarlyStart);

// `coord::addPassStamps` stamps discs beside the route of a passing squad, opposite to the pass
// side, along the pass window of `PassPrediction`, so that the new route lies `gap` aside.
void addPassStamps(sim::Squad_ &PassingSquad,
                   const PredictedMotion_ &PassingSquadMotion,
                   const WaitPrediction_ &PassPrediction,
                   float sideSign,        // pass side: 1 right of the route, -1 left
                   float gap);

}
