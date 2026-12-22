# Aiming and firing

This file covers what a unit sees, how squads and units choose targets, the firing decision of the aimer, and the fire and reload of weapons. See [README.md](README.md) for the conventions. All facts here are static findings: none was checked in a running game. Times are in seconds of the game clock (double at `[0x6a8094]+0x198`), and a tick is one entity update, which runs once per frame.

## The path finder grid and aiming

No firing or line-of-sight check reads the path finder grid. The checks read three other things:

| Check | Reads |
|---|---|
| Sight (who a unit sees) | the height map at 0x72f4a0, the cloak screen list at 0x8938a0, view range, stealth and perception |
| Line of fire of guns without a mover | the collision map at 0x82f600 (units, buildings and other collision objects) |
| Friendly fire test of computer artillery | the collision map |
| Range, turret angles, ballistic arc | positions and unit data only |

The grid is the 1024×1024 map of 2-bit cells in the path finder object (0x6eb470, grid at `+0xc` = 0x6eb47c). Only these functions read it: `GetCell` (0x4e83d0), `CellAt` (0x4e82e0), `Raycast` (0x4e8400), `Expand` (0x4e8920), and the outline traces (0x4e91f0, 0x4e9620). The code that calls them, or that loads the path finder object into `ecx`, is all movement, map loading or interface:

| Caller | Purpose |
|---|---|
| `CalculateFormationPoints` (0x4e7be0) | final parking positions |
| *Squad::QueueMove* (0x505110), the move re-queue (0x504fd0) | refuse a queued point on a blocking cell |
| *MoveDirect* (0x505200), `CalculatingMoveOrderLogic` (0x50a6a0), `Mover::FindPath` (0x50eb60) | path searches |
| `Mover::Update` (0x50eec0) | waypoint look-ahead, re-path, chase of a target |
| *Physics* (0x510b20), slope rescue (0x511000), *WallSlide* (0x511170) | collisions with blocking terrain |
| landing spot search (0x50cca0) | dropship landing |
| map load (0x4e5710, 0x4e5950) | `LoadGrid` |
| cursor update (0x4c2690), slope overlay (0x4b50d0) | interface on the client |

None of these is in the sight, aim, fire or projectile code. So cliff cells (value 3) in the grid cannot change what a unit sees or whether it fires.

The grid touches combat only through movement. Blocking cells change these movement decisions:
* `Mover::Update` (0x50eec0) drives a unit with an attack target toward it with `Raycast` and `FindPath`.
* An `AGGRESSIVE` squad that starts an attack while moving queues its old destination again (0x504fd0). That queue is refused when the destination cell blocks the first member.
* Attack orders move the squad with `MoveDirect` (0x505200).

## Overview

```
Entity update (0x4fa1b0), every tick, for each unit
  +-- aimer update (0x511b50): turret, range, arc, target test, line of fire --> Entity::Fire (0x4fabd0)
  +-- aimer sight update (0x512670): visible list of this unit (height map, cloak screens)

Squad::Update (0x504950), every tick, for each squad
  +-- squad sight (0x509210): enemy list = union of the visible lists of the members
  +-- state handler: idle (0x506e50), moving (0x507070), attacking (0x507620)
        +-- attacker (0x507ce0) or best target (0x507db0), stance, fire behavior
              +-- weapon target of every member (0x505b40) or attack order (0x5056d0)
```

Units without a mover (fixed guns, buildings) also pick their own target from their visible list. The entity update (0x4fa1b0) does this, see "Target choice".

## Data

### Unit file keys (`EntityData::LoadMe`, 0x4212c0)

