# Simulator parameters

This file lists the simulator constants that have a physical meaning: distances, times, speeds, angles, rates and shares of such values. Each table gives the constant's name in the code, its value, its unit, and what it sets. Each section heading names the file that defines its constants, and a row names another file when its constant is defined there. A file name is relative to `simulator/src/` when that folder holds the file, else to `mod/pathfinding/`. A name that starts with `mod/` is relative to the project root.

The file has four parts:

- Base game: The values of Ground Control itself. The simulator copies them from the gc.exe code and from the game's unit files, and it does not change them.
- Our changes: The values for the behavior that the simulator adds to the game. This part covers formation following, the coordination between squads, and the few points where the simulator changes the base game movement.
- Testing: The values that serve only the tests. They do not change how units move.
- Tuning status: Which values of "Our changes" were tuned by tests of several values, and which were not tuned yet.

In the first three parts, the sections follow the order in which a move happens.

## Terms

- Blocking terrain is the map cells that a unit cannot cross, such as cliffs, rocks, trees and buildings. Free terrain is the ground that it can cross. A passage is free terrain between blocking terrain.
- The clearance of a point is its distance to the closest blocking terrain.
- The simulator has three modes: the original game mode (`--avoid original`), the form mode (`--avoid form`) and the coord mode (`--avoid coord`). The form and coord modes are the formation modes.
- A route is the path that a squad follows to its destination. The base game path search (the gc.exe path search) gives its corners, the route corners. An expansion is one step of that search.
- The front unit of a squad is the member closest to the destination at the order. The top speed of a squad is the top speed of its slowest member.
- A control point is a point that shapes the curved route that replaces the route. The curve passes near the control points, not through them.
- A curve position is a point on the curved route, about every 4 m. The clearance tests run at the curve positions, and the curve positions become the points of the route that the squad drives.
- A clearance test checks the clearance at one curve position. It measures the width of the passage with two rays across the curve, and it checks that a circle around the curve position holds no blocking terrain. The wanted clearance is the clearance that the curve needs at a curve position. A cramped position is a curve position with less than the wanted clearance.
- A displacement moves the control points near a cramped position sideways, away from the blocking terrain. The displacements run in iterations, and each iteration goes over the whole curve once.
- The route smoothing set-up is the work that turns a squad's route into the curved route and lays out its lanes and slots.
- The anchor is a point that moves along the route at the speed of the squad, and the formation is built around it. Each member has a slot, a point that moves with the anchor, and a final parking position, where the member stops at the destination. Members can swap slots, so that their ways to their slots stay short.
- A lane is the path of one slot beside the route. A lane cross-section holds the values of all lanes at one distance along the route. The lane clamp limits the sideways offset of a lane, so that the body of the widest member keeps clear of blocking terrain.
- Where the lanes fit next to each other, the squad drives in square formation. Where they do not fit, it drives in column formation: one member behind the other, down the middle of the passage. The column gap is the gap between two members in column formation.
- The reach of a unit is the distance at which it counts its current waypoint as reached.
- A parked squad is a squad that neither moves nor searches.
- A squad gives way when it slows down or waits so that another squad can go first.
- A detour is a way around blocking terrain that the base game path search finds for one unit that makes no progress. A re-route is a new path search of a moving squad around a squad that parks on its way.
- A share of friction is a deceleration given as a share of the unit's friction.
- A tick is one step of the game, one frame long (about 5.6 ms), in which every unit moves once.

## Base game

Every value in this part is a value of the game. The simulator uses it as it is in all modes. Where the form and coord modes behave differently, they use the values of the part "Our changes".

### Map and time

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `gc::cellSideM` | 6.25 | m | Width of one square map cell, which is either free terrain or blocking terrain for each unit type (mod/game/gc_path_search.h). |
| `gc::gridCellsPerSide` | 1024 | cells | Number of cells along each side of the square map (mod/game/gc_path_search.h). |
| `gc::mapSideM` | 6400 | m | Side of the square map, `gc::gridCellsPerSide` cells of `gc::cellSideM` each (mod/game/gc_path_search.h). |
| `gameFrameSec` | 0.0056 | s | Length of one tick: the game moves every unit once per frame, with the frame time as its time step, and the mod logs show frames of 5.3 to 5.8 ms (simulator/src/simulator.h). `--tick SECONDS` sets another step, such as 0.04 s. The game mod steps by the measured time of each frame. |
| `gc::mapEdgeMarginM` | 10 | m | Least distance of a unit from each map edge: Integrate (0x5109e0) clamps each move to stay this far inside the map (mod/game/gc_movement.h, used in game/physics.cpp). |

### Unit types (units.cpp)

The values come from the game's unit files (the .ENT files in Data0.sdf, with the newer values in DATA2.sdf). A unit file without `TurnOffset` gets the game's default close range of 5. The scenarios use the Crayven unit types, and `--faction` replaces each one by the unit type of the same role in the Order of the New Dawn or in Phoenix.

| Unit type | Faction | Radius (m) | Top speed (m/s) | Acceleration (m/s²) | Friction (m/s²) | Turn rate (rad/s) | Close range (m) | Units per squad |
|---|---|---|---|---|---|---|---|---|
| `mediumTank` (cc_mediumtank) | Crayven | 3.5 | 20 | 70 | 65 | 1.5 | 5 | 4 |
| `lightTank` (cc_lighttank) | Crayven | 3.5 | 28 | 87 | 80 | 1.8 | 10 | 4 |
| `heavyTank` (cc_heavytank) | Crayven | 6.0 | 15 | 87 | 80 | 0.9 | 12 | 2 |
| `marine` (cc_marine) | Crayven | 1.0 | 8 | 110 | 100 | 3.2 | 5 | 8 |
| `commandApc` (cc_commandapc) | Crayven | 4.1 | 20 | 70 | 65 | 1.7 | 5 | 1 |
| `scoutVehicle` (cc_scoutvehicle) | Crayven | 3.29 | 32 | 75 | 65 | 2.2 | 15 | 3 |
| `artilleryVehicle` (cc_artilleryvehicle) | Crayven | 5.9 | 15 | 90 | 85 | 1.5 | 5 | 1 |
| `jaeger` (cc_jaeger) | Crayven | 1.3 | 13 | 150 | 100 | 2.2 | 5 | 4 |
| `orderMediumTank` (wc_mediumtank) | Order | 5.0 | 28 | 80 | 70 | 2.2 | 11 | 4 |
| `orderLightTank` (wc_lighttank) | Order | 6.5 | 30 | 45 | 30 | 2.2 | 10 | 4 |
| `orderHeavyTank` (wc_heavytank) | Order | 5.8 | 25 | 90 | 75 | 2.2 | 10 | 2 |
| `orderCrusader` (wc_crusader) | Order | 1.3 | 8 | 110 | 100 | 2.5 | 5 | 8 |
| `orderCommandApc` (wc_commandapc) | Order | 4.5 | 28 | 90 | 75 | 2.2 | 10 | 1 |
| `orderScoutVehicle` (wc_scoutvehicle) | Order | 3.0 | 37 | 125 | 105 | 2.6 | 100 | 3 |
| `orderArtilleryVehicle` (wc_artilleryvehicle) | Order | 4.5 | 21 | 27 | 15 | 2.2 | 5 | 1 |
| `orderTemplar` (wc_templar) | Order | 1.3 | 13 | 110 | 100 | 4.0 | 5 | 4 |
| `faithful` (wc_faithful) | Order | 1.3 | 10 | 110 | 100 | 4.0 | 5 | 12 |
| `phoenixMediumTank` (px_mediumtank) | Phoenix | 5.6 | 23 | 70 | 68.5 | 1.1 | 5 | 4 |
| `phoenixLightTank` (px_lighttank) | Phoenix | 5.1 | 29 | 87 | 84 | 1.1 | 10 | 4 |
| `phoenixHeavyTank` (px_heavytank) | Phoenix | 6.1 | 19 | 87 | 86 | 1.1 | 12 | 2 |
| `phoenixBasic` (px_basic) | Phoenix | 1.0 | 8 | 110 | 100 | 3.2 | 5 | 8 |
| `phoenixCommandApc` (px_commandapc) | Phoenix | 4.1 | 23 | 70 | 67 | 1.7 | 5 | 1 |
| `phoenixScoutTank` (px_scouttank) | Phoenix | 3.29 | 34 | 75 | 70 | 1.7 | 15 | 3 |
| `phoenixArtilleryVehicle` (px_artilleryvehicle) | Phoenix | 6.5 | 18 | 90 | 88.5 | 0.9 | 5 | 1 |
| `phoenixSniper` (px_sniper) | Phoenix | 1.0 | 13 | 110 | 100 | 3.2 | 5 | 3 |

