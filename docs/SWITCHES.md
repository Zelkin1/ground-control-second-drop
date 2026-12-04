# Switches

This file lists the features of the simulator and the mod that you can turn on or off. A switch takes the value `true` or `false`: on the command line of the simulator, for example `sim.exe --smoothdriving false`, and in the mod on the "second drop" tab of the game options, which saves it without the dashes in `gcsd_settings.ini`, for example `smoothdriving = false`. The default is the value without the switch. The code of each feature holds the details.

These features have no switch and are always on: the group order, click to deselect, the middle-button camera turn, the backward moves, the driving values per faction (docs/PARAMETERS.md, "Faction tuning"), and the teleport guard (a unit that moves farther than 20 m in one tick goes back to where it was).

## Movement

| Switch | Default | What it does | Code |
|---|---|---|---|
| `--smoothroute` | true | Squads drive smooth routes that keep clear of blocking terrain, with bends wide enough for their speed. The route of an order goes around parked squads, and the squad parks clear of them. In the coord mode, moving squads also re-route around squads that park on their way. Near the route end, a squad re-routes only when its own parking positions come close to the parked squad. A vehicle squad that re-routes while moving keeps its old route from its rearmost member up to the formation anchor, when a member behind the anchor has no clear way of its width to it; the members behind then follow that old route. A unit that is stuck behind blocking terrain drives around it. | smoothing.c, stamping.c, reroute.c, detour.c, formation.c |
| `--smoothdriving` | true | Each unit drives on its own lane beside the route, steers smoothly, and turns onto its final position without passing it. Vehicle squads drive in a column where the passage is narrow, and infantry squads keep their square formation. The squad keeps its shape: it waits for units that fall behind, and its units swap slots when that shortens their ways. A squad that gets a new order while it moves turns into its new route without stopping first. | lanes.c, steering.c, formation.c, route.c |
| `--orca` | true | Moving units steer around the units near them (ORCA, optimal reciprocal collision avoidance), and a stopped unit steps aside for the moving units of its squad. A unit does not steer around a neighbor that its way clearly passes, and the units of one infantry squad do not steer around each other. | avoidance.c |
| `--squadscoordination` | true | It acts only in the coord mode. Moving squads predict the paths of the other moving squads. A squad re-routes around another squad, passes a slower squad on the side, or slows down early, so that it does not have to wait. A squad whose front is still behind the rear of a squad on the same way follows that squad, also off its lane. This part acts only with `--smoothroute` on. Only squads of one side coordinate with each other: the player with its allies, or the computer. An APC does not steer around the units of its team that drive to board it. | moving_ahead.c, coordination.c, sim.h, avoidance.c |
| `--ignorebehind` | true | With `--squadscoordination`, a squad does not re-route around the parking positions of a squad that is behind it. That squad cannot get past it to park ahead of it in time. | moving_ahead.c |
## Infantry

`--crush` acts only in the mod.

| Switch | Default | What it does | Code |
|---|---|---|---|
| `--crush` | true | A fast vehicle kills the enemy infantry that it drives over. Tanks and hovercraft do not steer around enemy infantry, their routes do not go around parked enemy infantry, and they can park on top of it. Enemy infantry still steers around them, and does all of the avoidance itself. | crush.c, avoidance.c, stamping.c, sim.h |
| `--squadboarding` | false (mod: true) | When one member of a squad boards an APC, the other members that drive to it board at once. The simulator has a `boarding` scenario for it. | squad_boarding.c, boarding.c |
| `--formationboarding` | false (mod: true) | It acts only in the form and coord modes. A squad that gets an order to board an APC drives to it in formation, on a formation route that does not go around that APC. A member boards when it comes within 2 APC radii of the APC center. When the formation anchor reaches the APC, or when the APC leaves the route end, the members that are still outside chase the APC as in the original game. In the simulator `boarding` scenario, both marine squads get this order at the start. | bridge.c, stamping.c, boarding.c, squad.c, movement.c, scenarios.c |

## Called dropships

This switch exists only in the mod.

| Switch | Default | What it does | Code |
|---|---|---|---|
| `dropship_reinforce` | false (mod: true) | Once the dropships of the mission have dropped their units, the player can call an empty dropship to land where they choose. A standing called dropship brings back the lost members of nearby player squads, and heals the nearby units of its team and its allies. The Command APCs no longer heal. | dropship_call.c, dropship_server.c, dropship_reinforce.c, dropship_heal.c |

## Path search and set-up

| Switch | Default | What it does | Code |
|---|---|---|---|
| `--fullsearch` | true | Each path search finishes within one tick. | squad.c |
| `--setupthreads` | true | The route smoothing of several squads runs at the same time on several processor cores. | formation.c, workers.c, squad.c, bridge.c |

## Simulator only

| Switch | Default | What it does | Code |
|---|---|---|---|
| `--neuralpathing` | false | A small neural network drives the units in place of the hand-made pathfinding. It needs a weights file (`--neuralweights`). A unit stops at its final position as in the base game. | neural_driving.c |
| `--neuralparallel` | true | With neural pathing, the route searches of one tick run at the same time on several processor cores. | squad.c, path_search.c |
| `--parkedpush` | true | The units of a squad without an order are pushed out of overlaps, as the game does. | physics.c |
| `--squadfriends` | true | The base game avoidance counts only the units of one squad as friends, as the game does. | movement.c |
| `--gamelayout` | true | The final positions of an order are laid out without the parked units, as the game does. | squad.c |
