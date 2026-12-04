# Server squads

This file lists the functions and fields of the server squad: orders, states, the order queue, the formation layout, members and refills, teams, and the computer squads. Orders, states, arrival and the formation layout are described in [movement.md](movement.md#orders-and-the-squad); this file links there and adds what the movement notes leave out. See [README.md](README.md) for the conventions.

## Classes

* `Squad` (vtable **0x613330**; the third entry is `Squad::Update` 0x504950) is the squad of a player. The constructor 0x504220 builds the squads of a dropship with the client at `+0xa4`. `Squad::~Squad` is 0x504510. Slot 1 deletes the squad; a squad that loses its last member calls it at once.
* `AiSquad` (vtable **0x613304**; the third entry is `AiSquad::Update` 0x502ae0) is a computer squad. Its destructor (0x502950) calls `Squad::~Squad`. The script action that creates units makes a 0x294-byte squad with the constructor 0x502880.
* The vtable tells an `AiSquad` from a `Squad`, but not who controls it: the script action `PlayerControl` (case 0xf of `ScriptAction::PerformAction`, around 0x51ac00) gives an `AiSquad` to a player and back, and the vtable stays. With `ENABLE` it calls `AiSquad::TakeControl` (0x503b40, team byte): computer-control byte `+0x19` = 0, the team of the squad and its members set (*inferred*), `Squad::Stop`, owning client `+0xa4` = the `SV_GameClient` of the team (0x4f5aa0; "Couldn't get SV_GameClient for team %d" when none). With `DISABLE` it calls the release (0x503cc0): `+0x19` = 1, `+0xa4` = 0. It logs an error for `ENABLE` on a squad with `+0x19` = 0 and for `DISABLE` on one with `+0x19` = 1. Example: Order mission `W_MISSION6` adds the Crayven heavy tank squad "Crayven Annihilator Terradyne" (team 3) and later gives it to team 1.
* Which player controls a squad in multiplayer: TODO: confirm (`+0xa4` is a candidate).

## Fields

The fields that the movement uses are in [movement.md](movement.md#squad-fields-used-above). Other fields:

| Offset | Meaning |
|---|---|
| `+0x04` | name, a game string |
| `+0x14` | member vector: begin `[0]`, count `[2]`, end `[3]`, iterator `[4]` (pointers to entities) |
| `+0x18` | team byte, 0 to 9 |
| `+0x19` | computer-control byte: 1 while the computer controls the squad (`AiSquad` constructor 0x502880), 0 for a player squad (`Squad` constructor 0x504220) and after `AiSquad::TakeControl` (see "Classes"); also tested by the damage functions |
| `+0x2c` | enemy list: the union of the visible lists of the members, rebuilt every 0.5 to 1.5 s (0x509210; [aiming.md](aiming.md)) |
| `+0x50` | id of the special equipment |
| `+0x68` | cease-fire timer ([aiming.md](aiming.md)) |
| `+0x8c` | armor profile; when set, `Squad::AddMember` runs the profile setter on new members |
| `+0xa4` | owning client, 0 for squads that no player controls |
| `+0xa8` | squad id |
| `+0xaa` | number of refills of the whole squad (0x50a640 counts it up) |
| `+0xac` | member count at the last fill, byte |
| `+0x1bc` | last attacker ([aiming.md](aiming.md)) |
| `+0x1d8` | countdown to the next sight refresh ([aiming.md](aiming.md)) |
| `+0x1e4` | flag: charges do not go down |
| `+0x1e8`, `+0x1ec` | charges of the special equipment and of the special weapon |
| `+0x268` | `AiSquad`: idle order |
| `+0x274`, `+0x284` | `AiSquad`: lists of units and squads to protect |

## Orders

All described in [movement.md](movement.md#orders-and-the-squad):

| Address | Function |
|---|---|
| 0x504950 | `Squad::Update`: runs `ProcessOrder`, then the handler of the state `+0x30` |
| 0x50ac20 | `Squad::ProcessOrder`*: starts the pending order `+0x1f0` |
| 0x50ab30 | `Squad::OrderMove` (thiscall: destination pointer, facing x, facing y, quiet byte; `ret 0x10`): stores a move order |
| 0x505110 | `Squad::QueueMove` (thiscall: point pointer, facing pointer; returns a bool; `ret 8`): appends a queued move |
| 0x504bd0 | `Squad::Stop`(clear queue, b, keep heading) |
| 0x5068a0, 0x5069e0, 0x5068f0 | `OrderSetMovementMode`, *SetFormation*, `OrderSetFireBehaviour` |
| 0x5056d0, 0x505840 | attack order and its move helper |
| 0x505cc0 | force fire at a point (`SV_Session::ParseForceFire` 0x4f43d0 → 0x50aba0 → 0x505cc0; see [aiming.md](aiming.md)) |
| 0x50a6a0 | `Squad::CalculatingMoveOrderLogic`, state 13 |
| 0x50a7d0 | `Squad::SetupCalculatedMove` |
| 0x505200, 0x504df0 | *Squad::MoveDirect* and its wrapper |
| 0x506a20 | *PopQueuedOrder* |
| 0x505ed0 | *Evade* (stance `CHICKEN`) |
| 0x507ce0, 0x507db0 | target searches (*inferred*: visible enemies) |
| 0x505b40 | weapon target assignment |
| 0x512f80 | clears the ground-target flag `+0x5c` of an aimer; `SetupCalculatedMove` calls it for members that have an aimer |
| 0x519870 | stance parser |

* The queue item is 0x2c bytes. `QueueMove` appends an item of type 6 at the tail node `+0x40` (node: item, next, previous) and counts it in `+0x44`. It refuses an empty squad, the hold mode and a point whose cell blocks the first member. Its callers are `ParseStackMove` (0x4f3b20) and `ParseStackFaceMove` (0x4f3d60).
* The queue pop (call at 0x506dd3) runs `OrderMove(item, item[2], item[3], quiet 1)`, so the destination pointer that `OrderMove` receives is the queued item itself.
* State handlers of `Squad::Update`: 0 idle (0x506e50), 1 moving (0x507070), 3 attacking (0x507620), 10 APC boarding (0x507a80, [entities.md](entities.md#apc-boarding)), 13 calculating (0x50a6a0); 0x5082f0 ends state 6 (special weapon). The states 4, 8, 9, 11 and 12 belong to other activities (0x507a10, 0x5086f0, 0x509ea0, 0x50a270); which handler serves which state: TODO: confirm.

* Seen in game: the computer orders (`MoveDirect`) leave the search start `+0x204` and the destination `+0x1f4` at (0, 0).

## Formation layout and group orders

* The formation setter (0x507ee0), *SlotFor* (0x508030) and `SquadFormation::CalculateFormationPoints` (**0x4e7be0**, cdecl) are described in [movement.md](movement.md#final-parking-positions-formation-layout).
* The squad width function (**0x4e7bb0**: squad type, member count) returns (int)(√n + 0.9) for the square type 1 (constant 0x6130a8 = 0.9) and n for the other types. `Ingameinterface::CalculateSquadFormationPoints` (0x4b1020) multiplies it by the radius of the first member.
* Group orders of the player: [movement.md](movement.md#positions-of-squads-in-a-group-order-of-the-player). That the server pairs squads and positions by index is *inferred*.

## Members, losses and refills

* `Squad::AddMember` (**0x504af0**, thiscall: squad, entity) counts the member in the byte `+0xac`, appends it to the member vector, writes the squad id into entity `+0x3e` and into `+0x34` of the collision object at entity `+0x40`, runs the profile setter (0x4f9fd0) when `+0x8c` is set, appends a final parking position (`push_back` 0x4b8d80 on `+0x28`) and calls `Squad::Stop` (0x504bd0). Why it stops the squad: TODO: confirm. For player squads with `Ballistic` or `DropBomb` weapons it also sets the fire behavior 2 (hold fire; [aiming.md](aiming.md)).
* The member removal (**0x5048d0**, thiscall: squad, entity) removes a member; at 0 members it calls slot 1, which deletes the squad.
* 0x509b20 clears `+0xac`. A squad function (**0x509b30**) computes (`+0xaa` + 1) × `+0xac` minus the member count, the members lost in the mission (*inferred*; where the game shows it: TODO: confirm).
* The living member test (0x509450) looks for a member with hit points `+0x32` above 0.
* The refill reset (**0x50a640**) counts `+0xaa` up and resets the charges: weapon `+0x1ec` from the weapon record (`+0x4c` → `+0x44`), equipment `+0x1e8` from the first int of 0x4255d0(`+0x50`).
* `Squad::ReportCreationalData` (0x507b90) writes the message 0x3d, and 0x507c60 (thiscall: squad, client) writes the message 0x3f: squad id, member count and the entity ids `+0x4c` of the members.
* A squad function (0x50b030) runs the entity event 0x1f (through 0x4fc0b0) on each member: `protectorshield2.atm`, a spawn shield (*inferred* from the file name).

## Special weapons and equipment

* The squad equipment order (**0x508430**) needs a member, the act test (0x5063a0; it first unloads members carried in an APC) and equipment charges `+0x1e8` above 0. The equipment id is `+0x50`.
* Deployables and equipment on a position move the squad first (state 8, use in 0x5086f0). The others run `Squad::UseSpecialEquipment` (**0x5093c0**), which runs `Entity::UseSpecialEquipment` (0x4fc0b0) on each member and fails if one returns false. Charges drop by 1 per use unless `+0x1e4` is set.
* `Squad::UseSpecialEquOnPos` (0x509057) creates deployable structures with the client and id of the squad.
* Whether a client offers a use that the server then refuses when `+0x1e8` is 0: TODO: confirm.

## Teams and alliances

* The team is the byte `+0x18`, from 0 to 9. The alliance test (**0x4e6840**, thiscall: pointer to a team byte, pointer to another team byte) returns nonzero for allies. A team is its own ally. In the game modes 0 and 2 (global `0x67faa4`), {0, 2, 4}, {1, 3, 4} and {4, 5, 6} are also allied; in mode 1, only the same team or team 8; in other modes, none. `Squad::LogAlliedAndEnemyStats` (0x5099a0) uses it.
* Whether the yellow allies in the game have an allied team byte: TODO: confirm.

## Computer squads (`AiSquad`)

Described in [movement.md](movement.md#ai-squads-aisquad):

* *AiSquad::ExecuteOrder* (0x5037d0): script orders.
* *AiSquad::Update* (0x502ae0): protect lists, counter-attacks, idle orders, reposition while attacking; then `Squad::Update`.

## Guard order

* The client sends `CLCMD_GUARD` (squad id, entity id) for an order click on an allied entity (see [interface.md](interface.md#selection)). The server handler (**0x4f4cc0**, thiscall: session, client, message; its log lines name `SV_Session::ParseAttack`) finds the squad (0x4f2ea0) and the entity (0x4f90c0 on session `+0x350`), and calls *Squad::Guard* (0x50a160). On success it logs "CLCMD_GUARD for squad %d at entity %d" and answers `SVCMD_GUARD_CONFIRM` (message 0x62; client handler `IngameInterface::ParseGuardConfirm` 0x4aeb10).
* *Squad::Guard* (**0x50a160**, thiscall: squad, entity, byte clear queue; `ret 8`) fails for a squad without members, for an entity that is one of its own members, and when the order check (0x5063a0) fails. It then clears the queue (flag set), ends state 6 (0x5082f0), releases the old guarded entity (0x50de60), stores the entity at `+0x1e0`, takes a reference on it (0x50de30), and sets the state to 12. It checks no entity type, so buildings can be guarded.
* The guard update (**0x50a270**, state 12) first runs queued orders. With the guarded entity alive (`+0x3c`): when it was hit less than 2 s ago (its `+0x38` against the game clock, float 2.0 at `0x6116f8`) and the squad attack setting `+0x64` is not 2, the squad attacks the attacker (`+0x34`, 0x5056d0) and queues a guard item (type 5, 0x50a5a0) to come back. Otherwise, with the guard radius = 45 m + 5 m × members, when the squad (`+0xa0`) is farther than the radius or closer than 20 m (400 = 20², `0x61334c`), it moves (*Squad::MoveTo* 0x504df0) to a random point at radius × 0.5 (`0x611380`) from the entity, sets `+0x1c0` to 20.0, and queues a guard item; else it idles (0x506e50). With the entity dead, it guards another member of the entity's squad (squad id `+0x3e`, 0x4ee960), or goes back to state 0 when there is none.
* *Squad::MoveTo* (**0x504df0**, thiscall: squad, point pointer (x, height, y), byte clear queue, facing x, facing y, flag; `ret 0x14`; first bytes `mov eax, fs:[0]`) has 11 callers.
* Mission scripts (*ScriptEngine*) around 0x500000–0x502500 and 0x515000: triggers and actions. The action parser 0x519100 and performer 0x51a110 are partly read (see [dropships.md](dropships.md#script-dropships)).

Seen in game: two computer squads repeated their move order in every frame (MISSION3).
