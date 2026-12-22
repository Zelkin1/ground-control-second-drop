# Server and client sessions

The game runs a server (`SV_Session`), which simulates the mission, and a client (`CL_Session`), which shows it; in single player both run in one process. This file covers the session objects, the messages between them, the special objects, and the client copies of entities and squads. See [README.md](README.md) for the conventions.

## Server

* The server object is at `[0x82f504]`, NULL when this game runs no server. Its session (`SV_Session`) is at `+0x3c`.
* The squad lookup (**0x4ee960**, thiscall: server, squad id) returns the squad, or 0 when the session is NULL. It calls `SV_Session::FindSquad` (**0x4f2ea0**, thiscall: session, squad id), which the order handlers also use.

| Session offset | Meaning |
|---|---|
| `+0` | pointer to the client table: client pointers from `+0` (null in empty slots) and the slot count byte at `+0x20`. The client lookup (0x4f6e20, thiscall: table, id byte) returns the client whose id byte `+0x40` matches, or NULL; it walks the slots with 0x4f6870 (first), 0x4f6890 (get) and 0x4f68b0 (next). A client holds its team at `+0x7d` and its state at `+0x60` |
| `+0x24` | object whose `+8` is the session type; `CreateClientSquads` stops on an empty dropship unless the type is 2 (TODO: confirm that 2 means multiplayer) |
| `+0x2c` | squad container: an iterator, then 200 squad pointers from `+0x30`; the squad with id `id` sits in slot `id % 200` |
| `+0x350` | entity lists, an object inside the session (0x4f9320 removes one entity, 0x4f9500 kills those of a squad id). It holds three doubly linked lists (node: entity `+0`, next `+4`, previous `+8`), each as head, iterator, tail: entities with a mover at `+0x0c`, entities without a mover but with a weapon (entity `+0x5c`) at `+0x2c`, and the other entities, such as most buildings, at `+0x1c` |
| `+0x3b8` | list of drop zones: head `+0x3b8`, tail `+0x3c0`, count `+0x3c4`; node: zone `+0`, next `+4`, previous `+8`. Zone (0x14 bytes, constructor 0x4fe4e0): name `+0`, team byte `+4` (0xff: every team), flag `+5` keeps the zone after use (0xff when the script value is below 1), position x `+8`, y `+0xc`, direction `+0x10`. `Script_AddDropzone` (0x4f1890) appends a zone and sends it to each client in state `+0x60` ≥ 4 whose team `+0x7d` equals the zone team, or to all of them for 0xff |