| Key | Entity type field | Use |
|---|---|---|
| `UseAimer` | `+0x3c` | creates the aimer (entity `+0x5c`) |
| `ChildOffset` | `+0x40/+0x44/+0x48` | turret pivot offset (x, height, y) |
| `BarrelOffset` | `+0x4c/+0x50/+0x54`, flag `+0x58` | barrel offset |
| `FireOffsetCount`, `FireOffset` | `+0x59`, pointer at `+0x5c` to an array of 12 bytes per muzzle (x, height, y), allocated by the loader | muzzles, used in turn |
| `Height` | `+0x8c` (entity `+0x28`) | the point that other units aim at and look at is this high above the position |
| `HeadTurnSpeed` a b | `+0xac` = a, `+0xa8` = b | turret yaw rate a, pitch rate b |
| `ViewRange` | `+0xb4` | sight range |
| `AimerYDegLimits` | `+0xc8/+0xcc` | turret yaw limits, degrees |
| `AimerXDegLimits` | `+0xd0/+0xd4` | turret pitch limits, degrees |
| `RadarSight` | `+0xd8` (entity `+0xb5`) | sight without range, stealth and terrain tests |
| `StayVisibleWhenSeen` | `+0xda` | `Homing` and `Ballistic` weapons can fire at it without seeing it (see step 7) |
| `Stealth`, `Perception` | `+0xe8`, `+0xec` | reduce and restore the view range of others |

### Weapon data (`WeaponData::Load`, 0x425b50)

Records of 0xa8 bytes at 0x69d768, one per `BEGIN_WEAPON` block, 256 at most.

| Offset | Key | Use |
|---|---|---|
| `+0x1c` | `Accuracy` (int16) | weapon object `+0x18/+0x1c` = value × 0.01 (use TODO: confirm) |
| `+0x20` | `Range` | maximum range |
| `+0x24` | `MinFireRange` | minimum range |
| `+0x28` | `Damage` | target score (armor test) |
| `+0x30` | `ReloadTime` | time between shots of a burst |
| `+0x34` | `BurstCount` (int16) | shots per burst |
| `+0x38` | `BurstDelay` | pause after a burst |
| `+0x3c`, `+0x3d` | `GroundAttackFlag`, `AirAttackFlag` | target types |
| `+0x3e` | `SpecWeaponFlag` | the target is dropped after each shot |
| `+0x98` | `BEGIN_MOVER` | projectile kind at `+4`: 0 `Bullet`, 2 `Homing`, 3 `Rocket`, 4 `Ballistic`, 5 `DropBomb` |
| `+0xa0` | `BlastRadius` | |

A `Ballistic` mover stores a high-arc flag at `+8` and a launch speed at `+0xc` of √(g · `Range`), the speed whose 45° shot reaches `Range` (g = 9.82, 0x67f078).

### Entity fields used here

The server entity is 0xd4 bytes (constructor 0x4f9920). Fields that [entities.md](entities.md) already lists are not repeated.

| Offset | Meaning |
|---|---|
| `+0x08` | team byte (operand of the alliance test 0x4e6840) |
| `+0x28` | `Height` of the type |
| `+0x30` | byte copied from type `+0xd9`, which stops `Homing` weapons from targeting the unit (meaning TODO: confirm) |
| `+0x34`, `+0x38` | last attacker (ref-counted) and the time of that hit |
| `+0x3d` | air unit (set for MoverType air) |
| `+0x58` | mover, NULL for MoverType 0 (buildings and fixed guns) |
| `+0x5c` | aimer, NULL without `UseAimer` |
| `+0x60` | weapon object (set by 0x4fa320, which also writes the owner into weapon `+0x14`) |
| `+0x64` | normal weapon, kept while a special weapon is loaded (0x508250) |
| `+0x68`, `+0x6c` | turret pitch, turret yaw relative to the heading `+0x1c` |
| `+0x74` | muzzle index |
| `+0x78` | stealth: type `Stealth` × armor `STEALTHMODIFIER` |
| `+0xac` | carrier APC while inside one |
| `+0xb7` | miss counter (see "Feedback to movement") |

### Weapon object (entity `+0x60`, 0x20 bytes, constructor 0x50b0f0)