Friction is the speed that a unit loses each second. The close range is the distance at which the game's steering changes its behavior near a waypoint. The Order and Phoenix vehicles are hover units in the game, and the simulator moves them as vehicles. The game steers and moves them like vehicles too, with terrain class 1; only their drawn height and tilt differ (docs/game/movement.md, "Hover movers").

### Armor profiles (units.cpp)

Each ground unit type has four armor profiles in MANAGEMENTDATA/ARMOR.TXT. The game multiplies a unit's top speed by its profile's speed modifier (0x4f9fd0), but not its acceleration, friction or turn rate. `--profile` sets the profile of every unit.

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `profileSpeedModifier` (balanced) | 1 | factor of top speed | Top speed of a unit with the Balanced profile. |
| `profileSpeedModifier` (defensive) | 0.75 | factor of top speed | Top speed of a unit with the Defensive profile. |
| `profileSpeedModifier` (offensive) | 0.75 | factor of top speed | Top speed of a unit with the Offensive profile. |
| `profileSpeedModifier` (speed) | 1.2 | factor of top speed | Top speed of a unit with the Speed profile. |

### Speed booster (scenarios.cpp)

In every tick, the game sets the top speed and the acceleration of a unit back to their base values and then applies the active effects (0x4fb940). The speed booster of SPEED.ATM is one of these effects. `--boost SECONDS` gives it to every unit from that time on. A negative time means a boost that began before the order. For tests, `--boostcycle SECONDS` instead switches the boost on and off, each for that long, and `--booststagger SECONDS` starts it that much later for each squad index.

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `boosterFactor` | 1.5 | factor | Top speed and acceleration of a boosted unit, as a factor of its base values. |
| `boosterSec` | 60 | s | Time that the speed booster lasts. |

### Formation layouts (mod/game/gc_movement.h)

