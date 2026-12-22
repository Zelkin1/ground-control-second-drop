# gc_entities.h

This header defines field offsets in the game's entity, unit type, mover, weapon, and healer objects, the gc.exe 1.0.1.1 addresses and types of the entity and healer functions, their wrappers, and helpers that read unit states. Offsets are in bytes from the object start. They were found by reverse engineering gc.exe; docs/game/entities.md and movement.md describe them. Squads are in gc_squads.h, the server session in gc_sessions.h, and the game clock in gc_application.h. Each `*StolenBytes` value is the length of the whole instructions at the start of a hooked function that the hook moves to its trampoline.

- Addresses of the game functions and data (docs/game/entities.md):
  - `findEntityTypeAddress`: type lookup by ENT file name
  - `collisionObjectConstructAddress`, `collisionObjectConstructStolenBytes`: collision object constructor
  - `entityDieAddress`, `entityDieStolenBytes`: *Die*, which kills a server entity
  - `speedEffectsAddress`, `speedEffectsStolenBytes`: active effects and hit slowdown in each entity update
  - `addReferenceAddress`: adds a reference to an entity
  - `healerConstructAddress`: game healer constructor
  - `healerUpdateAddress`, `healerUpdateStolenBytes`: game healer update
  - `healerVtableAddress`: vtable that tells game healers apart from other special objects
  - `damageLimitAddress`: global byte that `gc::isDamageLimited` reads

- `FindEntityTypeFunction` is the type lookup, which finds an entity type by ENT file name. It destroys `FileName`, as the Microsoft calling convention makes callees destroy value arguments.

- `CollisionObjectConstructFunction` is the collision object constructor. The meanings of `size1`, `size2`, the `flag*` parameters, and `valueObject` are unknown.

- `EntityDieFunction` is *Die*, which kills a server entity, with the death effect when `isEffectShown` is 1.

- `SpeedEffectsFunction` applies the active effects and the hit slowdown in each entity update.

- `AddReferenceFunction` adds a reference to `entity`. The game's mover tick calls it on an APC when a unit boards it.

- `HealerConstructFunction` builds a game healer for `entity`, with the heal range `rangeM` and the hit points per heal `healHitPoints`.

- `isDeathEffectShown`: argument of `gc::killEntity` that plays the death effect
- Entity fields (docs/game/entities.md, section "Server entity"):
  - `entityTeam`: team byte, passed by address to `gc::sendHitPoints`
  - `entityX`, `entityY`: float map position in the game's (x, z) plane: `entityY` holds the game's z coordinate
  - `entityHeadingAngle`: float angle whose (sin, cos) is the mover heading
  - `entityRadius`: float collision radius, copied from `typeRadius`
  - `entityHitPoints`: signed 16-bit hit points
  - `entityIsAlive`: byte flag, 0 once the unit is dead
  - `entitySquadId`: 16-bit squad id
  - `entityId`: entity id, sent in the squad member lists
  - `entityType`: unit type, with the `type*` fields
  - `entityMover`: mover, with the `mover*` fields of gc_movement.h, or null
  - `entityWeapon`: weapon object of a server entity
  - `entitySlowSec`: slow timer, counted down by the game
  - `entityIsActive`: byte flag; the game's `Update` and `Steer` skip the unit while it is 0 (inferred)
  - `entityMaxHitPoints`: 16-bit full hit points
  - `entityIsInvulnerable`: byte flag; the damage functions skip the unit
  - `entityCarrier`: carrying APC, or null; `Mover::Update` (0x50eec0, at 0x50f634) sets it to board the unit
  - `entityKillerSquadId`: 16-bit squad id of the killer, for the kill credit
  - `entityKillerClient`: client of the killer squad
- `runOutSlowSec`: slow timer value that applies no slowdown
- Weapon object fields (docs/game/aiming.md, section "Weapon object"):
  - `weaponRecord`: weapon data record (WEAPONS.TXT entry)
  - `weaponNextFireTime`: float game clock time of the next shot
- Weapon data record fields (docs/game/aiming.md, section "Weapon data"):
  - `weaponRecordRange`: float `Range`, in meters
  - `weaponRecordMover`: mover data of the projectile