| Offset | Meaning |
|---|---|
| `+0x00` | weapon data record |
| `+0x04` | range (copy of `Range`) |
| `+0x08` | shots fired in the current burst |
| `+0x0c` | next fire time (game clock) |
| `+0x10`, `+0x11` | can hit air units, can hit ground units |
| `+0x14` | owner entity |

### Aimer (entity `+0x5c`, 0x68 bytes, constructor 0x511730)

| Offset | Meaning |
|---|---|
| `+0x00` | target entity (ref-counted), set by the target setter (0x512620) |
| `+0x04` | owner entity |
| `+0x08` | visible list: enemies that this unit sees (vector of up to 100) |
| `+0x0c` | candidate list of the current sight scan |
| `+0x10` | visible list being built |
| `+0x14` | last pitch solution, 1000 when there is none |
| `+0x18` | in-sights flag: all tests up to step 7 passed in this tick |
| `+0x19` | firing solution found in this tick |
| `+0x1c/+0x20/+0x24` | target point (x, height, y) |
| `+0x28` | perception (type `+0xec`) |
| `+0x30` | view range (type `+0xb4`) |
| `+0x38` | cease-fire flag |
| `+0x3c/+0x40`, `+0x44`, `+0x54` | yaw limits, yaw mode, yaw tolerance |
| `+0x48/+0x4c`, `+0x50`, `+0x58` | pitch limits, pitch mode, pitch tolerance |
| `+0x5c` | ground-target flag: the target is the point, not an entity |
| `+0x60` | entity type |
| `+0x64` | sight scan countdown (int16) |

Perception and view range also have a second copy (`+0x2c`, `+0x34`) that this code does not read (use TODO: confirm).

The constructor sorts each turret axis into a mode by its limits:

| Limits | Mode | Yaw tolerance | Pitch tolerance |
|---|---|---|---|
| both equal (no turning) | 0 | 0.5 | 0.5 |
| 0 to above 359° | 1 (full circle) | 0.1 | 0.1 |
| other | 2 or 3 (arc) | 0.15 | 0.2 |

## Sight

### Visible list of a unit: aimer sight update (0x512670)

The aimer update calls the sight update at its end, in every tick. The sight update works in two phases:
1. **Scan.** When the candidate list is empty and the countdown `+0x64` is below 0, the update replaces the visible list with the list it built, and queries the collision map (0x4ff920). The query returns every enemy entity (alliance test false) whose collision object lies in the buckets within the view range around the unit. The countdown restarts at 6 to 10 ticks.
2. **Tests.** In each tick, the update tests up to two candidates and adds those that pass to the list being built. A candidate inside an APC (`+0xac`) is skipped.

The tests run from the firing point of the unit to the aim point of the candidate:
* The firing point is the unit position, raised by `ChildOffset` height, `BarrelOffset` height (when the type has a barrel) and the height of the current muzzle.
* The aim point is the candidate position, raised by its `Height`.
* **Cloak screens** (0x512a90): the candidate is hidden when the segment from the firing point to the aim point meets a cloak screen (see below).
* **Range:** the effective range is the view range minus the amount by which the candidate stealth exceeds the unit perception, and never below 0. The horizontal distance (x and y) must be below it.
* **Terrain** (0x5129d0): the segment is cut in halves four levels deep, which gives 31 points evenly spaced. The candidate is hidden when one point lies below the terrain height (0x4e5e60) at that point.

A unit with `RadarSight` skips the range and terrain tests and keeps only the cloak screen test.

The sight test does not look at other units or buildings. A tank behind a building sees, and can be seen, when the terrain allows it.

### Height map

The terrain height (0x4e5e60) clamps the point to the map (0 to 6400), then interpolates between four samples of the height sampler (0x4e5e40). That sampler reads one byte per sample from a 512×512 table of 4-byte entries at 0x72f4a0, so the samples are 12.5 m apart (6400 / 512). This table is a separate block of memory from the path finder grid. The height scale and whether anything writes the table during a mission: TODO: confirm.

