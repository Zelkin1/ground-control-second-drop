# gameplay

The gameplay area changes the rules of a mission: the dropship call (with reinforcement, healing, and a guard order), run-over kills, backward moves, the APC exit side, squad boarding, the route search budget, the hit slowdown setting, the removal of the map trees, and the procedural trees that replace them.

## Folders and files

| Path | Content |
|---|---|
| `dropship/dropship_call.c` | the player side of the dropship call: the call button, the landing point checks, and the pathfinding map cells that it blocks under the dropship |
| `dropship/dropship_server.c` | the server side of a called dropship: it stays on the ground, gets hit points, and is removed once destroyed |
| `dropship/dropship_visual.c` | the client side: the dropship visual lands and stays; the downwash of landing and departing ships for the grass and trees |
| `dropship/dropship_reinforce.c` | reinforcement of player squads near a called dropship |
| `dropship/dropship_heal.c` | healing near a called dropship |
| `dropship/dropship_guard.c` | the guard order on a called dropship |
| `dropship/dropship_faction.c` | the Order dropship model for script drops that name the wrong force |
| `crush.c` | a moving vehicle kills the enemy infantry that it touches (`crush`) |
| `reverse_order.c` | backward moves |
| `apc_exit.c` | infantry leaves an APC toward the move or attack target |
| `squad_boarding.c` | the whole squad boards an APC (`squadboarding`) |
| `search_budget.c` | the node budget of the game's squad route search |
| `hit_slowdown.c` | units that take damage keep their speed (`disablehitslow`) |
| `tree_removal.c` | the map trees, and the pathfinding map cells that they block, removed at map load (`remove_map_trees`) |
| `procedural_trees.c` | trees placed from the map ground in woods with empty plains between them, alone or in clumps, off the roads, while the map trees are removed (`procedural_trees`, `procedural_tree_density`, `procedural_tree_clumps`); `mod/graphics/trees/procedural_tree_draw.c` draws them |

## Public header

`gameplay.h` declares each feature's install functions and the dropship functions that `mod/main/core.c` calls. `dropship/dropship.h` is internal to the dropship files.

## Allowed includes

`base`, `game`, `core`, `pathfinding`, `graphics`, `interface` (`mod/dependencies.txt`).

## Name prefixes

| Prefix | Path |
|---|---|
| `dropship_` | `dropship/` |
| `crush_` | `crush.c` |
| `reverse_order_` | `reverse_order.c` |
| `apc_exit_` | `apc_exit.c` |
| `squad_boarding_` | `squad_boarding.c` |
| `search_budget_` | `search_budget.c` |
| `hit_slowdown_` | `hit_slowdown.c` |
| `tree_removal_` | `tree_removal.c` |
| `procedural_trees_` | `procedural_trees.c` |

## Set-up and teardown

`start_core` calls each `*_install*` function, and the loader removes the hooks. At each map load, `dropship_reset_calls` clears the called dropships. Before a core unload, `dropship_keep_blocked_discs` keeps the map discs under called dropships, and after the next map load `dropship_restore_blocked_discs` puts them back.

## Threads

The area starts no threads.

## Owner

Zelkin1 (GitHub)
