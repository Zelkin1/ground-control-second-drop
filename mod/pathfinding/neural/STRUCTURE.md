# Structure of pathfinding/neural/

The [map of mod/](../../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that a function reads or writes, and a file name in parentheses after a function or a variable names the file that defines it. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
steering.cpp      -- driveWithPathing, recordTeacherDecision                    --> neural_driving.cpp
steering.cpp      -- isPathingActive                                            --> neural_net.cpp
Builds outside mod/ also call resetPathing, computeSquadField, findSquadField, getRemainingM, cacheAddedCosts,
forgetDistanceFields, isPlanningActive, isHandMadePlanningActive, buildInputs,
findSlotNearCenter, getMemberCenter, and loadWeights.

Calls between the files:
neural_driving.cpp -- forgetDistanceFields                                      --> distance_field.cpp
neural_driving.cpp -- buildInputs                                               --> neural_inputs.cpp
neural_driving.cpp -- isPathingActive, runNetwork                                   --> neural_net.cpp
neural_inputs.cpp -- findSquadField, followDistanceField, getRemainingM             --> distance_field.cpp

Variables shared between the files and with other folders:
neural:: settings and decision records (FramesPerDecision, IsSamplingOn, ActiveTeacherMode,
  UnitsDecisionInputs, UnitsDecisionOutputs, UnitsDecisionLabels, UnitsDecisionCount, FrameCount), defined in
  neural_driving.cpp: ActiveTeacherMode read by steering.cpp.
  Builds outside mod/ set the settings, count FrameCount up, and read the records.
neural::RandomState (neural_net.cpp), drawn from by runNetwork and seeded by builds outside mod/
sim::Units, sim::Squads, sim::UnitCount, sim::SquadCount (bridge.cpp, declared in sim.h), used
  by neural_driving.cpp and neural_inputs.cpp
switches::IsNeuralPathingOn (switches.cpp), read by neural_net.cpp

Includes between the files: neural_driving.cpp and neural_inputs.cpp include distance_field.h.
neural_driving.cpp also includes formation/formation.h and game/mover_steps.h, and
neural_inputs.cpp includes route/route.h. Every file but distance_field.cpp includes the folder header neural.h.
```

## distance_field.cpp: computes the distance fields that lead each squad to its destination

```
cacheAddedCosts: ClassCosts -- fillAddedCosts -- getCell (grid.cpp), getClearanceM (maps.cpp)
computeSquadField: Buckets, Fields -- cacheAddedCosts, isInBox, markSegmentBand, setBandBox, isOutside (grid.cpp)
  `-- spreadField -- pushCell
        `-- relaxNeighbors -- isInBox, pushCell
findSquadField: Fields
forgetDistanceFields: ClassCosts, Fields
getRemainingM -- findBandEntry -- getBoxThirds -- isInBox
followDistanceField -- findBandEntry, findDownhillStep -- getBoxThirds
```

## neural_driving.cpp: drives the squad members with the network, and records teacher decisions

```
driveWithPathing: UnitsDecisionOrderSec, UnitsDecisionInputs, UnitsDecisionOutputs, IsSamplingOn -- runNetwork (neural_net.cpp)
  |-- isStopDue, steerToward (steering.cpp), steerTo, accelerateTowardSpeed (mover_steps.cpp)
  `-- recordDueDecision: FramesPerDecision, FrameCount, UnitsDecisionCount, UnitsDecisionInputs, UnitsDecisionLabels, ActiveTeacherMode
        `-- buildInputs (neural_inputs.cpp), computeTeacherLabel (steering.cpp)
recordTeacherDecision: UnitsDecisionOrderSec, UnitsDecisionOutputs -- recordDueDecision
resetPathing: UnitsDecisionOrderSec -- forgetDistanceFields (distance_field.cpp)
isPlanningActive: ActiveTeacherMode -- isPathingActive (neural_net.cpp)
isHandMadePlanningActive -- isPlanningActive
```

## neural_inputs.cpp: builds the network inputs of one squad member

```
buildInputs -- putOwnInputs
  |-- putGoalInputs -- putLocalPoint, findSquadField, followDistanceField, getRemainingM (distance_field.cpp), isWayClear (maps.cpp)
  |-- putSquadInputs -- findSlotNearCenter, putLocalPoint, putLocalVelocity
  |     `-- summarizeSquad -- getMemberCenter
  |-- putTerrainInputs -- getClearanceM (maps.cpp), measureFreeDistance (route.cpp)
  |-- putNeighborInputs -- insertNearest, putLocalPoint, putLocalVelocity
  `-- putOtherSquadsInputs -- getMemberCenter, insertNearest
        `-- putOneSquadInputs -- putLocalPoint, putLocalVelocity, summarizeSquad
              `-- findSquadField, followDistanceField, getRemainingM (distance_field.cpp)
findSlotNearCenter -- getMemberCenter, findSquadField, followDistanceField, getRemainingM (distance_field.cpp)
getMemberCenter
```

## neural_net.cpp: loads the network weights and runs the network

```
loadWeights: LoadedNet, Weights -- isMatchingHeader, transposeWeights
isPathingActive: LoadedNet
runNetwork: LoadedNet, Weights, RandomState -- runOutputLayer
  `-- runHiddenLayer -- approximateTanh
```