The formation layout of the game puts `n` final parking positions in rows across the facing ([docs/game/movement.md](game/movement.md#final-parking-positions-formation-layout), "Final parking positions"). `--layout` sets the formation type of every squad.

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `gc::squareFormationType` | 1 | formation type | Square layout (`--layout square`): about √n positions per row. |
| `gc::lineFormationType` | 0 | formation type | Line layout (`--layout line`): all positions in one row. |

### Units (game/movement.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `stopReachM` | 7 | m | Reach of a unit that stands or must stop, so it counts its waypoint as reached within 7 m (sim.h). |
| `midReachM` | 1 | m | Reach of every waypoint before the last one of a move, so units drive close to each corner (sim.h). |
| `waitTimerAtOrderSec` | -3 | s | Start value of the wait timer of a unit after a new order, so waits start only once it counts up (sim.h). |
| `waypointToleranceM` | 1 | m | The path search of a new move can end this close to its waypoint instead of exactly on it. |
| `reachEpsilonM` | 0.1 | m | A reach this much larger than the reach of the last waypoint skips the new search toward it. |
| `arrivalStopDistanceM` | 3 | m | Braking before a waypoint aims to bring the unit to a stop this short of the waypoint. |
| `brakingStartFraction` | 0.5 | share of friction | Braking starts where the unit could stop by slowing with this share of its friction. |
| `waypointBehindM` | -0.2 | m | A waypoint that lies below this distance along the heading of the unit counts as behind it. |
| `behindThrottle` | 0.5 | share of acceleration | Throttle that the steering uses while it turns the unit toward a waypoint behind it. |
| `minThrottle` | 0.6 | share of acceleration | Smallest throttle that the steering uses toward a waypoint ahead of the unit. |
| `reorientDoneCosine` | 0.95 | cosine | A turn on the spot toward a new direction ends once the unit faces within about 18 degrees of it. |
| `queryRadiusFactor` | 1.1 | factor of radius | The search for units in the way widens the radius of the unit by this factor. |
| `queryRadiusMarginFactor` | 1.25 | factor of radius | The base game avoidance (AvoidUnits) also widens the radius of the unit by this factor before that search. |
| `lastWaypointTurnCosine` | 0.7 | cosine | A unit that drives to its last waypoint first turns to face its final parking position when that lies more than about 45.6 degrees off its heading. |
| `parkingQueryShortfallM` | 1 | m | The check for units in the way of that turn ends this short of the final parking position. |
| `lookDistanceFactor` | 0.6 | share of distance | The corridor that a unit checks for units in its way spans this share of the distance to its waypoint. |
| `maxLookRadii` | 4 | unit radii | Longest corridor that a unit checks for units in its way, in radii of the unit. |
| `minLookRadii` | 1.5 | unit radii | Shortest corridor that a unit checks, in radii of the unit, also when the corridor is halved. |
| `behindLookFactor` | 0.5 | factor | The corridor that a unit checks for units in its way halves when the unit faces away from its waypoint. |
| `maxBlockerTangentSquared` | 100000 | m² | Squared distance beyond which no corridor reaches a unit in the way, about 316 m. |
| `newBlockerRadii` | 2.4 | unit radii | A new unit in the way at least this far away makes the unit pick a new side for its avoidance turn (a hard turn to one side, around the unit in the way). |
| `avoidTicks` | 5 | ticks | Time that an avoidance turn or a blocking terrain slide marks a unit as avoiding, which is 28 ms at a frame of 5.6 ms (sim.h). |
| `drivingOnAvoidTicks` | 2 | ticks | A unit in the way that has avoided for at most this long still counts as driving on. |
| `waitSec` | 2 | s | Time that a unit waits behind a faster unit in its way before it makes an avoidance turn around it. |
| `newWaitTimerLimitSec` | -2 | s | A unit does not wait while its wait timer is at this value or more, so it makes an avoidance turn instead. |

### Collisions and blocking terrain (game/physics.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `pushGapM` | 0.3 | m | Gap that a collision leaves between two bodies after it pushes them apart, so they no longer overlap. |
| `minPushedAwaySpeed` | -0.1 | m/s | Two units that move apart faster than this get no extra push speed from a collision. |
| `slowPushSpeed` | 0.1 | m/s | A pushed unit slower than this gets the speed `minPushSpeed` away from the other body. |
| `minPushSpeed` | 0.2 | m/s | Speed away from the other body that a collision gives a pushed unit slower than `slowPushSpeed`. |
| `slideOffsetCells` | 0.55 | cells | A blocking terrain slide (a slide along the side of a blocking cell) puts the unit this far from the center of the blocking cell, about 3.4 m. |
| `sideCooldownSec` | 2 | s | Blocking terrain slides flip the preferred avoidance turn side of a unit at most once in this time. |
| `slopeRescueStepCells` | 0.5 | cells | Step of the slope rescue, the search for free terrain when a unit ends up on a cell that blocks it, about 3.1 m. |

### Squads (game/squad.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `squadSearchBudget` | 60 | expansions per tick | The path search of a squad runs this many expansions in each tick, so a long search takes several ticks. |
| `squadSearchToleranceM` | 0 | m | The path search of a squad ends only exactly at its target, with no tolerance. |
| `minLastReachM` | 1 | m | Smallest reach of the last waypoint of a member, which is otherwise the radius of the member. |
| `stragglerWaitSec` | 20 | s | A squad counts as arrived this long after all its members but one stopped, even if that one still moves. |

## Our changes

Every value in this part belongs to the simulator. These values set formation following (`--avoid form`), the coordination between squads (`--avoid coord`), and the switches that turn each of their parts on or off.

### Changes to the base game movement

These values change the movement of the base game at a few points. Two of them fix faults of the game, and two change its behavior. The column "Fix or change" tells which.

| Constant | Value | Unit | Fix or change | What it sets |
|---|---|---|---|---|
| `sightTouchMarginM` | 0.5 | m | Change, formation modes only | A line of sight fails when it brings the unit this close to a unit of a parked squad (game/movement.cpp). |
| `slopeRescueMaxCells` | 20 | cells | Fix, all modes | The slope rescue gives up at 125 m and leaves the unit where it is, where the base game searches on (game/physics.cpp). |
| `hitReachCells` | 1 | cells | Fix, formation modes only | The slide jump guard: a blocking terrain slide ignores a hit cell further than this from its ray, so units no longer jump far (game/physics.cpp). |
| `fullSearchBudget` | 500 | expansions per tick | Change, all modes | With `--fullsearch true`, a squad search gets all its expansions in one tick, where the base game gives 60 (game/squad.cpp). |

The two fixes replace these behaviors of the base game:

- Slope rescue: When a unit stands on a cell that blocks it, the base game tries +x, -x, +y and -y at 0.5, 1.0, 1.5 cells and so on. The search has no other end, so it never ends when no cell of free terrain lies on those four lines.
- Blocking terrain slide: For a tiny move along a cell edge, the ray of the base game can return a blocking cell hundreds of meters away. The slide then moves the unit there in one tick.

The search change makes squads start sooner after an order. The base game ends every search after 500 expansions, so with `fullSearchBudget` the search of a squad always ends in the tick where it starts. When the first search fails, the backup search of the game then runs in the same tick too. In the base game, a long search takes up to 3 ticks in the scenarios.

The sight change can change gameplay, because the game can also use a line of sight to decide whether a unit fires.

One more change has no constant. In the formation modes, collision pushes never move the units of parked squads (game/physics.cpp), and in the base game they do. This change is different from the base game, and it is part of the collisions, not of the route planning.

The teleport guard (`teleportStepM`, 20 m, mod/pathfinding/sim.h) puts a unit that moves more than 20 m in one tick back to where it stood before the tick. The limit stays well above the steps of the slope rescue (3.12 m) and the member pushes. A limit tied to the top speed would cancel those moves, and a cancelled push could keep a squad from arriving.

### Parked squads (coordination/reroute.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `parkedStampMarginM` | 1 | m | Cells this close to the bodies of parked units count as blocking terrain in the searches of a moving squad (coordination/stamping.cpp). |
| `parkedRouteStepM` | 2 | m | When a squad parks, the rest of the route of each moving squad is checked at this step for it. |
| `parkedRouteMarginM` | 2 | m | A route counts as going past a parked unit when it comes within this gap of the body of the unit. |
| `tightCircleRadii` | 2 | unit radii | A unit circles tightly, and can count as settled, when it stays within this distance. |
| `parkingLookAheadSec` | 16 | s | With `--smoothroute true` and without `--squadscoordination`, a moving squad looks this long ahead on its route, at the speed of its anchor, for the final parking positions of a squad that parks there first. |
| `freeParkingMaxRings` | 12 | rings | With `--smoothroute true`, a final parking position that overlaps a parked unit moves to a free spot at most this many unit radii away (coordination/stamping.cpp). It overlaps when its body comes within `parkedStampMarginM` of the parked body. |
| `firstRingCandidateCount` | 6 | spots | The free-spot search tries this many spots on the first ring around the position, and this many times the ring number on each later ring, one unit radius apart. |

With `--smoothroute true`, a squad whose re-route fails, or whose final parking positions no longer fit, keeps its old route and its final parking positions. In the base game, the move is then denied. This change has no constant.

The check of `parkingLookAheadSec` measures the time of the moving squad until its route comes closest to the final parking positions of the other squad, not until its route first comes within reach of them. The time of the other squad also ends at its final parking positions, so both times end at the same point. This change has no constant.

### Route smoothing set-up (route/route.cpp)

#### Route

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `cornerCutMarginM` (faction tuning) | 8 | m | A corner cut moves a corner only as far as a band stays clear of blocking terrain. The band reaches the radius of the widest member plus this to each side. |
| `centeredRouteMinGainM` | 10 | m | The route of the centered game search (a base game path search from the center of the squad) replaces the route from the front unit only when it is this much shorter. |
| `rerouteMaxLengthFactor` | 1.25 | factor of length | While a squad re-routes, its route keeps its corners when the smoothing would make it longer by more than this factor (route/smoothing.cpp). |
| `formationDirectionSpanM` | 10 | m | The formation direction at a point is that of the route from this far before it to this far after it. |
| `minChordLengthSquared` | 1 | m² | That span gives a direction only above this squared length, and otherwise the direction of the route segment counts. |
| `routeEndEpsilonM` | 0.01 | m | An anchor this close to the end of the route counts as at the end, where the members stop (sim.h). |

#### Curved route (route/smoothing.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `controlSpacingM` | 16 | m | Largest distance between two control points along the route, which sets how finely the curve can bend. |
| `curvePositionSpacingM` | 4 | m | Distance between two curve positions, where the clearance tests run and which become the points of the route. |
| `maxFullRouteM` | 8000 | m | Longest route that keeps both spacings above, and longer routes scale them up in proportion to length. |
| `freeDistanceStepM` | 0.5 | m | Step of the rays that measure free distances, in the clearance tests and in the lane layout (formation/formation.h). |
| `cellSkipMarginM` | 0.01 | m | A ray skips only the probes that lie at least this far inside a free cell, so the skip never changes a result (route/route.cpp). |
| `minFreeProbeM` | 30 | m | Longest free distance that a ray measures, and terrain further away counts as free terrain (formation/formation.h). A wider formation measures farther: its lanes as far as its outer slots plus the widest radius plus `laneMarginM`, and its clearance tests as far as half the passage width that its formation clearance needs. |
| `bodyMarginM` | 0.5 | m | The body clearance (the clearance for the body of the widest member) is its radius plus this, and every curve position needs it. |
| `laneMarginM` | 1.5 | m | The clearance for the whole formation is half the formation width plus the radius of the widest member plus this (formation/formation.h). |
| `passageMiddleMarginM` | 0.25 | m | In a narrow passage, the wanted clearance is half the passage width less this, so that the curve runs down the middle. |
| `awaySearchMarginM` | 1 | m | A displacement looks for the closest blocking terrain up to this far past the wanted clearance of the cramped position. |
| `displacementStepM` | 0.25 | m | Distance that one displacement moves the control point closest to the cramped position away from the blocking terrain. |
| `displacementSpreadM` | 64 | m | Displacements reach this far each way, 4 control points, so ahead they leave out the last point of the 80 m fade. |
| `displacementFadeM` | 80 | m | Distance from the cramped position over which a displacement fades from full strength to zero, as a cosine bell. |

#### Widening of bends (route/smoothing.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `bendSpeedMargin` | 0.8 | factor | Full speed holds in bends whose radius is at least top speed / (this × turn rate) (formation/formation.h). |
| `widenStepFraction` | 0.5 | share of excess | Share of the curvature above the wanted limit that one widening iteration takes away at a bend. |
| `bendStencilM` | 8 | m | The widening measures the sharpness of a bend from the curve this far before and after each curve position. |
| `tightenStepFraction` | 0.5 | share of way | In the tightening of bends, share of the way to the midpoint of its two neighbors that a control point moves in one widening iteration. |
| `tightenCurvatureFraction` | 0.9 | share of limit | The tightening keeps bends below this share of the curvature limit of the widening, so it does not undo the widening. |
| `tightenMinMoveM` | 0.05 | m | Smallest control point move that counts as tightening, which keeps the widening iterations going. |
| `tightenMinGainM` | 0.5 | m | A widened curve with the same bend excess counts as better only when it is this much shorter. |

#### Lead-in turn at a new order (`--smoothdriving`)

A squad that gets a new order while it moves starts its route with a turn along a circle that leaves along its current motion. The widening and the tightening of bends do not move the control points of this turn.

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `reorderMinSpeed` | 2 | m/s | A squad whose members move slower than this on average counts as standing at a new order, so its route gets no lead-in turn and its anchor starts at speed 0 (formation/formation.cpp). |
| `leadInRadiusFraction` | 0.7 | share of radius | Radius of the lead-in turn, as a share of the largest radius at which a squad member turns at its current speed (current speed / (`bendSpeedMargin` × turn rate)). Below 1, the members slow down in the turn (formation/formation.cpp). |
| `leadInStepRad` | π/4 | rad | Largest turn between two lead-in points on the circle. |
| `leadInMinSweepRad` | 0.2 | rad | A turn smaller than this gets no lead-in points. |

### Lanes (formation/lanes.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `laneStepM` | 2 | m | Distance between two lane cross-sections along the route, where the lanes and their free distances are laid out. |
| `maxFullLaneM` | 8000 | m | Longest route that keeps `laneStepM`, and longer routes get a lane spacing that grows with their length. |
| `laneClampMarginM` | 0.5 | m | The lane clamp keeps the body of the widest unit at least this far from blocking terrain. |
| `maxRangeSlope` | 0.3 | m per m | The edges of the free range of the lanes move sideways by at most this much per meter of route. |
| `sameLaneM` | 0.5 | m | Slots that are closer than this sideways share one lane, one behind the other. |
| `squeezedGapM` (faction tuning) | 3 | m | Lanes squeezed in a narrow passage keep two radii of the widest unit plus this gap apart. |
| `freeWindowM` | 4 | m | At each lane cross-section, the lanes keep clear of the narrowest free distance within this far before and after. |
| `averageWindowM` | 6 | m | The lanes are averaged over this far before and after each lane cross-section, but at most over `columnWindowM`. |
| `columnWindowM` | 8 | m | Column formation starts this far before a passage too narrow for the squad in square formation, and ends this far after it. |
| `bellReachM` | 40 | m | A sideways move of the lane offset (the sideways offset that all lanes of a cross-section share) fades in and out over this distance on each side, as a smooth bump. |
| `foldShrinkFactor` | 0.8 | factor | Each pull at a fold, where an inner lane runs backward in a sharp bend, scales the sideways offsets of all lanes from the route by this. |
| `minForwardStepFraction` | 0.25 | share of lane spacing | The outer lanes must move forward by at least this share of the lane spacing from one lane cross-section to the next. |

### Slots and anchor (formation/formation.cpp)

#### Slots and swaps

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `startBlendM` | 25 | m | The slots blend from where the members stand into the formation while the anchor drives this far from the route start. |
| `endBlendM` | 25 | m | The slots blend into the shape of the final parking positions over this last distance of the route (formation/formation.h). |
| `columnGapRadii` (faction tuning) | 2.2 | unit radii | Column gap in radii of the widest member, before `columnGapExtraM` is added. |
| `columnGapExtraM` | 2 | m | Extra distance added to the column gap, so medium tanks keep 2.2 × 3.5 + 2 = 9.7 m. |
| `columnHeadwaySec` | 0.3 | s | With lanes, the column gap also grows by this time at the speed of the anchor. |
| `minFormationReachM` | 2 | m | Smallest reach of a member in the formation modes, which is otherwise its radius. |
| `coordinatesBehindM` | 80 | m | The position of a member along the route is sought up to this far before the anchor. |
| `coordinatesAheadM` | 40 | m | The position of a member along the route is sought up to this far past the anchor. |
| `swapIntervalSec` | 0.25 | s | The members try to swap slots this often, and they swap when that makes their ways shorter. Checks in every tick cost 4 to 5 times the frame time of infantry squads. |
| `swapSideWeight` | 4 | factor | A sideways difference between a member and a slot counts this many times in the cost of a swap. |
| `swapMinSavingFraction` | 0.1 | share of cost | A swap happens only when it saves at least this share of the cost. |
| `swapMinSavingSquared` | 10 | m² | A swap must also save at least this much cost, as a sum of squared distances. |

#### Anchor speed

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `lagSlowdownFraction` | 0.1 | share of speed | Members that lag behind their slots slow the anchor by up to this share of its speed. |
| `lagSlowdownM` | 4 | m | Lag behind the slot at which that slowdown reaches its full share, after growing in step with the lag. |
| `endMarginM` | 10 | m | Checks along the route for bends and column formation reach this far past the front and the rear of the formation. |
| `columnLeaveAheadM` | 20 | m | Column formation ends once the squad fits in square formation up to this far past its front. |
| `endDecelerationFraction` | 0.5 | share of friction | The anchor brakes before the route end with this share of the lowest friction of the members (formation/formation.cpp). |
| `lagWaitM` (faction tuning) | 8 | m | When a member lags more than this, the anchor slows further to wait for it. |
| `lagWaitRangeM` | 20 | m | That waiting slowdown grows by one full share for each this many meters of lag. |
| `crawlFraction` | 0.25 | share of speed | A waiting anchor keeps at least this share of its speed, so the squad keeps crawling forward. |
| `lagStopM` | 60 | m | The anchor stops completely only when a member lags more than this, and below it keeps crawling. |
| `anchorStillSpeed` | 0.2 | m/s | Below this speed, the anchor counts as nearly still, which starts the timer of `stuckWaitSec`. |
| `stuckWaitSec` | 10 | s | After this long nearly still, the anchor moves on, so that one stuck member cannot stop the squad forever. |
| `ignoreLagPeriodSec` | 5 | s | After that wait, the anchor ignores members that lag behind for this long, and then waits for them again. |

### Member steering (formation/steering.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `speedTimeConstantSec` | 0.1 | s | The throttle of a member closes a gap to its wanted speed in about this time (formation/formation.h). |
| `progressBehindM` | 10 | m | The search for the position of a member along the route starts this far before its last position. |
| `progressAheadM` | 30 | m | That search ends this far past the last position of the member, so the position never jumps further. |
| `rejoinBehindM` | 12 | m | A member this far behind its slot drives back to its lane instead of to its slot. |
| `rejoinLookM` | 10 | m | The point where a member rejoins its lane lies at most this far past its position along the route. |
| `rejoinStepM` | 2.5 | m | Rejoin points along the lane are tried this far apart, up to `rejoinLookM` past the member. |
| `noLaneRejoinM` | 60 | m | With `--smoothdriving false`, rejoin points lie up to this far past the position of the member. |
| `pursuitSlotM` (faction tuning) | 4 | m | A member further than this from its slot pursues a point ahead on its lane. |
| `pursuitMinM` | 6 | m | The pursued point lies at least this far past the position of the member along the route. |
| `pursuitMaxM` | 16 | m | The pursued point lies at most this far past that position, also for a member at top speed. |
| `pursuitLookSec` (faction tuning) | 0.8 | s | The pursued point lies this long ahead at the speed of the member, within the two limits above. |
| `pursuitStepM` | 2 | m | Points for pursuit are tried this far apart along the lane, from the furthest one back toward the member. |
| `pursuitMinAheadM` | 2 | m | Pursuit tries points down to this distance past the position of the member. |
| `catchUpGain` | 0.8 | (m/s) per m | A member behind its slot drives this much faster than the anchor for each meter behind. |
| `aheadSpeedFloorFraction` | 0.5 | share of anchor speed | A member ahead of its slot keeps at least this share of the speed of the anchor. |
| `aheadDecelerationFraction` | 0.2 | share of friction | A member ahead of its slot slows with this share of its friction, so it falls back gently. |
| `columnAheadSpeedFloorFraction` | 0.2 | share of anchor speed | In column formation, a member ahead of its slot keeps this smaller share instead. |
| `columnAheadDecelerationFraction` | 0.5 | share of friction | In column formation, a member ahead of its slot slows with this larger share instead. |
| `lowFrictionLimit` | 50 | friction | A member with less friction (today only the Order light tank, friction 30) brakes ahead of its slot with the full share of friction set above. Other members brake with a smaller share (6% of it at the simulator tick, 16% at a 16 ms game frame); full braking for them gave worse averages. |
| `slotGain` | 0.8 | (m/s) per m | A member near its slot moves toward it at this speed for each meter away, on top of the motion of the anchor. |
| `arrivalBrakingFraction` | 0.7 | share of friction | Plans to stop at a target assume braking with this share of the friction, which leaves a margin. |
| `arrivalSlackM` | 0.5 | m | Plans to stop at a target aim this far short of it, so that a member does not overshoot its slot. |
| `parkingSpeed` | 2 | m/s | A member on its final parking position at the route end that drives slower than this stops there and turns to its facing (formation/steering.cpp). |
| `endStopReachM` | 1 | m | On the end section of the route (`--smoothdriving true`), a member that drives straight at its final parking position counts as on it within this distance (formation/steering.cpp). |
| `endBrakingFraction` | 0.3 | share of friction | On the end section of the route, a member brakes onto its final parking position with this share of the friction, for a soft stop. |
| `avoidanceMinChangeSquared` | 0.25 | (m/s)² | Changes of the velocity by the ORCA avoidance below 0.5 m/s are ignored, and the member keeps its wanted velocity. |
| `waitSpeedFraction` | 0.25 | share of top speed | A member that the ORCA avoidance keeps below this share of its top speed, while its wanted speed is higher, counts as waiting. |
| `orcaWaitLimitSec` | 3 | s | A member that waits for the ORCA avoidance for longer than this drives on, without avoidance for a while. |
| `avoidanceOffSec` | 2 | s | A member that drove on through the ORCA avoidance then drives without it for this long. |
| `bendLookMinM` | 8 | m | Checks for bends ahead look at least this far past the position of the member. |
| `farBendLookSec` (faction tuning) | 1.2 | s | The checks for bends ahead look this long ahead at the speed of the member. |
| `bendMinDistanceM` | 1 | m | The bend check gives no bend maximum speed when its lane point lies within this distance of the member. |
| `bendMinSine` | 0.05 | sine | Points of a bend almost straight ahead, within about 3 degrees, give no bend maximum speed. |
| `bendFloorFraction` | 0.2 | share of top speed | The bend maximum speed never falls below this share of the top speed, so units keep moving around the bend (formation/steering.cpp). |
| `headingTimeConstantSec` (faction tuning) | 0.1 | s | The steering closes a gap to the wanted heading in about this time, whatever the turn rate of the unit. |
| `brakeLookSec` (faction tuning) | 0.4 | s | The brake check for blocking terrain ahead looks this long ahead along the heading. |
| `brakeLookMarginM` | 1 | m | That check looks at least the radius of the member plus this far ahead, also when the member is slow. |
| `steerMinSpeed` | 0.5 | m/s | Below this speed, a member steers straight toward its target instead of along its velocity (formation/steering.cpp). |
| `steerMinDistanceM` | 0.5 | m | A target this close gives no steering when the member is also slower than `steerMinSpeed`. |
| `waitAheadMinCosine` | 0.87 | cosine | A member past its slot that faces within 30 degrees of forward waits instead of turning (`--smoothdriving`). |

### ORCA avoidance and stepping aside (formation/avoidance.cpp)

The ORCA avoidance between units (optimal reciprocal collision avoidance) picks for each unit the velocity closest to the wanted one that stays clear of the other units for some time.

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `orcaHorizonSec` | 2 | s | Units must stay clear of each other for this long at their new velocities, so they react this early. |
| `orcaMarginM` (faction tuning) | 0.5 | m | Extra gap that the ORCA avoidance keeps between the bodies of two units, on top of their radii. |
| `memberAvoidRangeM` | 2 | m | Members of the same squad avoid each other only at body gaps up to this plus `orcaMarginM`. |
| `sharedEffort` | 0.5 | share of change | Each of two moving units makes this share of the change of velocity that keeps them apart. |
| `fullEffort` | 1 | share of change | A unit makes the whole change when the other unit cannot dodge, for example one that turns on the spot. |
| `stepAsideSpeedTimeConstantSec` | 0.3 | s | A stopped unit that steps aside, or returns to its final parking position, reaches its new speed in about this time. |
| `minStepAsideSpeed` | 1 | m/s | A stopped unit steps aside only when the ORCA avoidance asks it to move faster than this. |

### Stuck units and detours (formation/detour.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `progressCheckIntervalSec` | 2 | s | The progress check compares the positions of a unit this far apart in time. |
| `minProgressM` | 1 | m | A unit that moved less than this in that time made no progress and counts as stuck. |
| `minStuckSlotDistanceM` | 6 | m | A unit this close to its slot never counts as stuck, even when it hardly moves. |
| `detourAheadM` | 20 | m | A detour for a stuck unit ends on its lane at most this far along the route past its progress. |
| `detourToleranceM` | 2 | m | The path search of a detour can end this close to the end point of the detour instead of on it. |
| `detourLimitSec` | 20 | s | A unit drops a detour that takes longer than this, and goes back to following its slot. |

### Coordination between squads (coordination/coordination.cpp)

The predictions of `--squadscoordination` (coordination/moving_ahead.cpp) handle crossings, head-ons and passing. The coordination keeps only the give-up timer of the speed caps.

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `waitingSpeedCap` | 0.2 | m/s | A speed cap below this keeps the anchor nearly still, which starts the timer of `maxSpeedCapWaitSec`. |
| `maxSpeedCapWaitSec` | 15 | s | After this long nearly still, a squad stops giving way, so that two squads cannot block each other forever. |
| `suspensionSec` | 5 | s | After it gives up, the squad ignores the other squads for this long, and then coordinates again. |

### Moving squads ahead (coordination/moving_ahead.cpp, coordination/trial_routes.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `coord::predictionStepSec` | 0.25 | s | Time step of the predictions; a kept yield ends when its predicted wait falls below one step (coordination/motion_prediction.h). |
| `coord::maxPredictionSec` | 120 | s | The predictions end this far ahead (coordination/motion_prediction.h). |
| `minPredictedSpeed` | 0.5 | m/s | A squad moves at least this fast in the predictions (coordination/motion_prediction.cpp). |
| `minRerouteWaitSec` | 2 | s | A predicted wait this long or longer starts the trial searches of a re-route. |
| `minYieldWaitSec` | 0.5 | s | A predicted wait this long or longer starts a speed cap. |
| `minGainSec` | 1 | s | A found route must arrive at least this much earlier. |
| `coord::capsuleGapM` | 2 | m | Two formations closer than this count as meeting (coordination/motion_prediction.h). |
| `coord::timeMarginSec` | 0.5 | s | The formation of another squad counts this much earlier and later along its route (coordination/motion_prediction.h). |
| `coord::corridorMarginSec` | 2 | s | The corridor of another squad starts this long before its first predicted wait and ends this long after its last one (coordination/trial_routes.h). |
| `corridorMarginM` | 1 | m | The corridor reaches this far past the formation of the other squad. |
| `stampStepFraction` | 0.5 | disc radii | Spacing of the discs that the trial searches go around. |
| `sameWayCosine` | 0.7 | cosine | Two squads less than 45 degrees apart at their meeting drive the same way (coordination/motion_prediction.cpp). |
| `headOnCosine` | -0.7 | cosine | Two squads more than 135 degrees apart at their meeting meet head-on (coordination/motion_prediction.cpp). |
| `directionHalfSpanM` | 1 | m | The direction at a route point comes from the route this far before and after it (coordination/motion_prediction.cpp). |
| `deviationStepM` | 4 | m | Spacing of the points of a found route in the check of its distance from the current route. |
| `deviationMarginCells` | 3 | cells | A found route may stray this far past the needed gap from the current route. |
| `parkingLookSec` | 16 | s | A squad re-routes around the final parking positions of another squad when they would block it within this time. |
| `waitLookSec` | 10 | s | A squad adapts only to predicted waits that start within this time. |
| `earlySideStampRadii` | 3 | disc radii | In the second head-on search of a squad whose route strayed to the wrong side, the discs start this far ahead of its front. |
| `lateYieldSpeedFraction` | 0.5 | share of top speed | At a crossing, the speed cap acts only once it is below this share of the top speed of the squad. |
| `yieldHoldSec` | 2 | s | After a squad stops giving way, the other squad still counts it as giving way for this long. |
| `closePassMarginM` | 4 | m | Two squads that meet head-on move apart by the needed gap less their sideways offset at the meeting, plus this. |
| `closePassCells` | 0.5 | cells | The search discs of a head-on re-route shrink by this. |
| `closePassSetUpCells` | 0.5 | cells | The set-up discs of a head-on re-route shrink by this. |
| `closePassMinRadiusCells` | 2 | cells | A search disc of a head-on re-route keeps at least this radius. |

### Work limits and capacities

These constants have no physical meaning. They limit the work of route planning, or they size its arrays. Each route smoothing set-up runs in full in one tick. With `--setupthreads true`, the smoothings of the squads that set up in the same tick run at the same time on worker threads, one for each processor core but one.

| Constant | Value | File | What it sets |
|---|---|---|---|
| `smoothingIterations` | 60 | route/smoothing.cpp | Largest number of displacement iterations over the whole curve before the curve is judged. |
| `widenIterations` | 40 | route/smoothing.cpp | Largest number of iterations that widen sharp bends, before displacement iterations follow, up to 100 iterations in all. |
| `widenPatienceIterations` | 30 | route/smoothing.cpp | The widening stops this many iterations after its last better curve. |
| `bodyPatienceIterations` | 10 | route/smoothing.cpp | A curve that still runs too close to blocking terrain for the body of a unit after this many displacement iterations ends the smoothing, and the route stays unchanged. |
| `workers::maxJobs` | 128 | workers.h | The job queue holds this many jobs, such as smoothings and grass build jobs. A submit to a full queue first runs all queued jobs on the calling thread and waits for them. |
| `clearanceMemoStartBits` | 14 | route/smoothing.cpp | The clearance memo (the table that remembers clearance tests) starts with 2^14 (16,384) entries, enough for most smoothings. |
| `clearanceMemoMaxLoad` | 0.5 | route/smoothing.cpp | The clearance memo doubles before it would be more than half full, so it holds the clearance tests of any smoothing. |
| `cosCacheBits` | 12 | route/smoothing.cpp | The table that remembers the cosines of the displacement fades has 2^12 (4,096) entries. |
| `maxWaypoints` | 4096 | sim.h | Points that a route, a path or a waypoint list can hold, so a curved route of 8 km at 4 m fits. |
| `maxLaneCrossSections` | 4096 | formation/lanes.cpp | Lane cross-sections that each squad can hold, which covers 8 km of route at 2 m, and 2 more. |

### Counts that follow from distances

The code computes each count of points from a distance and the spacing of the points that it counts, once per route. A count is the distance divided by the spacing, rounded to the nearest whole number, and it is at least 1. So the distance in meters stays the same when a spacing changes. On a route longer than 8 km, the spacings grow, and the counts get smaller to match.

| Distance | Spacing | Count at the values above |
|---|---|---|
| `bendStencilM` | `curvePositionSpacingM` | 2 curve positions |
| `displacementSpreadM` | `controlSpacingM` | 4 control points |
| `displacementFadeM` | `controlSpacingM` | 5 control points |
| `freeWindowM` | `laneStepM` | 2 lane cross-sections |
| `averageWindowM` | `laneStepM` | 3 lane cross-sections |
| `columnWindowM` | `laneStepM` | 4 lane cross-sections |
| `bellReachM` | `laneStepM` | 20 lane cross-sections |

## Testing

These constants serve only the tests: the length of a run, the test scenarios, the metrics that judge the movement, and the route finder that helps to pick scenarios. They do not change how units move.

### Runs (sim.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `defaultMaxRunSec` | 240 | s | Longest simulated time of one run, after which the run ends even when squads still move. `--maxseconds` sets another time. |
| `settleSec` | 3 | s | Time that a run goes on after no squad is busy any more, so that the units come to rest. |

### Scenarios and seeds (scenarios.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `startGapM` | 0.5 | m | Units that `--seed` moves keep at least this gap between their bodies at the start. |
| `squadJitterSpans` | 1.5 | squad spans | `--seed` moves the start of each squad by up to this many times the size of the squad. |
| `unitJitterM` | 1.5 | m | After the squad, `--seed` moves each unit by up to this much on each axis, onto free terrain. |
| `unitJitterRad` | 0.05 | rad | `--seed` also turns each unit by up to this angle, about 3 degrees, either way. |
| `ridgeGapM` | 50 | m | In `ridge`, the medium and the heavy squad start and drive next to each other, this far apart. |
| `followGapM` | 45 | m | In `corridor`, the three squads start this far apart, one behind the other on the same route. |
| `spreadDestinationM` | 40 | m | In `corridor`, the destinations of the rear squads lie this far to the side. |
| `windingGapM` | 60 | m | In `winding`, the squads start this far apart, and their destinations lie this far apart as well. |
| `sixSquadsGapM` | 40 | m | In `sixsquads`, the squads stand this far apart in each row, the old one and the new one. |
| `sixSquadsAdvanceM` | 250 | m | In `sixsquads`, the middle of the new row lies this far ahead of the old one. |
| `overtakeGapM` | 45 | m | In `overtake`, the heavy, medium and light squads start this far apart, one behind the other. |
| `overtakeEndGapM` | 60 | m | In `overtake`, the destinations lie this far apart on the same line, the faster squads farther ahead. |
| `overtakeAdvanceM` | 400 | m | In `overtake`, the destination of the heavy squad lies this far east of its start. |
| `groupMoveAdvanceM` | 400 | m | In `lightdiagonal`, `mixedgroup` and `mixedgroupdiagonal`, the end rows lie this far east of the start rows. |
| `diagonalNorthM` | 400 | m | In `lightdiagonal` and `mixedgroupdiagonal`, the end rows also lie this far north of the start rows. |
| `gc::groupFormationType` | 5 | formation type | Layout type that the game uses for the squads of a player group order: 4 positions per row (0x4b1020, mod/game/gc_movement.h). |
| `squadWidthRounding` | 0.9 | | The game counts (int)(√n + 0.9) members across a square squad of n members, for its squad width (0x4e7bb0). |

### Metrics and trace (metrics.cpp)

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `fastSpeedFraction` | 0.5 | share of top speed | Above this speed a unit counts as driving, and a stop starts when a driving unit gets slow. |
| `slowSpeedFraction` | 0.15 | share of top speed | Below this share of its top speed a unit counts as slow, for the stops and the slow time. |
| `topSpeedFraction` | 0.95 | share of top speed | At this speed or more a unit counts as at top speed, for the time at top speed. |
| `stuckAfterSec` | 3 | s | A unit that stays slow for longer than this counts as stuck, for the stuck time of the results. |
| `arrivingRadii` | 3 | unit radii | Within this distance of its final parking position a unit counts as arriving, and its stops and slow time no longer count. |
| `turnOnSpotRadPerSec` | 0.4 | rad/s | A turn faster than this at low speed counts as a turn on the spot, for the time of turns on the spot in the results. |
| `turnOnSpotSpeedFraction` | 0.2 | share of top speed | For a turn on the spot, the unit must also be slower than this share of its top speed. |
| `terrainDepthM` | 0.5 | m | A body that reaches deeper than this into blocking terrain counts as inside blocking terrain. |
| `touchMarginM` | 0.35 | m | Bodies this close count as touching, a bit more than the 0.3 m gap that collisions leave between them. |
| `lostRadii` | 3 | unit radii | A unit that ends further than this from its final parking position counts as lost, for the lost count of the results. |
| `traceGridMarginM` | 60 | m | The map in the trace reaches this far past the area that the units of the run use. |
| `traceLaneStepM` | 4 | m | Step of the lane points that the trace stores, from which the replay draws the lanes. |

### Route finder (route_finder.cpp)

These constants serve `sim.exe --find`, which measures random routes on a map to help pick scenarios.

| Constant | Value | Unit | What it sets |
|---|---|---|---|
| `gc::mapSideM`, `gc::mapEdgeMarginM` | 6400, 10 | m | The random route ends lie on the map, at least the margin inside each edge, the same bound that Integrate keeps units in (see "Map and time"). |
| `minSpotClearanceM` | 25 | m | A random route end must have at least this much clearance to be used. |
| `minRouteM` | 250 | m | The two ends of a random route lie at least this far apart in a straight line. |
| `routeRangeM` | 450 | m | A random distance of up to this is added to that, so routes run 250 to 700 m in a straight line. |
| `turnDegrees` | 30 | degrees | A bend of the path that the base game path search finds counts as a turn when it is sharper than this. |
| `measureStepM` | 2 | m | The width of the passage is measured this often along a route, to find its narrowest point. |
| `endExclusionM` | 30 | m | The width of the passage is not measured within this distance of either end of the route. |
| `halfWidthSearchCells` | 4 | cells | The search for the half-width of the passage reaches this far from the route, 4 cells or 25 m. |
| `straightStepCost` | 3 | cost units | Cost of a step to a cell in the same row or column, in the search for the half-width. |
| `diagonalStepCost` | 4 | cost units | Cost of a diagonal step in that search, close to 3 times the square root of 2. |

## Tuning status

This part shows which constants of the part "Our changes" were tuned. A constant counts as tuned when test runs compared it at two or more values. Each scan changed one constant and kept the others, so no scan tested two constants together. The column "Runs" tells how the values were compared:

- Recent: 100 seeds of all 12 scenarios in the coord mode, from 2026-11-14 on.
- Older: an earlier version of the simulator with fewer scenarios. The best value of such a scan can have moved since.

### Tuned by scans

| Constant | Value | Other values tried | Runs |
|---|---|---|---|
| `controlSpacingM` | 16 | 4, 8, 12, 24, 32 | Recent |
| `curvePositionSpacingM` | 4 | 0.5, 1, 2, 3, 5, 6, 8, 10, 12, 16, 20 | Recent |
| `freeDistanceStepM` | 0.5 | 0.125, 0.25, 1, 2 | Recent |
| `displacementSpreadM` | 64 | 16, 32, 48, 80 | Recent |
| `displacementFadeM` | 80 | 48, 64, 96, 112 | Recent |
| `bendStencilM` | 8 | 4, 12, 16, 24 | Recent |
| `bendSpeedMargin` | 0.8 | 0.9, 1.0 | Older, 9 scenarios |
| `laneStepM` | 2 | 0.5, 1, 4, 8 | Recent |
| `freeWindowM` | 4 | 2, 8, 12 | Recent |
| `averageWindowM` | 6 | 2, 4, 10, 14 | Recent, and values above 8 act as 8 |
| `columnWindowM` | 8 | 4, 12, 16, 24 | Recent |
| `bellReachM` | 40 | 20, 30, 60, 80 | Recent |
| `columnAheadSpeedFloorFraction`, `columnAheadDecelerationFraction` | 0.2, 0.5 | The pairs 0.5 and 0.2, 0 and 0.5, 0.2 and 1.0 | Older, 9 scenarios |
| `endBrakingFraction` | 0.3 | 0.2, 0.5, 0.7 | Older, 5 seeds of 9 scenarios |
| `farBendLookSec` | 1.2 | 1.0, 1.6 | Older, 9 scenarios |
| `headingTimeConstantSec` | 0.1 | 0.07, 0.15, 0.25 | Older, 9 scenarios |
| `waitAheadMinCosine` | 0.87 | 0 (90 degrees) | Recent |
| `widenPatienceIterations` | 30 | 10, 20 | Recent with 40 seeds, routes that change against work saved |
| `bodyPatienceIterations` | 10 | 4, 5, 6, 8, 15, 20 | Recent with 100 seeds, checked on the recorded iterations of each smoothing, routes that change against work saved |
| `parkingLookAheadSec` | 16 | 1, 2, 3, 5, 8, 12, 24, 32 | Recent, with the follow rule for crossing routes, the old-route fallback and the parking point on |
| `waitLookSec` | 10 | no limit, 4, 6, 16 | Recent, 17 scenarios, without the coordination rules |
| `deviationMarginCells` | 3 | 6 | Recent, 17 scenarios, without the coordination rules |
| `earlySideStampRadii` | 3 | 1, 5 | Head-on seeds 0 and 34 only |
| `closePassMarginM` | 4 | 0, 2 | Recent, 17 scenarios |
| `closePassMinRadiusCells` | 2 | 1 | Head-on seeds 0, 34 and 85 only |

### Faction tuning

The rows marked "faction tuning" are fields of `FactionTuning` (formation/tuning.cpp), not `constexpr` constants. Their values above are those from before the tuning. Each faction uses its own values, listed below. A first pass of parameter scans found the Crayven and Order values: each constant alone, then in combinations, over 300 seeds of every scenario in the coordination mode. The Phoenix units keep the values from before the tuning. A second pass changed each field alone, over 50 seeds, and found one better value for each faction. Only the Order value is kept: `brakeLookSec` 0.8. NOTES.md ("Faction tuning") has the measured effects.

| Field | Phoenix | Crayven | Order |
|---|---|---|---|
| `brakeLookSec` | 0.4 | 0.4 | 0.8 |
| `farBendLookSec` | 1.2 | 1.6 | 1.2 |
| `headingTimeConstantSec` | 0.1 | 0.05 | 0.1 |
| `pursuitSlotM` | 4 | 4 | 8 |
| `pursuitLookSec` | 0.8 | 0.8 | 0.8 |
| `orcaMarginM` | 0.5 | 1.0 | 0.5 |
| `squeezedGapM` | 3 | 3 | 3 |
| `columnGapRadii` | 2.2 | 2.2 | 2.2 |
| `cornerCutMarginM` | 8 | 8 | 8 |
| `lagWaitM` | 8 | 16 | 8 |

### Not tuned yet

No test compared these constants at several values on their own. Some came with a switch, and their tests compared only the switch on and off. A few changed once as part of a larger fix, such as the crossing margins.

- Changes to the base game movement: `sightTouchMarginM`, `slopeRescueMaxCells`, `hitReachCells`.
- Parked squads: `parkedStampMarginM`, `parkedRouteStepM`, `parkedRouteMarginM`, `tightCircleRadii`.
- Route: `cornerCutMarginM`, `centeredRouteMinGainM`, `rerouteMaxLengthFactor`, `formationDirectionSpanM`, `minChordLengthSquared`, `routeEndEpsilonM`.
- Curved route and widening of bends: `maxFullRouteM`, `cellSkipMarginM`, `minFreeProbeM`, `bodyMarginM`, `laneMarginM`, `passageMiddleMarginM`, `awaySearchMarginM`, `displacementStepM`, `widenStepFraction`.
- Lanes: `maxFullLaneM`, `laneClampMarginM`, `maxRangeSlope`, `sameLaneM`, `squeezedGapM`, `foldShrinkFactor`, `minForwardStepFraction`.
- Slots and swaps: `startBlendM`, `endBlendM`, `columnGapRadii`, `columnGapExtraM`, `columnHeadwaySec`, `minFormationReachM`, `coordinatesBehindM`, `coordinatesAheadM`, `swapIntervalSec`, `swapSideWeight`, `swapMinSavingFraction`, `swapMinSavingSquared`.
- Anchor speed: `lagSlowdownFraction`, `lagSlowdownM`, `endMarginM`, `columnLeaveAheadM`, `endDecelerationFraction`, `lagWaitM`, `lagWaitRangeM`, `crawlFraction`, `lagStopM`, `anchorStillSpeed`, `stuckWaitSec`, `ignoreLagPeriodSec`.
- Member steering: `speedTimeConstantSec`, `progressBehindM`, `progressAheadM`, `rejoinBehindM`, `rejoinLookM`, `rejoinStepM`, `noLaneRejoinM`, `pursuitSlotM`, `pursuitMinM`, `pursuitMaxM`, `pursuitLookSec`, `pursuitStepM`, `pursuitMinAheadM`, `catchUpGain`, `aheadSpeedFloorFraction`, `aheadDecelerationFraction`, `slotGain`, `arrivalBrakingFraction`, `arrivalSlackM`, `parkingSpeed`, `endStopReachM`, `avoidanceMinChangeSquared`, `waitSpeedFraction`, `orcaWaitLimitSec`, `avoidanceOffSec`, `bendLookMinM`, `bendMinDistanceM`, `bendMinSine`, `bendFloorFraction`, `brakeLookSec`, `brakeLookMarginM`, `steerMinSpeed`, `steerMinDistanceM`.
- ORCA avoidance and stepping aside: `orcaHorizonSec`, `orcaMarginM`, `memberAvoidRangeM`, `sharedEffort`, `fullEffort`, `stepAsideSpeedTimeConstantSec`, `minStepAsideSpeed`.
- Stuck units and detours: `progressCheckIntervalSec`, `minProgressM`, `minStuckSlotDistanceM`, `detourAheadM`, `detourToleranceM`, `detourLimitSec`.
- Giving up: `waitingSpeedCap`, `maxSpeedCapWaitSec`, `suspensionSec`.
- Moving squads ahead: `coord::predictionStepSec`, `coord::maxPredictionSec`, `minPredictedSpeed`, `minRerouteWaitSec`, `minYieldWaitSec`, `minGainSec`, `coord::capsuleGapM`, `coord::timeMarginSec`, `coord::corridorMarginSec`, `corridorMarginM`, `stampStepFraction`, `sameWayCosine`, `headOnCosine`, `directionHalfSpanM`, `deviationStepM`, `parkingLookSec`, `lateYieldSpeedFraction`, `yieldHoldSec`, `closePassCells`, `closePassSetUpCells`.
- Work limits: `smoothingIterations`, `widenIterations`.

`fullSearchBudget` needs no tuning, because it equals the limit of the game on the expansions of one search.

The other constants of "Work limits and capacities" are not tuned either. They size tables and arrays, or they hold work costs fitted to measured times. The counts in "Counts that follow from distances" follow from the distances above.
