# Procedural trees

The mod fills each map with trees that it places from the map geography. The placement code is in `mod/gameplay/procedural_trees.c`, and the draw code is in `mod/graphics/trees/procedural_tree_draw.c`. The trees use the textures and shapes of the texture-only tree models of the base game. They do not block units or shots, and the terrain grid does not change. The procedural trees appear only while the `remove_map_trees` setting is on: that setting clears the hand-placed trees, and the procedural trees replace them.

## Tree models

The base game has five texture-only tree models: `D_tree_02`, `D_tree_03`, `D_tree_14`, `D_tree_15` and `D_bush_01`. Each model has one part and one texture. `D_tree_02` is a dead branch; `D_tree_03`, `D_tree_14` and `D_tree_15` are bare trees; and `D_bush_01` is an autumn bush. `W_tree_03` is also texture-only, but its texture shows reeds, and the mod does not use it.

The model mix follows the map. While `tree_removal.c` removes the map trees, it counts the props of the five models. The procedural trees then use the five models in the same proportions. A map that places none of them gets `D_tree_03`, `D_tree_14` and `D_tree_15` in equal shares. This applies to all temperate and winter maps, because they use only 3D tree models. TODO: confirm which texture-only models suit the temperate maps.

Each model is two crossed vertical quads with one texture, drawn from both sides. The model files give these sizes, in meters:

| Model | Half width | Height | Texture |
|---|---|---|---|
| `D_tree_02` | 21 | 15 | 64 x 32 |
| `D_tree_03` | 3.12 | 12 | 64 x 128 |
| `D_tree_14` | 3.72 | 18.03 | 64 x 128 |
| `D_tree_15` | 2.79 | 10.32 | 64 x 128 |
| `D_bush_01` | 6 | 10 | 128 x 128 |

The mod draws at most five textures, one per model.

## Suitable ground

At each map load, the mod computes a tree share from 0 to 1 for each planting cell. The grass code (`mod/graphics/grass/grass_ground.c`) reads all the inputs:

| Input | Function | Rule |
|---|---|---|
| Ground cover | `grass_find_lit_ground_density` | Grassy tile textures give 1, and sand, rock and roads give 0. |
| Slope | `grass_find_ground_height` | Full up to a slope of 0.3, none above 0.7. |
| Blocked cells | `grass_is_blocked_ground` | Inside the playfield, no tree on a blocked cell. Outside the playfield, the grid blocks all ground, and the planting ignores the grid there. |
| Height | `grass_find_ground_height`, `grass_find_highest_ground` | In the highest 25 m of the map, the share falls to one half. |

The mod also keeps a clear disc around each prop with collision, such as a building or a wall. The disc radius is the prop radius plus 15 m.

The mod keeps no clear areas around the drop zones and the mission entities. TODO: confirm whether 25 m clear areas around them are needed.

## Woods and plains

A low-frequency noise multiplies the tree share. It gives woods where the noise is high and empty plains where it is low, with a narrow edge between them. The noise is a value noise with two lattices of 300 m and 150 m, with the weights 2/3 and 1/3. The woods share rises from 0 at a noise of 0.56 to 1 at 0.62. In a noise simulation with these values, about 31% of the ground is full woods and 60% is empty plains.

## Placement

1. The planting area is the playfield, grown by 600 m on each side and clamped to the map. The trees outside the playfield get the same density as inside.
2. The mod divides the area into cells of 6 m. Each cell gets one random point and its tree share.
3. The mod multiplies all the shares by one factor, the share scale. At the density of 100%, the share scale is 0.2, and it changes in proportion to the density. The tree count therefore grows with the planting area and the grassy ground.
4. The mod keeps each point with the probability of its scaled share. It rejects a point that is closer than 4 m to a tree in a neighbor cell.
5. While `procedural_tree_clumps` is on, each kept point starts a clump, and the probability is divided by the mean clump size of 6 trees. A clump has 4 to 8 trees of one model, within 5 m of the point and at least 1.5 m apart. The mod skips a clump tree when its own point or its planting cell has a tree share of 0, such as on roads, on the plains, and in the discs around props.
6. While `procedural_tree_clumps` is off, each kept point gets one tree with a random model from the map mix.
7. No tree foot stands within 4 m of a road. The mod tests the foot and 8 points around it against the road blocks of the tile textures (`grass_ground.c`, `mark_road_blocks`), with a road share above 0.5.
8. Each tree gets a random rotation and a random size factor from -1 to 1.

A seed made from the mission path drives all the random numbers. Each load of a map then places the same trees. The clump and road values are first guesses. TODO: confirm the look.

## Placement hook