### Cloak screens

Special objects that `Squad::UseSpecialEquOnPos` (0x508dd3) creates (constructor 0x5145a0) add themselves to the list at 0x8938a0, with a center `+0xc`, a radius `+0x18` and a team `+0x20`. The destructor (0x5146b0) logs "Couldnt find cloakscreen" when its entry is missing. The test (0x512a90) applies only to candidates that have a mover:
* A screen of an enemy team hides the candidate when the firing point or the aim point is inside it, or when the segment passes through it.
* A screen of an allied team does the same, except that a unit whose firing point is inside it sees out.

### Enemy list of a squad (0x509210)

Every 0.5 to 1.5 s (0.5 + random 0 to 0.99), the squad rebuilds its enemy list `+0x2c` from the visible lists of its members, living entities only.

## Target choice

### Squads (server, `Squad::Update`, 0x504950)

Each tick, `Squad::Update` drops the current target `+0xc` when it is dead or allied. The idle and moving states then look for two targets:
* **Attacker** (0x507ce0): the attacker `+0x34` of a member that was hit within the last 1 s, when it is alive and the weapon of that member can hit it (0x4fb4a0). It is also kept in squad `+0x1bc`.
* **Best target** (0x507db0): the entry of the enemy list with the highest score (0x4fbeb0) for the first member. A score of 0 or less is no target. A target with neither a mover nor a weapon (a building) is taken only by `AGGRESSIVE` squads and computer squads (`+0x19`).

A current target that left the enemy list is dropped, and the weapon targets of all members are cleared.

Stance (`+0x34`) and fire behavior (`+0x64`) then decide what happens. Fire behavior 0 is fire at will, 1 is return fire, 2 is hold fire.

| Stance | Fire at will | Return fire | Hold fire |
|---|---|---|---|
| `NORMAL` | weapon target = best target | weapon target = attacker | no target |
| `AGGRESSIVE` | attack order (0x5056d0) on the attacker or best target, which moves the squad | attack order on the attacker | no target |
| `CHICKEN` | weapon target = best target, and evade from an attacker | evade, and weapon target = attacker (moving) or best target (idle) | evade only |

Details:
* A moving squad that still has a current target keeps it and skips this table.
* A moving `AGGRESSIVE` squad with fire at will first queues its destination again (0x504fd0). It gives a best target that has no weapon to the aimers instead of attacking it.
* The weapon target setter (0x505b40) gives the same target to the aimer of every member, after testing only the first member: its weapon must be able to hit the target type.
* An idle squad turns the final facing of its movers toward an attacker. A computer `NORMAL` squad also calls the evade function (0x505ed0, 100 m) on an attacker.
* `Squad::OrderSetFireBehaviour` (0x5068f0) clears all weapon targets when it sets 1 or 2.
* `Squad::AddMember` (0x504af0) sets hold fire for player squads whose weapons are `Ballistic` or `DropBomb`.

### Target score (0x4fbeb0)

The score is 0 when the weapon cannot hit the target type (0x4fb4a0). Otherwise:
* It starts at 10000 minus the target hit points `+0x32`, halved when the target has no weapon or is not active.
* A target whose weapon can hit the scoring unit adds a threat value: the average time per shot of that weapon × its `Damage` × 10.
* When the scoring weapon `Damage` is not above the target armor `+0x90`, the score is 0. A unit target still scores 30% when `Damage` is above 0.7 × armor.
* Within the reach (the lower of weapon range and view range), each of the distances 200, 175, 150, 125, 100, 75 and 50 m that the target is closer than adds 100. A target beyond the reach scores 30%.

The score uses no line of sight. It only ranks entries of the enemy list, which already passed the sight tests.

### Can the weapon hit this target type (0x4fb4a0)

An air target needs `AirAttackFlag`, a ground target needs `GroundAttackFlag`. A `Homing` weapon never targets a unit whose byte `+0x30` is set.

### Units without a mover

