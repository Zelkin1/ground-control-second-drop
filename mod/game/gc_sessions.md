# gc_sessions.h

This header defines the gc.exe 1.0.1.1 addresses and function types of the session functions, the session globals, and the field offsets in the client session, client entities, client squads, the environment object, and the server session. Its helpers find the session objects, a server squad, and a client entity, and call the session functions of the game. docs/game/sessions.md describes them. Offsets are in bytes from the object start. Each `*StolenBytes` value is the length of the whole instructions at the start of a hooked function that the hook moves to its trampoline.

- Client session functions (docs/game/sessions.md, section 'Client'):
  - `sessionDestroyAddress`, `sessionDestroyStolenBytes`: `CL_Session` destructor, which destroys the interface.
  - `sessionInitAddress`, `sessionInitStolenBytes`: `CL_Session::Init`, which builds the in-game interface.
  - `clientEntityDeathAddress`, `clientEntityDeathStolenBytes`: `CL_Session::EntityDeath`, which creates the wreck.

- Call forms of the client session functions above, all thiscall on the session:
  - `SessionDestroyFunction`: destructor
  - `SessionInitFunction`: `Init`, with eight arguments of unknown meaning
  - `ClientEntityDeathFunction`: `EntityDeath`, with the dead client entity and its position

- Client entity and client squad functions (docs/game/sessions.md, section 'Client'):
  - `clientModelCreateAddress`, `clientModelCreateStolenBytes`: loads the model of the entity type
  - `setPowerAddress`, `setPowerStolenBytes`: hit point setter, which also starts the damage animations
  - `setControlledEntitiesAddress`, `setControlledEntitiesStolenBytes`: `CL_Squad::SetControlledEntities`
  - `setSelectedAddress`: `CL_Squad::SetSelected`
  - `hasMembersAddress`: tells whether the squad member list is not empty
  - `getFirstMemberAddress`: returns the id of the first member, or `noEntityId` for an empty list

- Call forms of the client entity and client squad functions above, all thiscall:
  - `ClientModelCreateFunction`: on the client entity
  - `SetPowerFunction`: on the client entity, with the new hit points
  - `SetControlledEntitiesFunction`: on the client squad, with the member list message
  - `SetSelectedFunction`: on the client squad, with 1 to select it and 0 to clear the selection
  - `HasMembersFunction`: on the squad, returns a nonzero byte when the member list is not empty
  - `GetFirstMemberFunction`: on the squad, returns a 16-bit entity id

- Server session functions, all thiscall on the session. Each send writes a message to clients:
  - `sendHitPointsAddress`: new hit points of an entity
  - `sendSpecialObjectAddress`: update of a special object
  - `createEntityAddress`: `SV_Session::Script_CreateEntity`
  - `sendApcEntryAddress`: boarding of an APC, `SVCMD_ENTITYENTERAPC`
  - `findServerSquadAddress`: `SV_Session::FindSquad`
  - `sendEntityAddress`: whole entity

- Call forms of the server session functions above, all thiscall on the session:
  - `SendHitPointsFunction`: with the team byte at `teamSlot`, the entity id, and the hit points
  - `SendSpecialObjectFunction`: with the special object
  - `CreateEntityFunction`: `SV_Session::Script_CreateEntity`. Scripts pass `ownerClient` 0 and `squadId` -1, and `weaponData` may be null. With a nonzero `isSent`, the game sends the new entity to clients.
  - `SendApcEntryFunction`: with the server squad
  - `FindServerSquadFunction`: with the squad id; returns null when no squad has it
  - `SendEntityFunction`: with the server entity

- `noSquadId`: squad id of an entity outside any squad
- Global pointers to the session objects, and the client entity table:
  - `sessionClientPointerAddress`: pointer to the `SessionClient`
  - `clientEntityTableAddress`: client entity pointers by 16-bit entity id
  - `serverPointerAddress`: server object pointer, `nullptr` without a server
- `SessionClient` fields (docs/game/sessions.md, section 'Client'):
  - `clientLoadingMusic`: loading music stream, `nullptr` without one
  - `clientIsFadeOutStarted`: byte, nonzero once the loading music starts to fade out
  - `clientSession`: `CL_Session`, inside the `SessionClient`
- `CL_Session` fields:
  - `clientSessionSoundtrack`: mission soundtrack (`CL_SoundTrack`)
  - `clientSessionInterface`: in-game interface, `nullptr` while none exists
  - `clientSessionEnvironment`: environment object, inside the session
- Environment fields: the .ENV playfield square (docs/game/drawing.md, section 'Sky'):
  - `environmentPlayfieldX`: x coordinate of the origin, float
  - `environmentPlayfieldY`: y coordinate of the origin, float
  - `environmentPlayfieldWidth`: float, playfield side length
- Client entity fields (docs/game/sessions.md, section 'Client entities'):
  - `clientEntityType`: unit type
  - `clientEntityWeaponData`: weapon data record from WEAPONS.TXT
  - `clientEntityModel`: model object of the entity
  - `clientEntityTeam`: team byte
  - `clientEntityMaxHitPoints`: full hit points, 16-bit
  - `clientEntityHitPoints`: current hit points, 16-bit
  - `clientEntityShownPosition`: shown position, updated by `CL_Entity::Interpolate` (0x4bbe10): the x coordinate at index 0, the height at index 1, and the y coordinate at index 2
