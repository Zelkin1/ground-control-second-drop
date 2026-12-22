# gc_squads.h

This header gives the mod, in namespace `gc`, the gc.exe addresses and call types of the game's squad functions, the field offsets of the squad object, helpers that read the squad members, team, and computer control byte, and wrappers of the game's member add, alliance test, and member id send. The addresses and offsets were found by reverse engineering gc.exe, and docs/game/squads.md describes them. Offsets are in bytes from the object start. Each `*StolenBytes` value is the length of the whole instructions at the start of a hooked function that the 5-byte hook jump overwrites, read from the disassembly; a wrong count would cut an instruction.

- Game squad functions, and code addresses inside them:
  - `isAlliedTeamAddress`: alliance test of two team bytes
  - `squadDestructorAddress`, `squadDestructorStolenBytes`: `Squad::~Squad`, also run for computer squads
  - `squadUpdateAddress`, `squadUpdateStolenBytes`: `Squad::Update`, once per squad per game tick
  - `addSquadMemberAddress`: adds an entity to a squad
  - `squadMoveAddress`, `squadMoveStolenBytes`: `Squad::MoveTo`
  - `queueMoveAddress`, `queueMoveStolenBytes`: appends a move to the squad order queue
  - `attackOrderAddress`, `attackOrderStolenBytes`: attack order (thiscall: squad, target entity, clear-queue byte)
  - `attackUnloadReturnAddress`: return address of the unload call in the attack order
  - `unloadSquadAddress`, `unloadSquadStolenBytes`: unload (thiscall: squad; returns 1 when the members left the carrier)
  - `sendSquadMemberIdsAddress`: sends the squad id and the member ids to a client
  - `guardUpdateStartAddress`, `guardUpdateEndAddress`: start and end of the guard update code, which calls `Squad::MoveTo` to send a guarding squad to a random point near the guarded entity
  - `squadSearchReturnAddress`: return address of the pathfinder update call (at 0x50a6b3) in the squad route search (0x50a6a0)
  - `orderMoveAddress`, `orderMoveStolenBytes`: `Squad::OrderMove`, which starts a squad move
  - `moveUnloadReturnAddress`: return address of the unload call on the move-order path of `Squad::ProcessOrder` (0x50ac20)

- `IsAlliedTeamFunction`: Type of the alliance test (`isAlliedTeamAddress`).

- Types of `Squad::~Squad` (`squadDestructorAddress`) and `Squad::Update` (`squadUpdateAddress`):
  - `SquadDestructorFunction`
  - `SquadUpdateFunction`

- Types of the member add (`addSquadMemberAddress`) and the member id send (`sendSquadMemberIdsAddress`):
  - `AddSquadMemberFunction`
  - `SendSquadMemberIdsFunction`

- `SquadMoveFunction`: Type of `Squad::MoveTo` (`squadMoveAddress`). `point` holds the x coordinate, the height, and the y coordinate, and a nonzero `isQueueCleared` drops the queued orders. The meaning of `flag` is unknown (TODO: confirm).

- Types of `Squad::OrderMove`, which the player move orders (with or without a facing) call directly, and of the queue append. The game starts the next queued move as a quiet order:
  - `OrderMoveFunction`
  - `QueueMoveFunction`

- Types of the unload (`unloadSquadAddress`) and the attack order (`attackOrderAddress`):
  - `UnloadSquadFunction`
  - `AttackOrderFunction`

- Squad fields (docs/game/squads.md, "Fields"):
  - `squadName`: game string of the squad name
  - `squadMemberVector`: pointer to the game vector of the member entity pointers
  - `squadTeam`: team byte, 0 to 9
  - `squadIsComputerControlled`: nonzero while the computer commands the squad; `AiSquad::TakeControl` (0x503b40) clears it
  - `squadDestinationX`, `squadDestinationY`: current squad destination
  - `squadParkingList`: list of final parking positions, one per member
  - `squadState`: current squad activity, `squadState*`
  - `squadQueueTail`: last node of the order queue
  - `squadFormationType`: byte of the formation type
  - `squadFacingX`, `squadFacingY`: current squad facing
  - `squadClient`: owner client, 0 when no player controls it
  - `squadId`: 16-bit squad id
  - `squadFilledCount`: member count of the full squad
  - `squadGuardedEntity`: entity guarded by the squad, stored by `Squad::Guard` (docs/game/squads.md, "Guard order")
  - Pending order fields, filled by `Squad::OrderMove` (0x50ab30):
    - `squadPendingOrderType`: type of the pending order, values below
    - `squadOrderDestinationX`, `squadOrderDestinationY`: destination of the pending order
    - `squadOrderFacingX`, `squadOrderFacingY`: facing of the pending order
    - `squadOrderIsQuiet`: byte flag of a quiet order
- Values of `squadState`:
  - `squadStateIdle`: the squad stands idle
  - `squadStateMoving`: the squad moves
  - `squadStateAttacking`: the squad attacks
  - `squadStateBoarding`: the squad drives to a carrier to board it
  - `squadStateGuarding`: guards the entity at `squadGuardedEntity`
  - `squadStateSearching`: the squad searches a route
- Values of `squadPendingOrderType`:
  - `pendingOrderNone`: no pending order
  - `pendingOrderMove`: pending move order

- `Squad_`, `Squad_::team`: Server squad, with the field of `squadTeam` (README.md, "Game object structs").

- `gc::getSquadMembers` returns the entity pointers of the members of `squad`. The array belongs to the game and is not copied.

- `gc::getSquadTeamField` returns the address of the team byte of `squad`, in the form that `gc::isAlliedTeam` takes.

- `gc::isComputerSquad` tells whether the computer commands `squad`, from its control byte, because `AiSquad::TakeControl` (0x503b40) clears that byte but does not change the vtable.

- `gc::addSquadMember` appends `entity` to the members of `squad` and stops the squad, through `Squad::AddMember` (`addSquadMemberAddress`), whose int result is not used.

- `gc::isAlliedTeam` tells whether two team bytes, such as from `gc::getSquadTeamField`, are allied: a team is its own ally, and its other allies depend on the game mode (docs/game/squads.md).

- `gc::sendSquadMemberIds` sends the squad id and the member entity ids of `squad` to `client`, in the game message 0x3f.
