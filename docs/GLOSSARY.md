# Glossary

This file defines the project terms. Code, comments, and docs use each term with this meaning only. To name a new concept, add it here in the same change.

## Mod structure

| Term | Meaning |
|---|---|
| loader | `wsock32.dll`, the proxy DLL that the game loads. It installs the hooks and loads the core. |
| core | `gcsd_core.dll`, the DLL with all features. The loader can replace it while the game runs. |
| hook | A jump written over the start of a game function. It sends the call to a mod function. |
| stolen bytes | The first instructions of a hooked game function. The mod copies them into the hook's trampoline. |
| trampoline | Code that runs the stolen bytes and then jumps back into the game function. It lets the mod call the original function. |
| code patch | A few bytes of game code changed in place, without a hook. |
| setting | One row of the settings table (`mod/main/settings.c`). It holds the name, default, limits, and options-tab control for one value in `gcsd_settings.ini`. |
| switch | An on/off setting of the pathfinding code. The simulator takes it as a command-line option. |
| apply time | When a changed setting takes effect: at Accept on the options tab, or at the next mission start. |
| frame | One update of the game. The game moves its units once per frame. |
| tick | One step of the pathfinding code, the length of one game frame. Times are given as tick counts. |

## Map and units

| Term | Meaning |
|---|---|
| grid; cell | The map of 6.25 m cells that the path search uses. |
| map cell | One heightmap and lightmap entry. Neighboring map cells are 12.5 m apart. |
| blocking terrain | Cells that a unit cannot cross: cliffs, rocks, trees, mountains, and buildings. |
| free terrain | Ground that a unit can cross. |
| terrain class | A number in the unit type data that selects which cells block units of that type. |
| passage | Free ground between blocking terrain. |
| clearance | The distance from a point to the nearest blocking terrain. |
| unit type; top speed; turn rate; body | The game data for one kind of unit. |
| squad; member | A group of units that take orders together; one unit in the group. |
| front unit | The member closest to the destination when the order is given. |
| top speed of the squad | The top speed of its slowest member. |

## Routes and formations

| Term | Meaning |
|---|---|
| base game path search | The game's path search. A forward search starts at the squad, and a backward search starts at the destination. |
| corner gap | The gap that the base game path search keeps at corners: twice the unit radius. |
| route | A squad's path from the base game path search, after the mod smooths it. |
| route corner | A route point before smoothing. |
| control point | A curved-route point that the smoothing moves. |
| curve position | A position along the curved route, every 4 m. |
| displacement | A sideways move of control points away from blocking terrain. |
| bend; widening | A turn in the route; the smoothing step that spreads a tight bend over more control points. |
| iteration | One repetition of a repeated process. |
| anchor | The point that moves along the route at the squad's speed. The formation is built around it. |
| slot; slot position | One member's position in the formation; its offset from the anchor. |
| permutation | The assignment of members to slots. |
| square formation | Members side by side, each on its own lane. |
| column formation | Members one behind the other on the route. |
| lane | The path of one slot beside the route. |
| lane cross-section | The lane values at one route distance, every 2 m. |
| lane clamp | The limit that keeps a lane off blocking terrain. |
| side room | How far the lanes can shift sideways. |
| shift; fade | A sideways move of all of a squad's lanes over a route section; its gradual start and end. |
| final parking position | The position where a member stops at the destination. |
| parked squad | A squad that stands at its destination. |
| re-route | A new route search that takes a squad around a parked squad. |
| route smoothing set-up | The work done when an order is given: building the curved route and the lanes. |
| order tick; moving tick | A tick with a route search or set-up; a tick where squads only drive. |
| base game avoidance | The game's unit avoidance (`AvoidUnits`). |
| ORCA avoidance | Optimal reciprocal collision avoidance: it gives each member a velocity that keeps the member apart from the others. |
| avoidance onset | The start of a velocity change by the ORCA avoidance. |
| detour | A short path from a stuck member to a point ahead on its lane. A small path search finds it. |
| turn on the spot | A member turns without driving. |

## Coordination between squads

| Term | Meaning |
|---|---|
| coordination | The prediction of the other moving squads. The mod uses it to make a squad re-route, wait, or pass. The simulator mode is `--avoid coord`. |
| motion prediction | The predicted area of a formation over time: a capsule that moves along the formation's route. |
| capsule | A segment with a radius: the area within that radius of the segment. |
| polyline | A route stored as points, each with its route distance. |
| crossing; crossing zone; speed cap | A place where two routes cross; the area around it; the speed limit of the squad that gives way there. |
| head-on | Two squads that drive toward each other. |
| needed gap; missing gap | The gap that two passing squads need; the part of it that their routes do not leave. |
| turnout | Free space beside the route, where a squad gives way and waits until the way is clear. |
| pass; trial search | A faster squad drives past a slower one; the route search that tests a pass route. |
| stamp | Blocking cells that the mod writes into the grid for one route search, then removes. |
| squad roles | The names of two squads that interact: passing and passed squad; yielding and passing squad; first and second squad; rerouting and avoided squad; rerouting and parked squad; probed and nearby squad. |

## Graphics

| Term | Meaning |
|---|---|
| tuft | One grass plant drawn by the mod. |
| gust | A moving area of stronger wind on the grass and trees. |
| trample | Grass that vehicles bend down as they drive over it. |
| explored level; seen level | For each map cell, how far the player's units have explored it, and how far they see it now. |
| light step | One of the fog-of-war light levels for models. |
| tile | A 4 x 4 block of map cells that the terrain renderer draws with one texture. |

## Simulator

| Term | Meaning |
|---|---|
| original game mode; form mode; coord mode | The `--avoid original`, `form`, and `coord` modes: base game movement, formation following, and formation following with coordination. |
| scenario | A test setup: a map, squads, and orders. |
| seed | The number that sets the random start positions of a run. |
| run | One simulation of a scenario in one mode with one seed. |
| trace; replay | The file that a run writes with `--trace`; the page that shows it. |
