# interface

The interface area changes what the player sees and clicks outside the 3D scene: the camera controls, the menus and options pages, and the in-game interface.

## Folders and files

| Path | Content |
|---|---|
| `camera/group_focus.c` | the camera follows a group after a double press of its group key; the `camera_zoom_range` zoom limits |
| `camera/middle_rotate.c` | camera turns with the middle mouse button |
| `menu/mod_options.c` | the "second drop" tab of the game options, built from the settings table |
| `menu/options_page.c` | mod sliders on the General options page, and the options load and save hooks |
| `menu/resolution.c` | modern and borderless screen sizes in the video menu |
| `menu/title_screen.c` | the logo and the version line of the title screen |
| `ui/force_fire_ring.c` | weapon range rings while the force-fire key is held |
| `ui/ground_click.c` | deselects every squad after a left click on empty ground |
| `ui/ingame_layout.c` | repositions the in-game interface after a scale change |
| `ui/screenshot.c` | saves a screenshot when F12 is pressed |
| `ui/ui_scale.c` | the interface scale and the menu scale |

## Public header

`interface.h` declares the install and stop functions of each feature, and the functions that other areas call: `force_fire_draw_rings`, `screenshot_note_frame`, `ui_scale_note_frame`, `options_page_register_slider`, and the `mod_options_*` functions.

## Allowed includes

`base`, `game`, `core`, `pathfinding` (`mod/dependencies.txt`).

## Name prefixes

| Prefix | File |
|---|---|
| `group_focus_` | `camera/group_focus.c` |
| `middle_rotate_` | `camera/middle_rotate.c` |
| `mod_options_` | `menu/mod_options.c` |
| `options_page_` | `menu/options_page.c` |
| `resolution_` | `menu/resolution.c` |
| `title_screen_` | `menu/title_screen.c` |
| `force_fire_` | `ui/force_fire_ring.c` |
| `ground_click_` | `ui/ground_click.c` |
| `ingame_layout_` | `ui/ingame_layout.c` |
| `screenshot_` | `ui/screenshot.c` |
| `ui_scale_` | `ui/ui_scale.c` |

## Set-up and teardown

`start_core` (`mod/main/core.c`) calls the `*_install_hook` and `*_install_hooks` functions of the features that hook the game. The loader removes these hooks before a core unload. Before a core unload, `resolution_stop` sets the video menu back to a game screen size, and `ui_scale_stop` restores the game screen size and removes the device hooks. `mod_options_start` runs before the settings file is read, and `group_focus_reset` runs at each map load.

## Threads

The area starts no threads.

## Owner

Zelkin1 (GitHub)
