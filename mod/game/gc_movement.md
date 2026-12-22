# gc_movement.h

Addresses, call forms, and wrappers of the gc.exe functions that move units, and the layout of the game mover object, found by reverse engineering. Each `*StolenBytes` count is the length of the whole instructions at the function start that a hook overwrites, read from the disassembly; a wrong count would cut an instruction.

- `calculateFormationPointsAddress`: Formation layout, a plain function.
- `moverTickAddress`, `moverTickStolenBytes`: Mover tick (slot 0 of the mover vtable 0x613498), once per unit per game tick.
- `stopMoverAddress`: stops a mover at a given point
- `setMoveAddress`: `Mover::SetMove`, after a move order
- `setMoveStolenBytes`
- `applyPendingVelocityAddress`: Replaces the mover velocity with the pending one.
- `physicsAddress`: Physics step after each move: pushes the unit out of the unit bodies it overlaps.
- `physicsStolenBytes`
- `hoverMoverTickAddress`, `hoverMoverTickStolenBytes`: Tick in the hover mover vtable (0x61353c).

- `PhysicsFunction` is the call form of the physics step: thiscall, with the mover and its position before the move. TODO: confirm the meaning of the result.

- Offsets in the game mover object. A mover moves one entity (`moverEntity`), and chases the entity at `moverTarget` or none. Velocity and heading are float ground-plane vectors:
  - `moverVelocityX`
  - `moverVelocityY`
  - `moverHeadingX`
  - `moverHeadingY`
  - `moverTopSpeed`
  - `moverBaseTopSpeed`
  - `moverAcceleration`
  - `moverTarget`
  - `moverIsStopped`
  - `moverIsBoarding`: byte, set while the mover drives to board its target
  - `moverFacingX`
  - `moverFacingY`
  - `moverEntity`
- `moverAvoidTicksLeft`: Int, the ticks left of the current base game avoidance.
- Slots in the mover vtable:
  - `moverFrictionSlot`
  - `moverIntegrateSlot`
  - `moverTurnSlot`
- `mapEdgeMarginM`: Distance from each map edge to which the mover `Integrate` (0x5109e0) clamps positions.
- `boardingRadiusFactor`: `Mover::Update` (0x50eec0, at 0x50f634) boards a unit within this many carrier radii of the carrier center.

- `MoverFunction`: Call forms of the mover functions and vtable slots above: thiscall, with the mover in `ecx`.
- `TurnFunction`
- `StopMoverFunction`

- `SetMoveFunction`: `Mover::SetMove` (`setMoveAddress`) gives the mover a route list, a facing, and the squad of the mover.

- `FormationPointsFunction` is the call form of the formation layout: cdecl. It returns 1 when `Positions` holds exactly `positionCount` points (docs/game/movement.md).

- `lineFormationType`: Formation types of the formation layout: a line, a square, and the layout of a group order.
- `squareFormationType`
- `groupFormationType`

- `gc::applyPendingVelocity` calls the game function (0x50ee80) that replaces the velocity of `mover` with its pending velocity.

- `gc::stopMover` calls the game stop (0x50e690), which stops `mover` at `point`, a pair of float x and y coordinates.

- `gc::applyFriction` calls the `Friction` slot of `mover`, which slows its velocity and caps its speed at the top speed.

- `gc::integrateMover` calls the `Integrate` slot of `mover`, which moves its entity by the velocity, clamped to the map, then runs the physics step.

- `gc::turnMover` calls the `Turn` slot of `mover`, which turns its heading at its turn rate times `steering`, clamped by the game to -1 to 1.

- `gc::layOutFormation` fills `positions` with x, y pairs from the formation layout (`calculateFormationPointsAddress`) for the formation type `type`, at the row center and along the direction. It returns false when the game placed fewer than `positions.size() / 2` points.