- `moverDataKind`: offset of the projectile kind in the mover data
- `ballisticMoverKind`: projectile kind of `Ballistic` (artillery) mover data
- Unit type fields, read from the unit's ENT file by `EntityData::LoadMe` (0x4212c0) (docs/game/entities.md, section "Unit data"):
  - `typeWreckModelCount`: count of wreck model names; with 0, no wreck is created at death (docs/game/dropships.md)
  - `typeMoverType`: int `moverType*` value; 2 is air
  - `typeChildOffsetHeight`: float height offset of the child object
  - `typeBarrelOffsetHeight`: float height offset of the barrel
  - `typeHasBarrel`: byte flag
  - `typeFireOffsets`: pointer to the fire offsets, entries of x, height, and y floats
  - `typeFaction`: faction of the unit type (one byte)
  - `typeRadius`: float unit radius, in meters
  - `typeAcceleration`: float `Acceleration`, copied to the mover
  - `typeFriction`: float `Friction`, the speed loss of the mover's *Friction*
  - `typeTopSpeed`: float `MaxSpeed`, copied to the mover
  - `typeTurnRate`: float turn rate from `TurnSpeed`, in rad/s
  - `typeTerrainClass`: byte: highest grid cell value the unit crosses
  - `typeViewRange`: float `ViewRange` (docs/game/aiming.md)
  - `typeCloseRange`: float `TurnOffset`, the close range of *Steer*
  - `typeAnimalKind`: `EasterEggAnimalType` byte (stored at 0x422537): 1 to 4 for the animals, 0 for other types
- `fireOffsetHeight`: offset of the height in a fire offset entry
- Values of `typeMoverType` (2 is air):
  - `moverTypeBuilding`: buildings
  - `moverTypeFoot`: infantry on foot
  - `moverTypeVehicle`: ground vehicles
  - `moverTypeHover`: hover units, which include every Order and Phoenix ground vehicle
- `healerBytes`: byte size of a game healer, a special object that heals units (docs/game/entities.md, section "Healers")
- Game healer fields:
  - `healerHealedId`: 16-bit id of the most recently healed entity
  - `healerEntity`: the entity that heals
  - `healerHealWaitSec`: float seconds until the next heal, set to 1 after each heal
- `gameHealRangeM`: heal range in every game healer file

- `UnitType_`: Unit type, with the fields of the `type*` constants of the same names (README.md, "Game object structs").
- `UnitType_::moverType`, `UnitType_::viewRange`, `UnitType_::animalKind`: the fields at `typeMoverType`, `typeViewRange`, and `typeAnimalKind`

- `Entity_`: Server entity, with the fields of the `entity*` constants of the same names; `isAlive` and `isActive` hold `entityIsAlive` and `entityIsActive`.
- `Entity_::x`, `Entity_::y`, `Entity_::isAlive`, `Entity_::type`, `Entity_::isActive`, `Entity_::carrier`: the fields at `entityX`, `entityY`, `entityIsAlive`, `entityType`, `entityIsActive`, and `entityCarrier`

- `gc::isOnGround` tells whether a unit can run over units or trample grass: it is alive, active, has a mover, and is not carried by another unit. The callers test the mover type themselves.

- `gc::readEntityPosition` returns the map position of `entity`, without its height.

- `gc::readMoverType` returns the `moverType*` value in the unit type of `entity`.

- `gc::isVehicleMoverType` tells whether `moverType` belongs to a vehicle or a hovercraft.

- `gc::boardMember` sets and references `carrier` as the carrier of `entity`, as the game's mover tick does, and sends the APC entry of the unit's squad through the server session `session`.

- `gc::addReference` adds a reference to `entity`, as the game's mover tick does to an APC that a unit boards.

- `gc::killEntity` kills the server entity `entity` through the game's *Die*, with the death effect when `isEffectShown` is true.

- `gc::findEntityType` returns the entity type of the ENT file `FileName`. The game's type lookup destroys `FileName`, so that the caller must not free it.

- `gc::constructHealer` builds a game healer in the `healerBytes` bytes at `healer` for `entity`, with the heal range `rangeM` and the hit points per heal `healHitPoints`, and returns it.

- `gc::isDamageLimited` tells whether the damage functions skip the units whose squad has its damage flag at 0. TODO: confirm what the global byte and the squad byte mean.