* Squad container functions: 0x4f8500 adds, 0x4f8570 finds, 0x4f8490 hands out the next free id. The session update deletes a squad whose update returns 0 only when it has no client (`+0xa4`), so the empty squads of a player stay.
* Order handlers (`SV_Session::Parse*`): [movement.md](movement.md#server-order-intake-sv_session). `SV_Session::ParseDropship` (0x4f4e50): [dropships.md](dropships.md).
* The kill notice (0x4f1df0: session, entity, killer squad, killer client) tells the clients of a kill with its effect; 0x4f02d0 removes an entity by id without one.
* 0x4f0570 runs slot 4 of a special object for each client whose state `+0x60` is at least 4, when the object goes.

### Creating entities and squads

* `SV_Session::Script_CreateEntity` (**0x4f0bc0**, thiscall on the session: owner client, squad id, entity type, position x, height, y, a one-byte team object, a weapon data record or NULL, direction, name string, a byte that sends the entity to the clients; `ret 0x24`) creates one server entity (0xd4 bytes, constructor 0x4f9920), the weapon object when a record is given (0x50b0f0 through 0x4fa320) and calls 0x4f8850 and, when asked, the send (0x4f5690). Scripts pass the owner 0 and the squad id −1.
* A session function (**0x4f0840**, thiscall: name, type, position x and y, count, team, weapon record, direction) creates a squad (0x294 bytes, constructor 0x502880) and fills it. The script action that creates units calls it (at 0x51a1e2), or `Script_CreateEntity` alone when the count is below 1.
* The fill of a squad (**0x4f08f0**, thiscall on the session: squad, entity type, ground point x and y, count, team byte, weapon data record or NULL, direction; `ret 0x1c`) copies the team into the squad, clears the squad byte `+0xac` (0x509b20), and lays out `count` positions with `CalculateFormationPoints` (0x4e7be0) around the point. It retries with a larger terrain class while that fails. For each position, it creates an entity with `Script_CreateEntity` (0x4f0bc0; owner 0, squad id −1, not sent), adds it with `Squad::AddMember` (0x504af0, see [squads.md](squads.md#members-losses-and-refills)), and sends it to the clients.
* The entity send (**0x4f5690**, thiscall: session, entity) runs entity vtable slot 3 for each client whose state `+0x60` is above 3.
* `SV_Session::CreateClientSquads` (**0x4f1f20**) makes each squad of a dropship record with the constructor (0x504220, client at `+0xa4`), fills it with the squad fill (0x4f08f0; count = squad size byte `+0x80` of the type, team of the client `+0x7d`, the record from the squad record `+4`, which the argument position marks as a weapon record, TODO: confirm), keeps it in the record (`+0x1c`), and writes the messages 0x3d (`Squad::ReportCreationalData` 0x507b90) and 0x3f (0x507c60: squad id, member count, member entity ids `+0x4c`) to the client. The client hands 0x3d to `IngameInterface::ParseCreateSquad` (0x4ac610) and 0x3f to a second handler (0x4ac9f0). Without squads, it logs an error and stops when the session type `[session+0x24]+8` is not 2.
* `SV_Session::ReinforceClientSquads` (**0x4f2750**; the server dropship update calls it when the dropship has `+0x15` set) refills only the squads of the record that have no living member (0x509450: a member with hit points `+0x32` above 0). It kills the entities with that squad id at `+0xd0` (0x4f9500 on session `+0x350`), resets the squad (0x50a640), fills it to its full size, writes message 0x3f to the client and runs a squad function (0x50b030; entity event 0x1f through 0x4fc0b0 for each member; meaning *unknown*).
* The client resets the charges of a squad at every message 0x3f (`CL_Squad::SetControlledEntities`, below). That fits the refill of a whole squad by `ReinforceClientSquads`, where the server resets its charges too (0x50a640).

## Messages

| Id | Direction and meaning |
|---|---|
| `CLCMD_MOVE` | client to server: move order |
| 0x3d | squad creation data (`Squad::ReportCreationalData` 0x507b90); the client hands it to `IngameInterface::ParseCreateSquad` (0x4ac610) |
| 0x3f | squad id, member count and member entity ids (0x507c60); the client hands it to 0x4ac9f0, which calls `CL_Squad::SetControlledEntities` |
| 0x4b | stop accepted |
| 0x4d | move denied ("Movement denied", `moveno*.wav`) |
| 0x4e, 0x4f | queued move accepted, refused |
| 0x50, 0x51 | attack accepted, refused |
| 0x54, 0x55 | force fire at a point accepted, refused |
| 0x5c, 0x5d | drop accepted, no landing spot |
| 0x5e | pop the waypoint marker (squad arrived) |
| 0x5f, 0x60 | board order (`CLCMD_LOADAPC`) accepted, refused |
| 0x61 | `SVCMD_ENTITYENTERAPC`: a unit boarded an APC |
| 0x6d | mission soundtrack (`ParseSoundTrack` 0x4a30e0) |

The message layouts beyond these ids are not decoded.

## Special objects

* The server keeps special objects, such as the server dropships, in the container `0x893618`, a linked list (node: object, next). The add function (**0x500050**, thiscall: container, object) gives the object the next 16-bit id (`+4`) and sends it to the clients. 0x500360 tells whether a dropship of a client is already on its way.
* The container update (**0x4fffa0**) runs slot 1 of each object. For an object that returns 0, 0x4f0570 runs its slot 4 for each client, and the container deletes the object (slot 0). The only direct caller of the container update is the session function 0x4f2eb0. An object can add new objects to the container from its own update: a dropship that lands a Command APC creates it, and the entity constructor adds its healer.
* An object sends itself with three base messages, which the server object writes from its id `+4` and its type byte `+8`. The create message 0x63 (0x518d00: type, id) comes from slot 2 at the add, the destroy message 0x64 (0x518d40: id) from slot 4 at the removal, and the update message 0x65 (0x518d70: id, type) from slot 5. Each object type writes its own fields after these. 0x4f05d0 (thiscall: session, object; `ret 4`) runs slot 5 for each client whose state `+0x60` is at least 4.
* The client creates special objects in `CL_SpecialObjectContainer::Create` (0x4ba910) and removes one by id in `CL_SpecialObjectContainer::Destroy` (0x4bac10: slot 3 with the message, then the destructor). A client object carries the id of its server object at `+4`. The types of `Create`, with the object size and constructor: 0 (0x14, 0x4daa60), 1 (0x18, 0x4d9b60), 2 dropship visual (0x50, 0x4da030), 3 (0x18, 0x4d94a0), 4 (100, 0x4d9010), 5 heal ray (0x78, 0x4d8ba0, see [entities.md](entities.md#healers)), 6 (0x48, 0x4d8630), 7 (0xa0, 0x4d76b0), 8 (0x94, 0x4d67b0). The meaning of types 0, 1, 3, 4, 6, 7 and 8: TODO: confirm.
* Dropships: [dropships.md](dropships.md).

## Client

* `SessionClient` (fields: `+0` loading music stream, `+4` fade-out started, `+0xac` `CL_Session`): `SessionClient::Init` (0x4a4af0) and `SessionClient::SessionUpdate` (0x4a6950); its music functions are in [sound.md](sound.md). The session teardown (0x4a49e0) stops a remaining loading stream, then destroys `CL_Session` (0x4a0640).
* `CL_Session`: update 0x4a39f0, `CL_Session::InterfaceUpdate` (0x4a3a70), the frame update of the interface (0x4a31c0), the options apply (0x4a3ca0). Its soundtrack object is at `+0x24`.
* `CL_Session::SetupWorld` (0x4a1640) loads the mission files, builds the terrain, creates the props, and then reads the `.ENV` file. It makes each file name from the mission path (a game string at `+0x4c` in the `CL_Session`) and a file extension, such as `.prp`.
* `CL_Session::ParseCreateEntity` (0x4a2610) creates client entities. On failure the game stops with "ParseCreateEntity(): Failed to create entity at index N".
* The visibility update (0x4a2f80) reads a bit mask of 600 entities from the server and shows or hides each client entity.

### Client entities

* The table `0x6e6320` holds 600 client entity pointers, indexed by the 16-bit entity id; 600 means "no entity".
* `CL_Entity::Create` (**0x4bb4f0**, called by `CL_Session::ParseCreateEntity` 0x4a2610) builds a client entity (0xd8 bytes, constructor 0x4bb280). It reads the type (found by name with 0x420cd0, kept at `+4`) and the position (`+0x44`), then runs the model creation (**0x4bb730**, thiscall: entity). The model creation loads `EntModels\` plus the model name of the type (type `+0x14`) with a loader (0x42e1e0), builds a model (class 0x444920, vtable 0x611744) at `+0xc` and adds it to the scene. When the load fails, as with an empty model name, it returns 0. `CL_Entity::Create` then returns NULL, and the game stops with "ParseCreateEntity(): Failed to create entity at index N". A new entity starts hidden (0x4bc990 with 0) until the server shows it.
* Scene: for a type of category 0 (type `+0x38`; buildings, *inferred*), a scene function (0x42b190) adds the model to a quadtree of static models at `[0x6a8094]+0x84c` (insert 0x442c10, walk 0x443630) or to a list at `+0x894`. For other types, another function (0x42b460) adds it to that list (removal 0x42b4f0). The destructor (0x4bb450) removes and deletes the model of a type of another category. For a building, it only hides the model (model vtable slot 4, 0x4452c0), and the quadtree deletes the model when the map is freed.
* Visibility: the model byte `+0x38` (set to 1 by the constructor 0x443f20) tells whether the model is shown. A visibility setter (0x4bc990, thiscall: entity, byte) shows or hides the model of a client entity, and a getter (0x4bccd0) reads the byte. The visibility update (0x4a2f80) reads a bit mask of 600 entities from the server and shows or hides each entity of the table (0x6e6320). An entity whose type has the byte `+0xda` set is not hidden there. The mouse pick (0x4aefe0) skips entities with a hidden model; the nearest pick (0x4af660) and many interface functions also read the byte.
* Draw: the draw passes reach a model only through slot 1 of its vtable (0x445410: thiscall, model and view, `ret 4`), and they ignore its result. For a hidden model, the draw returns −1 at once.
* The base game archives hold no empty model: `null` (the `NULL*.ENT` types) and `Dummy_1` (`LAVA_SOUND_DUMMY.ENT`) are not in them. `NULL.MOD` is only in the DARKCONS add-on.
* Clearing the model byte `+0x38` would not hide a model for long, because the visibility update sets it again, and the mouse pick skips the entity while it is clear. Moving the model would not work either, because the pick uses the model position. A model whose draw slot only returns (0x50bb10) is never drawn, and the pick still finds its entity (see [drawing.md](drawing.md#models)).

| Offset | Meaning |
|---|---|
| `+4` | unit type (found by name with 0x420cd0) |
| `+8` | weapon data record (0xa8 bytes, `Range` at `+0x20`), or NULL; the range test of the cursor (0x4af9d0) reads it |
| `+0xc` | model |
| `+0x21` | team |
| `+0x24` | squad |
| `+0x28`, `+0x2a` | full hit points and hit points, int16 |
| `+0x38` | dead-reckoned position x, height, y |
| `+0x44` | shown position x, height, y (the order x, height, y is *inferred* from the order preview) |

* Hit points: `CL_Session::ParsePowerUpdate` (0x4a2d80, message 0x47: team, entity id, hit points) and `CL_Entity::Create` call the hit point setter (**0x4bcce0**, thiscall: client entity, hit points in the low 16 bits; first bytes `push -1; push 0x5f9708`). It returns 1 when the value rose, −1 when it fell and 0 when it stayed, and `ParsePowerUpdate` passes a rise or a fall to 0x4b1820. While the hit points stay above 0, it starts the model animation `UNHURT` (model vtable slot 2, which takes a game string), then `HURT` when the hit points are at most half of the full hit points (0.5, 0x611380), then `HURT2` at most 0.3 of them (0x612004). It also sets two floats `+0x2c`, `+0x30` from the hit point fraction.
* The damage look comes from these model animations. Aircraft models (`CC_ATTACKAERODYNE.MOD`, `CC_BOMBERAERODYNE.MOD`, `WC_ATTACKAERODYNE.MOD` in `graphics.sdf`, folder `PACKMOD/ENTMODELS/`) have `STAND` and `HURT`, with the smoke effects `HURT_STREAK_BLACK_1` or `SMOKE_WHITE`, but no `UNHURT`. So an aircraft whose hit points rise again keeps `HURT` and its smoke. Ground models such as `CC_LIGHTTANK.MOD` and `CC_APC.MOD` have `UNHURT`, `HURT` and `HURT2`. In the base game, healers never heal aircraft (see [entities.md](entities.md#healers)).
* `CL_Entity::Interpolate` (**0x4bbe10**): dead-reckoning plus exponential error correction. The rate is the console variable `movement_smoothing` (float `@0x67af84`, default 4.0/s; alpha = rate·dt, clamped to 1). This is cosmetic only: the server simulates all movement, and the client only interpolates.
  * It moves the dead-reckoned position `+0x38` by a velocity times the frame time (settings `+0x1a0`), then adds alpha × (`+0x38` − `+0x44`) to the shown position `+0x44`. The shown position gets no velocity term. So at a steady speed v, the shown position and the drawn model trail the dead-reckoned position by about v / rate: 5 m at 20 m/s.

### Client squads (`CL_Squad`)

The interface keeps a list of the player's client squads at interface `+0x1a4` (node: squad, next). 0x4ac2e0 finds one by id.

| Offset | Meaning |
|---|---|
| `+0` | byte; `SetControlledEntities` writes 10 |
| `+2` | squad id |
| `+4` | terrain class of the squad (the cursor update takes the smallest of the selected squads) |
| `+0xc` to `+0x27` | charges: special weapon component `+0xc`, special equipment component `+0x18` |
| `+0x28` | squad number, which the squad search of `SelectSquads` (0x4aee70) matches |
| `+0x2c` | member list (count at list `+8`; each node starts with the 16-bit entity id) |
| `+0x30` | squad icon widget |
| `+0x34` | selected flag |

* `CL_Squad::SetControlledEntities` (**0x4c66b0**, thiscall: client squad, interface, message, team byte; `ret 0xc`) rebuilds the member list from message 0x3f, gives each client entity its squad (`+0x24`) and team (`+0x21`), resets the special weapon component (0x4ceaa0: count from the weapon record `+0x44`, time = game clock) and the special equipment component (0x4cebb0: count = first int of 0x4255d0(id), time = game clock, `+0xc` = 0), clears the selected flag and writes 10 into `+0`.
* `CL_Squad::SetSelected` (**0x4c6870**, thiscall: squad, flag) sets `+0x34` and the state of the squad icon.
* 0x4c6920 tells whether the member list is not empty; 0x4c6930 returns the 16-bit id of the first member, or 600 for an empty list.
* Seen in game: when the charges block `+0xc`–`+0x27` keeps its values across a message 0x3f, the equipment of the squad keeps working.
