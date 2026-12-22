# Entities, unit types and movers

This file covers the server entity (one unit, building or other object of the simulation), its unit type, its armor profile, the per-tick speed effects, damage and death, special equipment, collision objects and APC boarding. The movement of a unit (its `Mover`) is in [movement.md](movement.md#the-unit-mover-entity0x58); this file only lists its functions. Weapons and the firing decisions are in [aiming.md](aiming.md). See [README.md](README.md) for the conventions.

## Server entity

An entity is 0xd4 bytes (constructor 0x4f9920). The session creates it with `SV_Session::Script_CreateEntity` (0x4f0bc0, see [sessions.md](sessions.md#creating-entities-and-squads)).

| Offset | Meaning | Source |
|---|---|---|
| `+0x08` | team byte, in the one-byte value object that the alliance test (0x4e6840) takes | healer update (0x50e100) |
| `+0x0c`, `+0x10`, `+0x14` | position x, height, y | Integrate (0x5109e0) |
| `+0x1c` | heading angle; the mover heading is (sin, cos) of it | Turn (0x511560) |
| `+0x24` | radius, copied from the unit type (`Radius`) | |
| `+0x32` | hit points, int16 | damage functions |
| `+0x34`, `+0x38` | attacker of the last direct hit, and the game clock at that hit (float, from `[0x6a8094]+0x198`). The direct hit function (0x4fa330) writes both. The area damage function (0x4fa770) writes neither, so explosions leave them unchanged | `AiSquad::Update` (0x502ae0), 0x4fa330 |
| `+0x3c` | alive flag, byte | *Die* (0x4fa0f0) |
| `+0x3e` | squad id, int16 | `Squad::AddMember` (0x504af0) writes it |
| `+0x40` | collision object | *Physics* (0x510b20) |
| `+0x4c` | entity id, sent in the member lists | |
| `+0x54` | unit type | |
| `+0x58` | mover, or NULL | |
| `+0x5c` | aimer, NULL when the unit file has no `UseAimer` | [aiming.md](aiming.md) |
| `+0x60` | weapon object (0x20 bytes, constructor 0x50b0f0, set by 0x4fa320); its first field is the weapon data record that `Script_CreateEntity` (0x4f0bc0) takes | [aiming.md](aiming.md) |
| `+0x64` | normal weapon, kept while a special weapon is loaded (0x508250) | [aiming.md](aiming.md) |
| `+0x7c` | stealth, scaled by the profile setter; [aiming.md](aiming.md) gives `+0x78` for the stealth (TODO: confirm which) | 0x4f9fd0 |
| `+0x84` | hit slowdown timer, float | speed effects (0x4fb940) |
| `+0x88` | active flag; `Mover::Update` and *Steer* skip the unit while it is 0 (*inferred*) | |
| `+0x90` | armor, taken off each hit | damage functions |
| `+0x94` | full hit points, int16. The constructor writes the same value to `+0x32` and `+0x94`, the profile setter writes both again, the healer update caps the hit points at it, and a squad refill sets the hit points to it | constructor (0x4f9920), 0x4f9fd0, healer update (0x50e100) |
| `+0x96` | cleared at death (meaning unknown) | *Die* (0x4fa0f0) |
| `+0x98` | list of active effects | 0x4fbe90 |
| `+0xa8` | invulnerable flag | damage functions |
| `+0xac` | carrying APC, or NULL | `Mover::Update` 0x50eec0 (at 0x50f634) |
| `+0xb7` | miss counter: +1 per projectile impact (0x50d540), reset when a projectile hits its intended target; the chase and the AI reposition read it | [aiming.md](aiming.md) |
| `+0xb8` | killer squad id, int16 | damage functions |
| `+0xbc` | killer client: the `+0xa4` field of the killer squad | damage functions |
| `+0xcc`, `+0xd0` | owner client and squad id given at the creation | constructor (0x4f9920) |

* Seen in game: `+0x3e` held 6, 7 and 10 for three squads of one player in MISSION4, so it is no side or team.
* The speed effects function scales the field `+0x18` of the weapon object at `+0x60` by 0.7 during the hit slowdown. [aiming.md](aiming.md) finds that this field holds the weapon `Accuracy` × 0.01, so the hit slowdown would also lower the accuracy (TODO: confirm). Older notes called this object the aimer.
* The fields that the aiming code uses (team byte `+0x08`, turret angles `+0x68`/`+0x6c` and others) are in [aiming.md](aiming.md).
* Vtable: the entity update (0x4fa1b0) is the entry at 0x61328c. Slot 3 sends the entity to one client; the send function (0x4f5690) runs it for each client whose state `+0x60` is above 3.
* The entity position setter is at 0x50ddc0.
* The add reference function (0x50de30, thiscall: entity) adds 1 to `+0x44`. The mover tick runs it on an APC when a unit boards it.

## Armor profiles and the Mover top speed

* MANAGEMENTDATA/ARMOR.TXT (loader 0x424c10, after "Can't load armours") holds entries `ID` (name), `STEALTHMODIFIER`, `SPEEDMODIFIER`, `ARMORMODIFIER`, stored as 16-byte entries in the armor table (0x69c048): name, stealth, speed, armor; *FindArmor* (0x424f00) looks an entry up by name. Each ground unit type has four profiles, `<Unit> Balanced`, `Defensive`, `Offensive` and `Speed`, with speed modifiers 1, 0.75, 0.75 and 1.2 (Defensive also has armor 1.2). MANAGEMENTDATA/ENTCONFIGS.TXT pairs each unit type with a weapon and one of these profiles for each squad configuration.
* Another function (0x427680) finds a record of the table 0x69d768 by name. That table holds the weapon data (`WeaponData::Load` 0x425b50, records of 0xa8 bytes; see [aiming.md](aiming.md)), and `Script_CreateEntity` (0x4f0bc0) takes such a record for the weapon object. Older notes called these records armor profiles.
* The profile setter(entity, armor entry) (0x4f9fd0): base top speed of the Mover `+0x44` *= speed modifier, then the top speed `+0x40` = `+0x44`; it also sets the armor `+0x94`/`+0x32` and scales the stealth `+0x7c`. Acceleration, friction and turn rate stay as in the unit file.
* The profile setter (0x4f9fd0) runs once per unit, from *Squad::AddMember* (0x504af0, call at 0x504b7f) when the squad has an armor profile (`squad+0x8c`). So the base top speed `+0x44` = `MaxSpeed` × speed modifier, fixed for the mission.
* Every tick, the entity update (0x4fa1b0, vtable slot 0x61328c; not in the Ghidra output) calls the speed effects function (0x4fb940, at 0x4fa235) and then *Tick* of the Mover. The speed effects function (0x4fb940) resets the Mover top speed `+0x40` and acceleration `+0x48` to their bases `+0x44`/`+0x4c` and then applies two modifiers:
  * Active effects, list at entity `+0x98` (*AddEffect* 0x4fbe90, applied by 0x4fbb80, dropped when their end time passes). Only *Entity::UseSpecialEquipment* (0x4fc0b0) and another function (0x4fdd90) add effects, from `AttributeModifiers/<name>.atm` files (loader 0x4eb0c0; keys `MaxSpeed` flag 1 = top speed factor, `Acceleration` flag 2, `Health` 4, `Accuracy` 8, `ViewRange` 0x10, `Perception` 0x20, `Stealth` 0x40, `ProtectorShield` 0x80, `TurnSpeed` 0x100, `Timer` = duration, `OneShot`). The speed files: SPEED.ATM (special equipment `SE_SPEED`, case 0xe, for `wc_lighttank` and `wc_heavytank`, 3 charges, 30 s recharge): top speed × 1.5 and acceleration × 1.5 for 60 s; AFTERBURNER.ATM (`SE_AFTERBURNER`, Crayven aerodynes): × 2 for 20 s. The code also names `Muck1.atm` and `boosterstation.atm`, but no archive holds them, so those special equipments fail to load and change nothing.
  * The hit slowdown: while the timer at entity `+0x84` is positive (it drops by the time step each tick), the top speed of a ground unit (MoverType not air) is × 0.5 for Crayven, × 0.9 for the Order and × 0.75 for Phoenix (constants 0x611380, 0x6132b0, 0x6132b4, picked by the force of the entity type `+0x70`: CRAYVEN 0, WRATH 1, PHOENIX 2, names at 0x66c820). A game function (0x50da90) adds 1 s to this timer, up to 4 s, for every entity in a 4 m box around a projectile when the projectile ends (called at the end of the three update functions in vtables 0x6136fc, 0x613724, 0x613750; that they are projectiles is *inferred* from their code: they move by speed × time step with a collision test and damage what they hit).
  * So the top speed of a unit stays fixed in a mission only while it uses no speed booster and no projectile ends near it.
* More details of the speed effects function (0x4fb940, thiscall: entity; first bytes `push esi; mov esi, ecx; mov eax, [esi+0x58]`): the timer drops by the frame step (`0x82f5cc`); the slowdown applies while the timer stays at or above 0.0 (constant 0x6113ac), and the timer becomes 0 otherwise. During the slowdown, the field `+0x18` of the weapon object at entity `+0x60` also gets × 0.7 (0x6125b4). The Phoenix factor is 0.75006. A timer below 0 applies no slowdown. Which game code reads the timer besides this function: TODO: confirm.

## Damage and death

* *Damage* (**0x4fa770**, thiscall: entity, projectile, float damage, bool) is the area damage of an exploding projectile; a loop over the objects near the projectile calls it (near 0x4fdb00). The direct hit function (**0x4fa330**, thiscall: entity, projectile) is the damage of a direct hit.
* Both skip a unit with the invulnerable flag `+0xa8`, and also, while the byte `0x6eb424` is set, a unit whose squad has the byte `+0x19` at 0. The meaning of both bytes: TODO: confirm.
* Both take damage minus armor `+0x90` from the hit points `+0x32`. At 0 or below, they write the killer squad id `+0xb8` (from the projectile `+0x3e`) and the killer client `+0xbc` (the killer squad `+0xa4`; its value for a computer squad: TODO: confirm), and call *Die* with the effect on.
* *Die* (**0x4fa0f0**, thiscall: entity, byte with effect) runs once per unit, guarded by the alive flag `+0x3c`, which it clears. It calls 0x4fbcf0 and 0x4fa0a0 (meaning unknown), removes the entity from the session list (0x4f9320 on server session `+0x350`), and then, with the effect, tells the session of the kill (0x4f1df0: session, entity, killer squad, killer client), which shows the death; without the effect, it removes the entity (0x4f02d0, entity id `+0x4c`). It clears `+0x96`, removes the unit from its squad (0x5048d0) and releases a carried unit (`+0xac`). A squad that has no member left deletes itself at once through its vtable slot 1. The script action `KILL` (case 0xd of the action performer near 0x51a000) calls *Die* with the effect on.
* Seen in game (MISSION3): with the killer fields written first, a call of *Die* with the effect on at the end of a frame, when no squad loop runs, counts the kill for the killer squad and causes no crash.

## Special equipment

* `Entity::UseSpecialEquipment` (**0x4fc0b0**, thiscall: entity, id) switches over the ids 0 to 0x38 (table 0x4fd914). It returns false only for an invalid id. Id 0xe is `SE_SPEED` (SPEED.ATM), id 0x1f loads `AttributeModifiers/protectorshield2.atm`.
* The squad side of special equipment is in [squads.md](squads.md#special-weapons-and-equipment).

## Healers

A unit file with the `healer` key (parser at 0x4222c6, two value lines) makes its entities heal other units. In the base archives, these files are the Command APCs (`CC_COMMANDAPC`, `CC_COMMANDAPC_THOMAS`, `CC_DAVIDSONAPC`, `WC_COMMANDAPC`, `WC_COMMANDAPC_PALADIN`, `WC_COMMANDAPC_GALEN`, `WC_APC_KILA`, `PX_COMMANDAPC`; the French text says "VAB de commandement"), which are also the only files with the `Apc` key (infantry can board them, *inferred* from the name), and the deployable repair station `CC_REPAIRSTATION` (special equipment `SE_REPAIRSTATION`, a building). All of them have the values 100 and 40.

* The entity constructor (0x4f9920) makes one healer special object for each entity whose type has the healer flag `+0xf0`. The object is 0x20 bytes (constructor 0x50df70, thiscall: healer, entity, range, hit points; `ret 0xc`; vtable 0x613464, special object type 5). The constructor adds it to the special object container (0x500050 on 0x893618).
* Healer fields: `+0x0c` id of the last healed entity (16-bit), `+0x10` a collision object around the entity with the range as its radius and sizes, `+0x14` the healer entity (with a reference from 0x50de30), `+0x18` hit points per heal (float), `+0x1c` timer.
* The healer collision object has the flags (0x20, 0, 0) and no owner entity: its owner field `+0x30` is 0, where the entity constructor passes the entity. The heal query skips objects without an owner, so no healer heals through another healer object. That the physics query (mask 5) and the landing spot search (mask 9) also skip it, because their masks do not match 0x20, is *inferred*.
* The server sends a healer with the base messages of special objects (see [sessions.md](sessions.md#special-objects)). Its create message (slot 2, 0x50e2d0) adds the healer entity id `+0x4c`, and its update message (slot 5, 0x50e310) adds the healed id `+0x0c`.
* The update (**0x50e100**, slot 1) returns 0 once the healer entity is dead, and the container then removes the object. Otherwise, it counts the timer down by the time step, and once it is below 0, sets it to 1 s and heals. So a healer heals at most once per second.
* A heal moves the collision object to the entity and queries the objects that overlap it (0x4fecf0, masks 1 and 1). It walks the results in their order and heals the first entity that passes every test. The entity is alive, it is not the healer, and it is allied with the healer by the alliance test (0x4e6840) on the team bytes `+0x08`. It is not in the healer squad (squad id `+0x3e` nonzero and equal), it is no aircraft (MoverType 2), and it has fewer hit points than its full hit points `+0x94`. So one heal adds hit points to one unit only. Buildings pass these tests.
* The heal adds `+0x18` to the hit points `+0x32`, rounded, and caps them at `+0x94`. It then sends the hit points with 0x4f0480 (thiscall: session `[[0x82f504]+0x3c]`, team object, entity id, hit points; `ret 0xc`; message 0x47 to each client with state `+0x60` of 5 or more). The damage functions use the same message. Last, it writes the healed id into `+0x0c` and sends the healer (0x4f05d0 runs slot 5 for each client with state 4 or more).
* On the client, a type 5 special object (0x78 bytes, constructor 0x4d8ba0, vtable 0x6127a0) loads `Textures\Effects\Healflash1.tga` to `Healflash4.tga`. Each update message (0x4d8d50) shows, for 1.5 s, a flashing line between the healer and the healed unit (0x4d8d70).
* The client create message reader (0x4d8d40) stores the healer entity id at `+0x0e`. The update message reader (0x4d8d50) stores the healed id at `+0x0c` and sets the line time `+0x5c` to 1.5 s. The update (0x4d8d70) looks both ids up in the client entity table (0x6e6320, ids below 600). It draws the line only while both client entities pass the shown test (0x4bccd0: model `+0x0c` present and its byte `+0x38` set); otherwise it ends the line at once. The line runs from the healed unit, at a height that moves with a sine of time, to the healer at a height set from its unit type (`+0x8c`, *inferred* to be `Height`). It cycles through the four textures, one per frame while the frame time stays above a limit (0x611500).
* A healer entity with a mover is a command APC; the repair station has none.

## Unit data (ENTFILES)

Entity types are text files `ENTFILES/<NAME>.ENT` in `Data0.sdf`, with overrides and additions in `DATA1.sdf` and `DATA2.sdf`. Lines starting with `//` are comments; each key is on its own line, followed by its value lines. `EntityData::LoadMe` (0x4212c0) stores the values unscaled:

| key | entity type field | use |
|---|---|---|
| `Radius` | `+0x88` | collision radius; copied to the entity radius `+0x24` |
| `Acceleration` | `+0x94` | copied to Mover `+0x48` (and the base `+0x4c`) by the Mover init (0x50e450) |
| `Friction` | `+0x98` | *Friction*, arrival factor |
| `MaxSpeed` | `+0x9c` | copied to Mover `+0x40` (and the base `+0x44`) |
| `TurnSpeed` | `+0xa0`, `+0xa4` | rad/s |
| `SlopeBorder` | `+0xb0` | the terrain class (`moverClass`; values above 4 become 2) |
| `TurnOffset` | `+0xc0` | the close range of *Steer*; default 5 (EntityData ctor 0x420da0) |
| `MaxUnits` | | squad size |
| `MoverType` | | `foot`, `vehicle`, `hover`, `air` |
| `EasterEggAnimalType` | `+0x120` (byte, stored at 0x422537) | animal kind, 1 to 4; 0 for the other types. The animal types have `DefaultTeam` 4, which the alliance test (0x4e6840) counts as allied to the player team. |

Values of the main units (speeds in m/s, accelerations in m/s²):

| unit | size | radius | accel | friction | top speed | turn | class | TurnOffset |
|---|---|---|---|---|---|---|---|---|
| CC_MARINE | 8 | 1.0 | 110 | 100 | 8 | 3.2 | 2 | 5 |
| CC_JAEGER | 4 | 1.3 | 150 | 100 | 13 | 2.2 | 2 | 5 |
| CC_LIGHTTANK | 4 | 3.5 | 87 | 80 | 28 | 1.8 | 1 | 10 |
| CC_MEDIUMTANK | 4 | 3.5 | 70 | 65 | 20 | 1.5 | 1 | 5 |
| CC_HEAVYTANK | 2 | 6.0 | 87 | 80 | 15 | 0.9 | 1 | 12 |
| CC_SCOUTVEHICLE | 3 | 3.29 | 75 | 65 | 32 | 2.2 | 1 | 15 |
| CC_APC | 1 | 3.8 | 95 | 65 | 20 | 2.2 | 1 | 5 |
| WC_MEDIUMTANK | 4 | 5.0 | 80 | 70 | 28 | 2.2 | 1 | 11 |
| WC_HEAVYTANK | 2 | 5.8 | 90 | 75 | 25 | 2.2 | 1 | 10 |
| PX_MEDIUMTANK | 4 | 5.6 | 70 | 68.5 | 23 | 1.1 | 1 | 5 |
| CC_ATTACKAERODYNE | 4 | 3.5 | 125 | 105 | 50 | 1.2 | 4 | 100 |

* Factions (`Force` key): `CRAYVEN` (prefix CC), `WRATH` (prefix WC, the Order of the New Dawn), `PHOENIX` (prefix PX, in DATA2.sdf). Order ground units are `hover` movers. Ground squad sizes go from 1 (APCs, artillery, trucks) over 2 (heavy tanks, power armor), 3 (scout vehicles), 4 (tanks), 5 (Plasmag) and 8 (Marines, Crusaders) to 12 (Faithful).
* Entity type `+0x38` is the MoverType: foot 1 (`ebx` = 1 at 0x42139d), air 2, vehicle 3, hover 4 (parser at 0x421419). `+0x70` is the `Force`.
* The game loads every `.ent` file of `entfiles` at the start into the list `0x69c028` (node: type, next). The loader address: TODO: confirm.
* The type lookup (**0x420cd0**, cdecl: game string by value, which it destroys) finds a type by its `.ent` file name, case-insensitive (compare 0x5407a3, TODO: confirm).
* `Types::ForceTypeForName` (**0x427b90**) turns a force name into a number with the table 0x66c820: `CRAYVEN` 0, `WRATH` 1, `PHOENIX` 2.

All known fields of a unit type:

| Offset | Meaning |
|---|---|
| `+0x14` | model name; the client loads `EntModels\` plus this name |
| `+0x38` | MoverType, int: foot 1, air 2, vehicle 3, hover 4; 0 for buildings (*inferred* from the scene code) |
| `+0x70` | force, byte |
| `+0x80` | squad size, byte |
| `+0x88` | radius |
| `+0x94`, `+0x98`, `+0x9c` | acceleration, friction, top speed |
| `+0xa0`, `+0xa4` | turn speed |
| `+0xb0` | terrain class: the highest cell value that the unit can cross |
| `+0xc0` | `TurnOffset`, the close range of *Steer* |
| `+0xd9` | flag that makes other units wait for this one in *AvoidUnits* |
| `+0xda` | flag that keeps a client entity of this type shown in the visibility update |
| `+0xf0` | healer flag, byte: the unit file has the `healer` key |
| `+0xf4`, `+0xf8` | the two `healer` values: hit points per heal (100) and heal range (40) |

## Collision objects

* The collision object constructor (**0x4efb60**, thiscall: x, height, y, radius, size 1, size 2, three flags, a one-byte value object; `ret 0x28`) stores the radius at `+0xc` and the sizes at `+0x10` and `+0x14`, and adds the object to a collision grid (0x4fe840). The value object is built in place by 0x4e6810, which keeps values below 10 (a team byte, *inferred*). `Squad::AddMember` writes the squad id into `+0x34` of the collision object of a new member. 0x4fec80 takes an object off its grid.
* Queries: 0x4fecf0 (result vector, collision object, mask, 0) finds overlapping objects; *Physics* passes the mask 5 and the landing spot search the mask 9 (meaning of the masks: TODO: confirm). 0x4fef30 finds objects along the heading for *AvoidUnits*.
* During the query, *Physics* adds 200 (`0x6116f4`) to `+0x10` and `+0x14` and takes it back after. Which range these sizes describe: TODO: confirm (likely vertical).
* *Physics* pushes a unit out to touching distance + 0.3 m, from the radius `+0xc` of the other object and the entity radius `+0x24`. Whether `+0xc` equals the entity radius: TODO: confirm. Seen in game: the push keeps units apart, so a touch test at the sum of the entity radii almost never fires; a test needs about 0.6 m more.

## APC boarding

* The board order comes from the client as `CLCMD_LOADAPC` with a squad id and an entity id. `SV_Session::ParseLoadApc` (**0x4f51d0**) reads both, finds the squad (`FindSquad` 0x4f2ea0) and the entity (session entity lists `+0x350`, 0x4f90c0), and calls `Squad::LoadApc`. It answers with the message 0x5f when `LoadApc` succeeds, and with 0x60 when the entity is missing or `LoadApc` fails. Neither function checks the type or the team of the entity.
* `Squad::LoadApc` (**0x506210**, thiscall: squad, entity; `ret 4`) fails for a squad without members and for a squad in hold mode (`+0x54` = 2). It moves the squad with `MoveDirect` (0x505200) to the entity position `+0xc`, with the entity as the target of every mover (arguments: position, (0, 0), 0.1, entity, 0, 1, 0; meaning of the others: TODO: confirm). When `MoveDirect` succeeds, it ends state 6 (0x5082f0), frees the order queue, clears the aimer ground-target flag of each member (0x512f80), and sets the boarding flag `+0x5c` = 1 on each mover. Last, it sets the squad state `+0x30` to 10 and the squad timer `+0x80` to −1, and returns 1.
* With a target entity, `MoveDirect` does not call the formation setter (0x507ee0). The list of final parking positions `+0x28` keeps the positions of the previous order.
* The boarding flag makes the mover update (0x50eec0, from 0x50f582) skip the rest of the waypoint following and the target chase (jump to 0x50fc5e):
  * When the target is dead (alive flag `+0x3c` = 0), the mover releases it (0x50de60), clears `+0x50` and the boarding flag, and stops at the unit position with the reach 10.
  * In phase 1 of the phase counter `+0x90` (every 4th tick), when the `Raycast` from the unit to the target is clear for the terrain class of the unit (type `+0xb0`), the mover drops its waypoints and drives straight at the target position.
  * When the mover is stopped (`+0x54`), it calls `Mover::FindPath` (0x50eb60) toward the target position with the reach 1.0 and the budget 40.
* The state 10 handler (0x507a80) waits while the timer is −1, and sets it to 5 s once every member has a carrier `+0xac`. Then a queued order ends the state through `Squad::Stop(0, 1, 0)`. Without one, the timer counts down, and every 5 s each carried member gets back its full hit points (`+0x32` = `+0x94`, message 0x47 through 0x4f0480).
* The entity update (0x4fa1b0) places a carried unit (`+0xac` set) at the carrier x and y, at the height −1000 (0x50ddc0), and skips the rest of the update, which includes the mover tick.
* In the mover update (0x50eec0, code from 0x50f5df to 0x50f652), a unit whose mover target `+0x50` is within 2 × the target radius (entity `+0x24`) boards it: the entity gets `+0xac` = the target (at 0x50f634), the target gets a reference (0x50de30), and the game sends the APC entry. For the entry, the squad lookup (**0x4ee960**, thiscall: server `[0x82f504]`, squad id = entity `+0x3e`; returns 0 when the server session `+0x3c` is NULL; calls `FindSquad` 0x4f2ea0) finds the server squad, and 0x4f1cf0 (ecx = session, ignored; stack argument: squad; `ret 4`) writes the message 0x61 (`SVCMD_ENTITYENTERAPC`) and the squad id `+0xa8` to the client stream of the squad `+0xa4`.
* The squad act test (0x5063a0) unloads carried members from an APC first. *Squad::Stop* (0x504bd0), *Squad::MoveTo* (0x504df0), the attack order (0x5056d0), force fire (0x505cc0), 0x508140, the equipment order (0x508430), 0x509c00, *Squad::Guard* (0x50a160) and `Squad::ProcessOrder` (0x50ac20, move orders) call it.
* Unload (inside 0x5063a0): the carrier is the APC of the first member in the member list with `+0xac` set. The first exit direction is the negated mover heading `+0x18/+0x1c` of the APC (0x4fe3f0), or (0, 1) without a mover. The exit point is the APC position + direction × APC radius `+0x24` × 3.5 (0x6130b4). The spot function (**0x5066a0**, thiscall: squad, output point list, point, direction) lays out a spot for each member around that point and fails when they do not fit; the unload then turns the direction by 90° (0x4bdb40: (x, y) → (y, −x)) and tries again, 4 directions in all (back, one side, front, other side). When all 4 fail, it returns 0 and nobody leaves. Otherwise, each carried member releases its APC reference (0x50de60), gets `+0xac` = 0, and is placed at its spot at the ground height (0x4e5e60, 0x50ddc0). Last, it calls `Squad::Stop(0, 1, 0)` and returns 1.
* Whether a unit can have a mover target on its own side other than an APC to board: TODO: confirm.

## Mover functions

The mover is described in [movement.md](movement.md#the-unit-mover-entity0x58). Its functions:

| Address | Function |
|---|---|
| 0x50e450 | Mover init: copies acceleration and top speed from the type |
| 0x50e5b0 | *Tick*, vtable slot 0 |
| 0x50e690 | stop at a point (thiscall: mover, position) |
| 0x50e740 | *SetTarget* |
| 0x50e7e0 | `Mover::SetMove` |
| 0x50eb60 | `Mover::FindPath` |
| 0x50ee10, 0x50ee40 | `SetReachLast`, `SetReachMid` (ignores its argument) |
| 0x50ee80 | pending velocity: replaces the velocity |
| 0x50eec0 | `Mover::Update` |
| 0x50fdf0 | *Friction*, slot 1 |
| 0x50ff40 | *Steer* |
| 0x5101a0 | *AvoidUnits* |
| 0x5109e0 | *Integrate*, slot 2 |
| 0x510b20 | *Physics* |
| 0x511000 | slope rescue |
| 0x511170 | *WallSlide* |
| 0x511280 | arrival factor |
| 0x511400 | *SteerTo*, slot 4 |
| 0x511500 | acceleration |
| 0x511560 | *Turn*, slot 3 |
| 0x513010 | *Integrate* of vehicles (move, then terrain pitch and roll) |

* Vtables: 0x613498 for foot units, 0x6134ec for vehicles (MoverType 3, constructor 0x512ff0), 0x613514 for aircraft (MoverType 2, constructor 0x5135a0), 0x61353c for hover units (MoverType 4, constructor 0x513ef0; *Tick* 0x513f50, *Friction* 0x5142e0, *Integrate* 0x514080, see [movement.md](movement.md#hover-movers-vtable-0x61353c)). All Order and Phoenix ground vehicles are hover units, with terrain class 1.