In the entity update (0x4fa1b0), a unit without a mover takes the entry of its own visible list with the highest score and sets it as its target, when that score is above 0. It does this in every tick, after the aimer update.

### Ground target

A force-fire order goes through `SV_Session::ParseForceFire` (0x4f43d0), which stores pending order type 2 (0x50aba0). *Squad::ProcessOrder* (0x50ac20) then runs the point order handler (0x505cc0). The handler needs a first member whose weapon has `GroundAttackFlag` and is not `Homing`, and a point beyond a multiple of `MinFireRange`. A squad in hold mode gives every member the point at once (0x505bc0). That function uses the aimer ground-target setter (0x512f10), which sets the flag `+0x5c`. Other squads first move toward the point (TODO: confirm). `Squad::SetupCalculatedMove` (0x50a7d0), the direct-move wrapper (0x504df0) and the move toward an entity (0x506210) clear the flag (0x512f80).

## The firing decision: aimer update (0x511b50)

The entity update (0x4fa1b0) runs the aimer update in every tick, after the mover tick. The steps for all projectile kinds except `DropBomb`:

1. **Target still valid.** A dead or allied target entity is dropped. For an entity target, the target point is its position.
2. **Weapon.** A unit without a weapon (`+0x60`) skips to the sight update.
3. **Turret direction.** With no target, or when the unit is not active (`+0x88`), the turret returns to pitch 0 and, for units with a mover, to yaw 0. Otherwise, the update computes the yaw from the firing point to the target point, relative to the body heading, and its difference from the current turret yaw.
4. **Yaw within tolerance.** The difference must be within the yaw tolerance `+0x54`. A fixed gun (yaw mode 0) must have its body turned to within 0.5 rad of the target.
5. **Range** (0x4fb1e0): the horizontal distance from the unit to the target point must be above `MinFireRange` and below the weapon range.
6. **Pitch solution** (0x4fb770): direct weapons aim along the line to the target point. `Ballistic` weapons solve the arc for their launch speed (0x4fb5a0 or 0x4fb680, the two arc solutions). The second solver is used when the high-arc flag is set, the target is more than 0.1 m below the firing point and the line to it descends more than 0.25 m per meter, or the target is closer than 0.2 × range. No solution means no shot. A solution sets `+0x19`.
7. **Pitch within tolerance**, or a fixed pitch (mode 0) with a `Homing` or `Ballistic` weapon. Then the target test (0x4fb250):
   * A ground target always passes.
   * Direct weapons need the target in the visible list of this unit.
   * `Homing` and `Ballistic` weapons pass a `StayVisibleWhenSeen` target unless the target or the shooter stands in any cloak screen. For other targets, a squad of a client passes when an allied client sees the target (0x4f55c0, through 0x4f6100). 0x4f55c0 walks the server clients and applies the alliance test (0x4e6840) to the team byte of each client (`+0x7d`); 0x4f6100 looks for the entity in the list of entities that the client sees (list `+0x4c`, node: entity, next). A computer squad, or a unit without a squad, needs the target in its own visible list.

   Passing sets the in-sights flag `+0x18`.
8. **Line of fire.** Most units fire without a test. Two cases test the collision map first:
   * `Ballistic` weapons of computer squads and of units without a squad: no shot when a collision object of an allied team overlaps a 10 m circle around the target point (0x4fecf0, collision mask 1). Which objects carry that mask: TODO: confirm.
   * Units without a mover and with a weapon that is not `Homing`: a ray (0x4ff3b0) from the firing point, starting 2 × radius out, toward the target point. No shot when the first object it meets is allied or is not an entity (a building or other collision object with no entity at `+0x30`).
9. **Cease fire.** No shot while the cease-fire flag `+0x38` is set.
10. **Fire.** `Entity::Fire` (0x4fabd0). After a shot of a weapon with `SpecWeaponFlag`, the target is dropped.

