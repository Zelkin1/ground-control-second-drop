# gc_dropships.h

This header holds the gc.exe addresses, function types, and wrappers of the dropship functions and data, the field offsets in the server dropship and the dropship visual, and the functions of gc_dropships.cpp that find dropships and drop zones. Offsets are in bytes from the object start; docs/game/dropships.md describes them. A `*StolenBytes` value is the length of the whole instructions that a hook overwrites at the start of the function.

- `dropshipVisualUpdateAddress`, `dropshipVisualUpdateStolenBytes`: Update of the client dropship visual.
- `addSpecialObjectAddress`: Adds an object to the special object container and returns its 16-bit id.
- `serverDropshipConstructAddress`, `serverDropshipConstructStolenBytes`: Server dropship constructor, which starts with `push -1` and `push 0x600499`.
- `serverDropshipUpdateAddress`, `serverDropshipUpdateStolenBytes`: Server dropship update.
- `landingSearchAddress`: The landing search moves a point to the nearest spot where a dropship can land.
- `serverDropshipVtableAddress`: Vtable that tells server dropships apart from other special objects.
- `specialObjectContainerAddress`: The special object container is a linked list of the server's special objects. It sends new objects to the clients and owns them from then on.
- `specialObjectId`: Offset of the 16-bit special object id, the same in a server dropship and its visual.
- `containerFirstNode`: Offset of the first node pointer in the special object container.
- Fields of a server dropship:
  - `serverDropshipTeam`: team, in a dropship that the mod called
  - `serverDropshipClientId`: owner's client id, in a game dropship
  - `serverDropshipName`: game string of the dropship name, compared with `calledDropshipName`
  - `serverDropshipPosition`: landing position, three floats: x, height, y
  - `serverDropshipDirection`: float direction that the constructor received (unit: TODO: confirm)
  - `serverDropshipTimer`: float seconds until the squad drop
- `serverDropshipBytes`: byte size of a server dropship, which the caller allocates before the constructor runs
- `dropshipRadiusM`: collision radius of a dropship
- Fields of a dropship visual (client special object):
  - `dropshipVisualEmitter`: sound emitter of the engine sound
  - `dropshipVisualModel`: model of the ship
  - `dropshipVisualShadowModel`: model of the ship's shadow on the ground
  - `dropshipVisualAgeSec`: seconds since the visual started
  - `dropshipVisualState`: 0 while the visual descends
- `dropshipVisualTouchdownSec`: visual time at which the ship touches down and the ground animation starts; the game update reads it from the float at 0x6128e4.
- `dropshipVisualTakeoffSec`: visual time at which the game update (0x4da510) starts the takeoff.
- `calledDropshipName`: Name that marks the server dropships and landed dropships created by the mod.

- `gc::isCalledServerDropship` tells whether the special object `dropship` is a server dropship that the mod created, by its vtable and its name.

- `gc::findLandingGameDropships` writes into `Points`, up to its length, the map positions of the game-created dropships of `team` that have not placed their squads yet, and returns their count.

- `gc::findDropZones` writes into `Points`, up to its length, the map positions of the drop zones for `team` or all teams, and returns their count, 0 without a server session.

- `LandingSearchFunction`: The landing search moves the map point `point` (x, y) to the nearest spot where a dropship can land, and returns false when it finds none.

- `AddSpecialObjectFunction`: Adds `specialObject` to `container`, which owns it from then on, and returns its 16-bit id.

- `SpecialObjectUpdateFunction`: Updates a special object; when it returns false, the container removes the object.

- `ServerDropshipConstructFunction`: Game server dropship constructor. `faction` is numbered as `sim::Faction` (pathfinding.h), and only the low byte of `team` is read (docs/game/dropships.md, section 'Server dropship').

- `gc::addSpecialObject` adds `object` to the special object container `container`, which owns it from then on, and returns its 16-bit id.

- `gc::moveToLandingSpot` moves the map point `point` (x, y) to the nearest spot where a dropship can land, and returns false when it finds none.

- `gc::constructServerDropship` builds a server dropship, named with a copy of `Name`, in the `gc::serverDropshipBytes` bytes of `dropship` at `position` (x, ignored height, y).

- `gc::getSpecialObjectContainer` returns the special object container of the server, a gc.exe global.
