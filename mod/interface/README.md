# interface

The interface area changes what the player sees and clicks outside the 3D scene: the camera controls, the menus and options pages, and the in-game interface.

## Folders and files

| Path | Content |
|---|---|
| `camera/group_focus.cpp` | the camera follows a group after a double press of its group key; the `camera_zoom_range` zoom limits |
| `camera/middle_rotate.cpp` | camera turns with the middle mouse button |
| `menu/mod_options.cpp` | the "second drop" tab of the game options, built from the settings table; mod sliders on the General options page; the options load and save hooks |
| `menu/resolution.cpp` | modern and borderless screen sizes in the video menu |
| `menu/title_screen.cpp` | the logo and the version line of the title screen |
| `ui/force_fire_ring.cpp` | weapon range rings while the force-fire key is held |
| `ui/ground_click.cpp` | deselects every squad after a left click on empty ground |
| `ui/ingame_layout.cpp` | repositions the in-game interface after a scale change |
| `ui/screenshot.cpp` | saves a screenshot when F12 is pressed |
| `ui/ui_scale.cpp` | the interface scale and the menu scale |

## Public header

`interface.h` declares the install and stop functions of each feature, and the functions that other areas call: `fire::drawRings`, `shot::noteFrame`, `ui::noteFrame`, `middle_rotate::noteFrame`, and the `options::` functions, such as `options::registerSlider`.

## Allowed includes

`base`, `game`, `core`, `pathfinding` (`mod/dependencies.txt`).

## Namespaces

| Namespace | File |
|---|---|
| `focus::` | `camera/group_focus.cpp` |
| `middle_rotate::` | `camera/middle_rotate.cpp` |
| `options::` | `menu/mod_options.cpp` |
| `res::` | `menu/resolution.cpp` |
| `title::` | `menu/title_screen.cpp` |
| `fire::` | `ui/force_fire_ring.cpp` |
| `click::` | `ui/ground_click.cpp` |
| `layout::` | `ui/ingame_layout.cpp` |
| `shot::` | `ui/screenshot.cpp` |
| `ui::` | `ui/ui_scale.cpp` |

## Set-up and teardown

`start_core` (`mod/main/core.cpp`) calls the `installHook` and `installHooks` functions of the features that hook the game. The loader removes these hooks before a core unload. Before a core unload, `res::stop` sets the video menu back to a game screen size, and `ui::stop` restores the game screen size and removes the device hooks. `options::start` runs before `settings::load` reads the settings file, and `focus::noteMapLoaded` ends the group focus follow at each map load.

## Threads

The area starts no threads.

## Owner

Zelkin1 (GitHub)