Last, the turret turns toward the computed yaw and pitch at `HeadTurnSpeed` × frame time (float 0x82f5cc), within the aimer limits. The pitch turns toward the solution kept in `+0x14` even before the yaw is within tolerance.

`DropBomb` weapons skip steps 3 to 9. They need a target or a ground target and a direction of motion (mover velocity) within about 26° of the target (dot product above 0.9). When the direction is outside it, the weapon timer resets (`+8`, `+0xc` = 0). A bomb drops when the unit is higher than the target point and the predicted fall point lies near the target.

## Fire and reload

`Entity::Fire` (0x4fabd0) stops the game with "Entity::Fire(): Entity %s does not have a weapon" when `+0x60` is NULL. Otherwise:
1. **Ready test** (0x50b9d0): the next fire time `+0xc` of the weapon must be earlier than the game clock.
2. **Muzzle position:** the unit position plus `ChildOffset`, `BarrelOffset` and the current `FireOffset`, turned by the heading and the turret yaw and pitch. The muzzle index steps through `FireOffsetCount`.
3. **Shot** (0x50b130): one more shot in the burst. After `BurstCount` shots, the next fire time is the clock + `BurstDelay` + random 0 to 0.495, and the count restarts. Before that, it is the clock + `ReloadTime` + random 0 to 0.099. A weapon with `ReloadTime` 0 fires the whole burst at once and then waits `BurstDelay`.
4. **Projectiles** (0x50b260): by projectile kind, with the target entity (or the target point) of the aimer. Each projectile goes to the projectile list of the session (session `+0x350`).

## What holds fire

| Cause | Where |
|---|---|
| fire behavior hold fire, or return fire with no attacker | squad states |
| target not in the visible list (terrain, range and stealth, cloak screen) | sight update, step 7 |
| turret not yet turned within tolerance | steps 4 and 7 |
| outside `MinFireRange` to range | step 5 |
| no ballistic solution | step 6 |
| allied unit near the target of computer artillery, or an allied or non-entity object in the way of a gun without a mover | step 8 |
| cease fire after a friendly hit (6 s) | step 9, below |
| weapon not ready (burst or reload time) | `Entity::Fire` |

**Cease fire after a friendly hit.** The direct-hit damage function (0x4fa330) checks the friendly-fire byte (0x82f5c8). When the byte is set and the shot hit an allied unit, the function calls the squad function (0x5060e0) of the shooter. That function sets the cease-fire flag of every member and starts the squad timer `+0x68` at 6 s, unless the unit that was hit is farther than the target of the first member that has one. Both distances are measured from the squad point `+0xa0` (what it points to: TODO: confirm). `Squad::Update` clears the flags when the timer runs out. `SV_Session::InitSinglePlayer` (0x4ef1e0) sets the byte to 0 at difficulties 0 and 1, and to 1 at 2 and 3. In multiplayer, `SV_Session::InitMultiPlayer` (0x4ef2a0) copies it from a session option (which option: TODO: confirm).

## Feedback to movement

* **Miss counter** (entity `+0xb7`): the projectile impact function (0x50d540, reached through a vtable) adds 1 to the counter of the shooter. It sets the counter back to 0 when the projectile hits its intended target (shooters in a squad only). `Mover::Update` stops a chasing unit while its aimer has a target or a ground target (0x512650), the weapon can fire, and the counter is below 8 × a weapon value (see [movement.md](movement.md), "Chasing a target"). Computer squads move to a new position when the counters of their members add up to 21 or more.
* **Defensive movement mode** (squad `+0x54` = 1, not air units): while any member has the in-sights flag and fewer than 10 misses, the moving state (0x507070) gives members a 1 s wait (mover `+0x68` = 1.0) turned toward that target. Members in sights always wait. Members that are not in sights wait only when a direction test (dot product below 0) passes (TODO: confirm what it compares).
* **Turret yaw is relative to the body.** The yaw error in step 3 includes the body heading. So a body turn changes the error, and a fixed gun must turn its whole body.