- `maxClientEntities`: count of slots in the client entity table
- `noEntityId`: entity id that stands for "no entity"
- `hurtHitPointFraction`: fraction of full hit points at or below which the hit point setter starts the `HURT` animation
- Client squad fields (docs/game/sessions.md, section 'Client squads'):
  - `clientSquadId`: 16-bit squad id
  - `clientSquadTerrainClass`: byte, which the cursor update (0x4b0870) reads with the selected flag
  - `clientSquadCharges`, `clientSquadChargesBytes`: charges block: special weapon charges from `+0xc`, special equipment charges from `+0x18`
  - `clientSquadNumber`: byte that `SelectSquads` (0x4aee70) matches
  - `clientSquadEntityIds`: member list: its nodes start with a 16-bit entity id. The out-of-range cursor test (0x4af9d0) walks it as a game vector of 16-bit ids instead (`vectorBegin`, `vectorEnd`). TODO: confirm.
  - `clientSquadIcon`: icon widget of the squad
  - `clientSquadIsSelected`: byte flag
- `serverSession`: server session in the server object
- Server session fields (docs/game/sessions.md, section 'Server'):
  - `serverSessionClientTable`: pointer to the client table
  - `serverSessionSquadSlots`: array of `maxSquadSlots` server squad pointers, null in empty slots
  - `serverSessionEntityLists`: entity lists object, inside the session
  - `serverSessionDropZoneList`: linked list of drop zones, which `Script_AddDropzone` (0x4f1890) appends to
- `maxSquadSlots`: count of slots in `serverSessionSquadSlots`
- Client table of the server session:
  - `clientTableClients`: client pointers, `nullptr` in empty slots
  - `clientTableSlotCount`: slot count byte
- `maxClientSlots`: pointers that fit before the count byte
- Fields of a client in the client table:
  - `serverClientId`: id byte
  - `serverClientTeam`: team byte
- Offsets from `serverSessionEntityLists` of the lists of entities without a mover:
  - `unarmedFixedEntityList`: without a weapon, such as most buildings
  - `armedFixedEntityList`: with a weapon
- Drop zone fields:
  - `dropZoneTeam`: team byte, `everyTeam` for a zone of all teams
  - `dropZoneX`: x coordinate, float
  - `dropZoneY`: y coordinate, float
- `everyTeam`: team byte value that stands for all teams

- `UnitType_`, `Interface_`: Declared here for `ClientEntity_::type` and `gc::findIngameInterface`; gc_entities.h and gc_interface.h define them.

- `ClientEntity_`: Client entity, with the fields of the `clientEntity*` constants of the same names, and the three floats of `clientEntityShownPosition` (README.md, "Game object structs").
- `ClientEntity_::type`, `ClientEntity_::model`, `ClientEntity_::team`, `ClientEntity_::shownX`, `ClientEntity_::shownHeight`, `ClientEntity_::shownY`

- `gc::readServer` returns the server object, or `nullptr` when this game runs no server.

- `gc::findServerSession` returns the game session of the server, or `nullptr` when this game runs no server.

- `gc::findServerSquad` returns the squad with the id `id` in the server session `session`, or `nullptr` when no squad has that id.

- `gc::getClientEntities` returns the client entity table: `maxClientEntities` entity pointers indexed by entity id, null in free slots.

- `gc::findClientEntity` returns the client entity with `id`, or `nullptr` for an id outside the table, such as `noEntityId`, or a free table slot.

- `gc::readShownPosition` returns the x and y coordinates of the shown position of `clientEntity` (`clientEntityShownPosition`), without its height.

- `gc::getMemberIds` returns the 16-bit entity ids of the members of the client squad `squad`, read as a game vector (`clientSquadEntityIds`).

- `gc::createEntity` creates an entity with `SV_Session::Script_CreateEntity` and returns it. With `isSent`, the game also sends the new entity to clients.

- `gc::getFirstMember` returns the entity id of the first member of `squad`, or `noEntityId` for a squad without members.

- `gc::hasMembers` tells whether the member list of `squad` is not empty.

- `gc::sendApcEntry` sends the APC boarding of the server squad `squad` to the clients (`SVCMD_ENTITYENTERAPC`).

- `gc::sendEntity` sends the whole entity `entity` to the clients.

- `gc::sendHitPoints` sends the new `hitPoints` of the entity `id`, whose team byte is at `teamSlot`, to the clients.

- `gc::sendSpecialObject` sends the update of the special object `specialObject` to the clients.

- `gc::setSelected` selects the client squad `squad`, or clears its selection.

- `gc::readSessionClient` returns the `SessionClient`, or `nullptr` while there is none.

- `gc::findClientSession` returns the game session of the session client, or `nullptr` while there is none.

- `gc::findIngameInterface` returns the in-game interface of the client session, or `nullptr` while no mission runs.