The mod hooks `CL_Session::SetupWorld` (0x4a1640). After the original function, the hook clears the tree list of the last map, plants the trees, and sorts the list for the draw. `CL_Session::CreateProps` (0x4a1b30) runs too early for the trees: the game reads the `.ENV` file with the playfield square after it (see [game/drawing.md](game/drawing.md), "Client set-up").

The game never sees the trees: they are not props, and the server gets no collision objects. After a reload of `gcsd_core.dll`, the list is empty until the next map load.

## Draw

The lit model hook (`grass.c`) calls the draw after the detailed trees and before the game draws the static models. The draw uses the grass draw (`grass_draw_vertices`), one call per model texture:

1. The list holds up to 200,000 trees, sorted by blocks of 64 m and by model. The draw tests the box of each block against the view, and leaves out the blocks beyond the end of the fog table. TODO: confirm that the last fog table entry is full fog.
2. Each tree is drawn at the model size times `procedural_tree_width` across and `procedural_tree_height` up, both times 1 plus the size factor times `procedural_tree_size_variety`.
3. The vertex color is the map ambient light plus half the sun light, times `procedural_tree_brightness`. TODO: confirm how the game lights its texture-only props.
4. `procedural_tree_grass_color` blends the tree color toward the grass color under the tree, as `tree_leaf_grass_color` does for the detailed trees. At 100%, the mean texture color matches the grass tuft color. The mean texture colors were measured offline from the texture pixels with an alpha of at least 0x60.
5. Each tree takes the fog of war light of the static props at its foot, and the distance fog at its middle height.
6. The card tops lean along the grass wind, like the grass tuft tops: a steady lean of 0.02 tree heights, plus 0.2 tree heights times the grass gust strength at the tree foot, both times `procedural_tree_wind`. The gusts come from the grass wind (`grass_wind.c`), picked once per shown block. These leans are first guesses. TODO: confirm the look.
   The downwash of a landing or departing dropship also pushes the card tops away from the ship, up to 120 m from it. At 100% `dropship_downwash`, the card tops under one ship move by 1.6 tree heights before the limit below, and the push fades to 0 at 120 m. The lean is at most 1 tree height. `procedural_tree_wind` does not scale this push.
7. A frame draws at most 30,000 trees from at most 2048 blocks. The log shows a line when a frame reaches a limit.

## Settings

| Setting | Type | Default | Takes effect |
|---|---|---|---|
| `procedural_trees` | on/off, only while `remove_map_trees` is on | off | at the next map load |
| `procedural_tree_density` | 10% to 300% | 100% | at the next map load |
| `procedural_tree_clumps` | on/off | on | at the next map load |
| `procedural_tree_width` | 50% to 400% | 200% | at Accept |
| `procedural_tree_height` | 50% to 400% | 300% | at Accept |
| `procedural_tree_size_variety` | 0% to 50% | 25% | at Accept |
| `procedural_tree_grass_color` | 0% to 100% | 50% | at Accept |
| `procedural_tree_brightness` | 50% to 200% | 100% | at Accept |
| `procedural_tree_wind` | 0% to 200% | 100% | at Accept |

With clumps off, a width and height of 100%, a size variety of 0%, a grass color of 0%, and a wind of 0%, the trees look like the texture-only props of the base game, except for the light.

On W_MISSION6, a share scale of 0.02 gives 3939 trees over the whole map. The density of 100% gives 10 times that share scale, about 39,000 trees on W_MISSION6.

## Measurements

1. In the game, the log gives the tree count of each map, with the time that the planting took. On W_MISSION6, 3939 trees took 121 ms.
2. With the `profiler` setting on, the log line "procedural trees build and draw" gives the draw time. TODO: confirm the draw time on MISSION7, MISSION10 and W_MISSION6 at 10%, 100% and 300% density.
3. TODO: confirm the map load time with and without the trees.

## Decisions

The design follows these choices:

- Trees also stand outside the playfield, at the same density as inside.
- Each map uses the model set of its climate. The mod applies this choice through the texture-only models that the map places, as "Tree models" describes.
- The pattern is woods with sharp edges and empty plains between them, at a medium density, with tight clumps.
- No tree stands on a road.
- The trees bend with the grass gusts and away from landing and departing dropships, and have their own brightness setting.
- The procedural trees appear only while `remove_map_trees` is on.
- The trees are twice as wide and three times as tall as the models, with some size variety, and they stand in clumps.
- The tree color follows the ground under the tree, as the grass color does.
- The mod draws the trees itself. Game props cannot take a size or a color per tree, and more than 8192 static models would turn off the fog of war dimming (`fog_of_war.c`).
- Blocking trees are out of scope for now. A later step can stamp grid cells under the dense woods.
