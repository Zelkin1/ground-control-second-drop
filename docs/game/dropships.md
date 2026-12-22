# Dropships

This file covers the dropships: the taskbar buttons and the drop mode, the drop order on the server, the server dropship object, the client dropship visual, the dropships of mission scripts and the dropship building. The creation of the squads of a dropship is in [sessions.md](sessions.md#creating-entities-and-squads). See [README.md](README.md) for the conventions.

A drop order names a dropship of the player and a drop zone of the mission. The server checks the zone, finds a landing spot, and creates a special object that the clients show as the landing dropship. The squads of the ship appear on the ground 10 s later. The dropship that the player sees is only a client visual: it has no entity and no collision.

## Buttons and the drop mode

* `IngameInterface::AddDropship` (**0x4ac330**; its only direct caller is 0x4ac1c0) adds one taskbar button per dropship: pointers at interface `+0x8c4`, count byte `+0x8d0` (the log reports too many dropships above 4). Button fields: `+0x20` pressed (*inferred*), `+0x21` enabled (the enable setter(button, flag) (0x4cc950) writes it and clears `+0x20`; the widget update (0x4cc8c0) and draw (0x4cc8e0) skip a widget at 0), `+0x24` active (set at the click, cleared for every button when the drop mode ends), `+0x74` dropship name, `+0x78` squad panel widget, `+0x7c` list of squad icons, `+0x8c` byte copied into the order, `+0x8d` flag set by a message handler (0x4ae110) that turns the order type from 0x11 into 0x12 (meaning *unknown*).
* The button update (**0x4ce7b0**, vtable 0x612380, slot 5) runs the base widget update (which records the clicks), shows the widget `+0x78` while the cursor is on the button or `+0x24` is set, and then recomputes `+0x8c` as a bit mask: one bit for each entry of `+0x7c` whose byte `+0x59` is −1 (0x4de910). **At 0 it hides the button** (`+0x21` = 0), in every frame. The mask is likely the squads that the dropship still carries (*inferred*).
* The button draw (0x4ce8a0) draws the squad icons `+0x7c` only while the panel widget `+0x78` is shown. The buttons start with `+0x24` = 0 (0x4ca6e0), so no state carries over between missions. The draw 0x4b21e0 reads `+0x21` after the widget update.
* Server messages switch the buttons: one handler (0x4ae110, by name; sets `+0x8d`), a second handler (0x4ae210, by name; enables the button again), `IngameInterface::ParseEnableDrop` (0x4ae790, by index, with a flag).
* A click on a dropship button in the normal mode (handler 0x4d0f70) stores the button at interface `+0x8d4`, sets its `+0x24` and switches to the drop mode (return value 3). The drop mode object has the vtable (0x612468; constructor 0x4d1f30); it draws the prompt `IGS_DROPZONE` (0x4d20e0). **The constructor confines the cursor to the minimap** (0x4c2c00 with the minimap rectangle) and moves it to the minimap center (0x4c2aa0); the destructor (0x4d2030) gives back the whole screen and clears `+0x24` of every button.
* The drop mode click handler (**0x4d2330**, vtable slot 4) reads the interface event list `+0x9e8`. On a release of the select or order button over a drop zone marker of the minimap (interface `+0x8e0`; markers in its list `+0xa8`, zone name at marker `+0x24`; test 0x4c9eb0), a game function (0x4b8ad0, thiscall: interface, order; `ret 4`) fills the order: type 0x11 or 0x12, dropship name at `+0x3c`, zone name at `+0x40`, byte `+0x47`. It also disables the button. The mode then ends (return value 2). A click elsewhere keeps the mode (7).
* Hotkeys drop dropship i at the first zone of the minimap list (0x4d04d0 → 0x4b8b30). `IngameInterface::UpdateAutodrop` (0x4b8920) does the same after a delay while the interface state `+0x10cb0` is 1.
* The interface modes, the widget events, the cursor shapes, the minimap, the order markers and the announcements are in [interface.md](interface.md).
* Seen in game: a button that is shown before the widget update stays hidden, because the button update hides it again in the same frame. In the drop mode, the event list held [unknown widget, minimap] and the cursor point was (−1, −1), because the cursor stays on the minimap.

## Drop order on the server

* `SV_Session::ParseDropship` (**0x4f4e50**, thiscall: session, client, message, flag) reads the dropship name, a flag byte and the zone name. It finds the dropship record of the client (0x4f6410, by name) and refuses a dropship that is already on its way (0x500360 on the special object container `0x893618`). It finds the zone by name in the session list `+0x3b8` (zone: name `+0`, position x `+8`, y `+0xc`, direction `+0x10`, flag `+5` keeps the zone after use).
* The landing spot search (**0x50cca0**, float *position, written back; returns a bool) tests a collision object (constructor **0x4efb60**, thiscall: x, height, y, radius `+0xc`, two sizes `+0x10` and `+0x14`, three flags, a one-byte value object built in place by 0x4e6810; `ret 0x28`; here radius 60 and sizes 20, 20) against the drop objects already placed (0x4fecf0 on the grid `0x8936f0`). When the zone center is taken, it tries rings of radius 15 m, 30 m … up to 250 m, in steps of 54° below 80 m and 18° above. A candidate also needs both diagonals of a 100 m square free of blocking cells (0x4e8400 on the path finder `0x6eb470`) and a path test with a budget of 500 (0x4e8760; what it checks is *unknown*; it compares a value with 10). The collision query passes the mask 9 (meaning TODO: confirm). With no spot, the server answers 0x5d, else 0x5c.
* On success, the server allocates the dropship special object (0x34 bytes, constructor **0x50c970**, vtable 0x6133e0) and adds it to the container (0x500050: it gives the next id and sends the object to the clients). It marks the zone used (0x4fe570), removes a single-use zone (`Script_RemoveDropzone` 0x4f1a10), and marks the dropship record (`+0x14` = 1). `Script_AddDropzone` (0x4f1890) adds a zone and sends it to the clients of its team.

## Server dropship

| Offset | Meaning |
|---|---|
| `+0x04` | special object id, 16-bit |
| `+0x0c` | id of the owner client (client `+0x40`); `ParseDropship` passes it as the constructor's team argument, and the update passes it to `CreateClientSquads` and `ReinforceClientSquads`, which look the client up by it (0x4f6e20). In a single player mission (W_MISSION8), the player's dropships held 0 there, and the player team was 1 |
| `+0x10` | dropship name, a game string |
| `+0x15` | flag: refill the squads (`ReinforceClientSquads`) instead of creating them |
| `+0x18` | position x, height, y (height from 0x4e5e60) |
| `+0x24` | direction |
| `+0x28` | timer, 10 s at the start |
| `+0x2c` | collision object |
| `+0x30` | faction: 0 Crayven, 1 Order, 2 Phoenix |

* Constructor (**0x50c970**, thiscall: dropship, position pointer, direction, faction, owner client id, name string pointer, flag, flag; first bytes `push -1; push 0x600499`). An id below 0 (one byte; script dropships pass −1) builds no collision object. The meaning of the two flags: TODO: confirm.
* The update (**0x50cb70**) counts the timer down by the time step (`[0x6a8094]+0x1a0`); at 0 it calls `SV_Session::CreateClientSquads` (0x4f1f20) (or `SV_Session::ReinforceClientSquads` (0x4f2750) when `+0x15` is set) and returns 0, which removes the object. `CreateClientSquads` (0x4f1f20) lays out the squads of the dropship around the landing point. Without squads, it logs an error and stops when the session type `[session+0x24]+8` is not 2.
* Removal: the container update (0x4fffa0) runs slot 1 of each object; for an object that returns 0, a session function (0x4f0570) runs the object's slot 4 for each client whose state `+0x60` is at least 4, and then the container deletes the object (slot 0). The dropship vtable (0x6133e0) has the destructor (0x50cab0), the update (0x50cb70), a function (0x50cc60) in slot 2, and `ret 4` (0x435050) in slot 4, so **the clients hear nothing when the server dropship goes**, and the visual dropship lives on its own clock. The destructor body (0x50cad0) takes the collision object `+0x2c` off the grid of drop objects (0x4fec80) and frees it. The client removes a special object by id in `CL_SpecialObjectContainer::Destroy` (0x4bac10, slot 3 with the message, then the destructor).
* Slot 2 (0x50cc60) sends the object to the clients; among other fields it writes the faction byte.
* `SV_Session::ReinforceClientSquads` (0x4f2750) refills only squads with no living member. Where the loss count (0x509b30) shows in the game: TODO: confirm.

## Client dropship visual

* `CL_SpecialObjectContainer::Create` (0x4ba910) makes type 2 objects with a game function (0x4da030; 0x50 bytes, vtables 0x612904 and 0x6128ec at `+0xc`). Read (0x4da180): faction byte (0 Crayven, 1 Order, 2 Phoenix; models `Entmodels\*_Combatdropper.mdl` and their shadows), position `+0x18`, direction from the angle. Destructor 0x4da0e0.
* Update (**0x4da510**, vtable slot 1): the time `+0x24` grows by the frame time. Until 6.5 s (float 0x6128e4) the ship descends from 400 m away (0x6128e0); then it stands on the ground for 5.5 s (0x6128e8) with the animation `WALK`; from 12 s it takes off with `FIRE`. The update returns 0, and the container removes the object, once the time passes 16.25 s (6.5 × 2.5).
* Descent: with `t` the visual time up to 6.5 s, the ship position `+0x3c` is the landing position `+0x18` plus the direction `+0x28` times 400 − (`t` × `+0x34` − `t`² × `+0x38` × float 0x611380). The update computes it with the vector scale (0x42ba00) and the vector add (0x435ea0). The takeoff uses the same formula with `t` = 6.5 − (time − 12). On the ground, `+0x3c` is a copy of `+0x18`. Each update passes `+0x3c` to the position setter (0x43e450) of the ship model transform (model `+0x3c`). The shadow model gets the same position, with the height from a ground height function (0x4e5e60). TODO: confirm the values of `+0x34`, `+0x38`, and 0x611380.
* The ship (`+0x10`) and its shadow (`+0x14`) are models (class 0x444920, vtable 0x611744; slot 2 starts an animation by name, such as `STAND` at creation). **A model has its own animation clock**: the model update (0x4444d0) adds the game clock to the time `+8`, and at the end of an animation it starts the next one when the model data has one; otherwise the model keeps the last pose. So the time of the dropship does not hold the animation. The animations are in the parts of the ship model; see [drawing.md](drawing.md#models).

| Offset | Meaning |
|---|---|
| `+0x04` | id of its server dropship |
| `+0x0c` | sound emitter (engine sound 0x47) |
| `+0x10`, `+0x14` | ship model and shadow model |
| `+0x18` | position |
| `+0x24` | time since the visual started |
| `+0x3c` | position of the sound emitter |
| `+0x48` | float frequency factor of the engine sound |
| `+0x4c` | state; 0 while the ship descends |

* Seen in game: the state change at 6.5 s is not the visual landing; `WALK` keeps lowering the ship onto its pads for about 2 s more. With only the time of the top model held still, the ship stays half way in the air; with the time of every part held still, it keeps the landing pose.
* Seen in game: the server timer, counted down by the time step, ran about 3 s ahead of the client visual (cause TODO: confirm).

## Script dropships

* The script action `Dropship` (parser 0x519100, case 8: force name, position x and z, rotation; performer 0x51a110, case 8) turns the force name into a faction with `Types::ForceTypeForName` (0x427b90) and calls the server dropship constructor with the team −1. The client then loads the model of that faction.
* Base game data error: some actions name `CRAYVEN` for dropships that land only Order (`wc_`) units, so the game shows the Crayven model. Found in MISSION8 ("DROP BASE CLEANERS", twice), MISSION14 ("REINFORCE OUTPOST", twice), W_MISSION15 ("SE ATTACK", "ENEMY REINFORCEMENT") and the Dark Conspiracy missions M4 ("dropship wave 3", 3 times) and M9 ("YOU'RE TAKING TOO LONG DROPSHIP"). W_MISSION15_.SCT has 3 more, but the game never loads it: it loads the script named `<mission>.sct` (format string at 0x6817ec). The list comes from a scan of every `<mission>.SCT` in Missions.sdf and in the Dark Conspiracy archive DARKCONS0.sdf.

## Dropship building

* `ENTFILES/BUILDING_CC_DROPSHIP.ENT` (Data0 and DATA2): class and branch `BUILDING`, force `CRAYVEN`, `MaxUnits` 1, `DefaultTeam` 2, model `building_cc_dropship`, `Radius` 28, `Height` 18, `ProjectileProtection` 80, `Power` 2000, wreck model `building_cc_dropship_wreck`, `SlopeModifier` 3. No Order or Phoenix version exists in the base archives.
* Seen in game: an empty model name in the type made the client stop with "Failed to create entity", and the base archives hold no empty model; see [sessions.md](sessions.md#client-entities).
* Wreck models of Order buildings that exist in graphics.sdf: `building_wc_shuttle_wreck`, `building_wc_shuttle_dropzone_wreck`, `building_wc_ammo_depot_wreck`, among others. No Order or Phoenix ship wreck exists. The Dark Conspiracy type `WC_DROPSHIP_EXPLODING` uses the Crayven model `CC_DROPSHIP_EXPLODING` and the wreck `building_wc_ammo_depot_wreck`.

## Wrecks

* `CL_Session::EntityDeath` (**0x4a3ea0**, thiscall: client session; stack arguments: client entity, position pointer (x, height, y); `ret 8`; first bytes `push -1; push 0x5f7270`) handles the death of a client entity. The entity type is at client entity `+4`.
* The type holds a list of wreck model names, one per `WreckModel` line of its ENT file: head `+0x18`, iterator `+0x1c`, tail `+0x20` (*inferred*), count `+0x24`. Each node holds a game string at `+0`, and the next node at `+4`. The death picks node `rand() % count`, copies its name (0x402850), and skips the names "none" and "". A type without a name logs "Entity '%s' (%s) didn't have a wreck model".
* `CL_Session::CreateProp` (**0x4a4280**, thiscall: session, name, position pointer, angle; `ret 0xc`; first bytes `push -1; push 0x5f729b`) builds "entmodels/" + name, and gets the model with 0x42e1e0. That function first searches the loaded models by name, and loads a missing one from the archives. A model that does not exist ends the game with the fatal error "CL_Session::CreateProp(): Couldn't get EntityModel '%s'". CreateProp returns the prop, a model instance (0xa0 bytes, constructor 0x444920).
* Prop transform at `+0x3c`: a 4 x 4 layout with rows 0x10 bytes apart. The 3 x 3 rotation is at prop `+0x40`, `+0x50` and `+0x60`, and the position at prop `+0x70` (transform `+0x34`; setter 0x43e450). The angle setter (0x43e050) multiplies the rotation by a turn about the vertical axis, and stores it with 0x43e990.
* Only types whose `+0x38` byte is nonzero get their wreck prop added to the session wreck list (head `+0xb8`, tail `+0xc0`, count `+0xc4`, maximum `+0xc8` as 16 bits); when the list is full, the oldest wreck is removed. Buildings have 0 there (*inferred*), so their wrecks stay.
* Seen in game: the three Order building wrecks above showed when the dropship building died. The Order Command APC wreck `wc_apc_wreck` showed nothing, at normal size and scaled up 6 times. Its model holds debris parts and smoke effects. Why it stays invisible when created this way: TODO: confirm.
