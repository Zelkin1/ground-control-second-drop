# Items for your review

This file lists the changes and the open choices that need your decision. Each item names the file and the choice.

## Rule files

- These rule changes are only local, not pushed to claude-config: the naming skill, `code-style.md` (the return rule exception for math helpers, the loop bound rule, and the rule of no blank line after a `}` on its own line), `cpp-style.md` (the `std::byte` exception), `templates/.clang-format`, the header sections of the `code-comments` skill ("Structure diagrams"), and the CLAUDE.md line that gives a `STRUCTURE.md` to a folder of headers that define functions. A push needs your approval.

## Possible bugs found by the dropship reviews

Each fix would change behavior, and each depends on a game fact that is not confirmed. They stay as they are until you choose.

- dropship_guard.cpp, range key: the mod moves the game range key from R to T while the retreat key is on, and moves it back only from the normal mode input hook. After a core reload during a mission, or if the game saves its key bindings while the key is on T, the key stays on T. A fix would move it back at mission end and at core unload.
- dropship_guard.cpp, guard click: `hookOrderBuilder` replaces all 32 bits of the entity id argument with the 16-bit cursor entity id, so that any upper bits from the game are cleared. A fix would keep the upper bits, unless they are always 0.
- dropship_heal.cpp, heal rounds: a server update with the same game clock as the round start runs another heal round. If the server updates twice with a stopped clock, units heal twice. A fix would allow a repeated clock only within one frame.
- dropship_heal.cpp, dead members: `healMember` does not test whether a member is alive, so that a dead member still in the squad member list would get hit points back.
- dropship_heal.cpp and dropship_reinforce.cpp, squad records: the damage records and member waits identify a squad by its address. A new squad created at the same address in the same slot within 2 s would take over the old sums. A fix would store the squad id.
- dropship_reinforce.cpp, returning armed member: the next fire time of a returning member raises the summed fire times, which counts as a shot and delays the next member by up to 3 s. A fix would store the new sums after a member comes back.
- dropship_reinforce.cpp, pending member lists: only the local client hook removes the entry of a reinforced squad. In multiplayer, the entries of remote players' squads stay, and after 32 of them, local squads lose the restore of their charges and selection. A fix would note only the squads of the local client, or clear the list per session.

## Possible bugs found by the graphics reviews

Each fix would change behavior, and each depends on a game fact that is not confirmed.

- terrain_renderer.cpp, tiles without a texture: the tile draw hook records each visible tile, so that the game does not draw it. When the tile byte selects a name past the texture count of the terrain, or a null texture, `drawCollectedTiles` skips the tile, and the tile is drawn by neither. If the game draws such tiles without a texture, a fix would draw them so, or send them to the game's tile draw.
