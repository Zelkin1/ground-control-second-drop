# gameplay

The gameplay area changes the rules of a mission: the dropship call (with reinforcement, healing, and a guard order), run-over kills, backward moves, the APC exit side, squad boarding, the route search budget, and the hit slowdown setting.

## Folders and files

| Path | Content |
|---|---|
| `dropship/dropship_call.cpp` | the player side of the dropship call: the call button, the landing point checks, and the pathfinding map cells that it blocks under the dropship |
| `dropship/dropship_server.cpp` | the server side of a called dropship: the ship does not take off, has hit points, and is removed once destroyed |
| `dropship/dropship_visual.cpp` | the client side: the dropship visual lands and stays, and landing and departing ships send their downwash to the grass |
| `dropship/dropship_reinforce.cpp` | reinforcement of player squads near a called dropship |
| `dropship/dropship_heal.cpp` | healing near a called dropship |
| `dropship/dropship_guard.cpp` | the guard order on a called dropship |
| `dropship/dropship_faction.cpp` | the Order dropship model for script drops that name the wrong force |
| `crush.cpp` | a moving vehicle kills the enemy infantry that it touches (`crush`) |
| `reverse_order.cpp` | backward moves |
| `apc_exit.cpp` | infantry leaves an APC toward the move or attack target |
| `squad_boarding.cpp` | the whole squad boards an APC (`squadboarding`, `boardingactivetest`) |
| `search_budget.cpp` | the node budget of the game's squad route search |
| `hit_slowdown.cpp` | units that take damage keep their speed (`disablehitslow`) |

## Public header

`gameplay.h` declares each feature's install functions and the dropship functions that `mod/main/core.cpp` calls. `dropship/dropship.h` is internal to the dropship files.

## Allowed includes

`base`, `game`, `core`, `pathfinding`, `graphics`, `interface` (`mod/dependencies.txt`).

## Namespaces

| Namespace | Path |
|---|---|
| `drop::` | `dropship/` |
| `crush::` | `crush.cpp` |
| `reverse_order::` | `reverse_order.cpp` |
| `apc::` | `apc_exit.cpp` |
| `boarding::` | `squad_boarding.cpp` |
| `budget::` | `search_budget.cpp` |
| `slow::` | `hit_slowdown.cpp` |

## Set-up and teardown

`start_core` calls each `install*` function, and the loader removes the hooks. At each map load, `drop::noteMapLoaded` zeroes the count of calls used in the mission. Before a core unload, `drop::storeBlockedDiscs` keeps the map discs under called dropships, and after the next map load `drop::restoreBlockedDiscs` puts them back.

## Threads

The area starts no threads.

## Owner

Zelkin1 (GitHub)
