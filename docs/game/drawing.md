# Interface layout, 2D drawing and models

This file covers how the game places and draws its 2D interface, how a frame reaches the screen, and the models, textures and 3D lines of the world view. The screen size and the renderer are in [screen.md](screen.md). See [README.md](README.md) for the conventions.

## Interface layout and 2D drawing

The game lays out its 2D interface in screen pixels and never scales it, so at a large screen size the interface keeps its pixel size. The findings below are static (read from the code, not seen at run time).

* **Menus.** Each menu page is a text file `dialogs/*.txt` in Data0.sdf (also per faction: `dialogs/crayven/`, `dialogs/order/`, `dialogs/phoenix/`). Its lines place pictures, buttons and texts at fixed pixel positions of one 640x480 layout, for example `PICTURE 63 33 Mngm_SinglePlayerGame.tga` or `BUTTON ... 48 75 Mngm_ContinueGame.tga ...`. The parsers (0x4574a0, 0x458b00) add two floats of the settings block to each position: `+0x82c` (x) and `+0x830` (y). Slot 3 of the D3DX renderer sets them to the middle of the renderer size, width/2 − 320 and height/2 − 240 (0x432351 and 0x432585), so the 640x480 layout sits in the middle of any screen. The background of the main menu is a 3D scene (`ENTMODELS/MUI_STARTMENU`).
* **In-game interface.** It is placed from the renderer width and height getters (0x4294b0: `+0x1c`; 0x430140: `+0x20`). They have about 100 call sites each, in about 60 functions, among them `IngameInterface::Init` (0x4a98b0), the cursor area (0x419330) and the picking of the camera view (0x4cfa50, 0x4d0270). So the interface parts stay at the screen edges, with fixed sizes in pixels.
* **2D items.** The interface code queues its 2D items in lists of the settings block, and slot 35 of the D3DX renderer (0x434630) draws them at the end of the frame:

  | List (count, items) | Item size | Drawn by |
  |---|---|---|
  | `+0x930`, `+0x938` (first layer) and `+0x944`, `+0x94c` (last layer) | 0x20 bytes: texture, x, y, width, height, source x, source y, color | slot 40 (0x434ab0): a quad of the size of its source, one texel per pixel |
  | `+0x958`, `+0x960` | 0x14 bytes: x0, y0, x1, y1, color | slot 41 (0x434c90): a line |
  | `+0x96c`, `+0x974` | 0xc bytes | slot 42 (0x434d20) |
  | `+0x980`, `+0x988` | 0xac bytes: 4 vertices of the format 0x2c4 at `+8`, vertex count at `+0xa8` | `IDirect3DDevice7::DrawPrimitive` in slot 35 |

  Slot 35 sets the counts of all five lists to 0 after it draws them. An item queued after slot 35 in a frame is therefore drawn in the next frame, by the next call of slot 35. Inside each list, the items are drawn in the order of the queue, so a later item covers an earlier one.

  Slot 40 hands a texture whose byte `+0x20` is set to slot 36 (0x434870) instead, which copies the image with `IDirectDrawSurface7::BltFast` to the surface that the D3DX context returns from its vtable offset 0x20. The game ends with the fatal error "Blitting Bitmap failed" when that copy fails.
* **Screen positions on the device.** The device is `IDirect3DDevice7` at renderer `+0x40`; the D3DX context is at `+0x48`. Every `DrawPrimitive` call with a vertex format of screen positions (`D3DFVF_XYZRHW`) is in the renderer (0x43338d to 0x434e19): format 0x2c4 (position and RHW, two colors, two texture coordinate sets; triangle fans) for quads, and 0x44 (position and RHW, one color) for lines and points. The game sets its viewports through the D3DX context (`CD3duContext::SetViewport`, device call at 0x409616), and the D3DX `Clear` (0x408a03) clears the rectangle of the stored viewport.
* **Lens flare test.** The test (0x433050) locks the Z buffer, clears one value at a screen point, draws a quad there and reads the value back, to find out whether the point is covered.
* **Mouse.** The game reads the mouse through DirectInput (`DIMouse`, 0x418ba0) and moves its own cursor by the reported movement, inside the area that the cursor area function (0x419330) sets (mouse object `+8` to `+0x14`: left, top, right, bottom). The cursor area function (0x419330) also centers the Windows cursor in the game window.
* **Context creation.** Slot 3 (0x431ed0, thiscall with two arguments, `ret 8`) creates the D3DX context. After a lost device, a renderer function (0x432b80) calls it with the size that the renderer holds.
* **Device calls seen at run time.** Seen in game: the Direct3D runtime replaced the `DrawPrimitive` entry of the device vtable with another function of its own after the first draw. The game made no `SetViewport` call during play: it transforms its 3D world into screen positions itself and draws everything with format 0x2c4.
* **Bink movies.** The movie frame function (0x4189c0, thiscall on the movie) shows one frame: it copies the frame into the surface of the movie (`+8`) and then copies that surface with `IDirectDrawSurface7::Blt` to the target surface of the movie (`+4`, the render surface of the context when the movie opened). The rectangle is centered with the renderer getters and the movie size (`+0x14`, `+0x18`), or NULL (stretched over the whole target) when `[[0x69b69c]+0x48]+0xa0` is set.

The image that slot 36 (0x434870) copies holds its texture at `+0`, its position at `+4`/`+8`, its size at `+0xc`/`+0x10` and the top left corner of the source area at `+0x14`/`+0x18`. The texture object holds the owner of its DirectDraw surface at `+0x3c`, and that owner holds the surface at `+0x3c`. Slot 8 of the D3DX context returns its render target surface.

## In-game interface layout

The per-frame code of the in-game interface reads the renderer width W and height H again each frame (for example the tooltip clamp 0x4cf0d0 and the overlay functions 0x4bf440 and 0x4afdc0, both called from 0x4afd70). The functions below place widgets only once, so a later change of W and H leaves those widgets where they were. The formulas are static findings (read from the code). Divisions truncate toward zero.

* **Widgets.** Vtable slot 1 sets the position (thiscall: x, y; `ret 8`), slot 3 returns the width and slot 4 the height. A widget holds x at `+8` and y at `+0xc`; the base position setter (0x4cc850) only stores them.
* **Camera** (interface `+0x1c4`): its constructor (0x4c07f0) calls the viewport setter (0x436640, thiscall: x, y, width, height as floats) with (0, 0, W, H).
* **`IngameInterface::Init`** (0x4a98b0) places these interface fields:

  | Field | Widget | Position |
  |---|---|---|
  | `+0x9a0` | chat box (multiplayer only) | ((W − width) / 2, 0) |
  | `+0x99c` | team info (multiplayer only) | ((W − 0x150) / 2, 0x8a) |
  | `+0x8e4` | taskbar | its position setter (0x4cc490, vtable 0x6122c4) ignores the point (Init passes (W/2, H/2)) and places its parts from W and H |
  | `+0x8e8` | message box | (8, 16), fixed |
  | `+0x8ec` | options button of the Esc menu | ((W − width) / 2, H/4 + 16) |
  | `+0x8f0` | resume button | centered, below the options button |
  | `+0x8f4`, `+0x8f8` | exit button, confirmation button | centered, both below the resume button |
  | `+0x8fc`, `+0x900` | yes and no buttons | a centered pair below the confirmation button |
  | `+0x904` | large map button | (small map x + small map width, small map y − button height) |
  | `+0x908` | small map button | (large map x − button width, large map y + large map height) |
  | `+0x8c0`, `+0x8bc` | the two charge widgets | (W − 42, H − 48) and (W − 42, H − 80) |
  | `+0x9a4` | countdown | the function 0x4b8b90 (thiscall: byte flag) puts it at (8, 8) with the flag set, else at (8, H − 8 − height) |

* **Minimap** (interface `+0x8e0`, constructor 0x4c8890): two places, one per state, at `+0x30 + 8 × state` (0x4c8ec0 returns that pointer): small map (16, H − 0x90) and large map ((W − 0x160) / 2, 16). The state is at `+0x40`. The constructor moves the minimap with the base position setter to the place of its state. The sizes per state come from a global table (0x4c8ea0 width, 0x4c8eb0 height, at 0x6eb040 and 0x6eb044, 8 bytes per state).
* **Squad icons** (client squad `+0x30`): `CL_Squad::SetupIGComponents` (0x4c64f0, jump table by the dropship type at squad `+0x9c`) puts each icon at an x measured from the right edge of the small map, and at H minus a constant (0x50 or 0x70 with a row offset of 32 per two slots). The x does not depend on W.
* **Extra buttons** (demo charges by `IngameInterface::AddDemoChargeButton` 0x4b5540, deployed structures by `IngameInterface::AddDeployedStructureButton` 0x4b5850): 25 slots at interface `+0x92c` (0x4b5500 finds a free one); slot i sits at (W + x[i], y[i]) from the integer pairs at 0x6e61e0.
* **Other single placements:** the "next" button (`+0x9a8`, `IngameInterface::ParseActivateNextButton` 0x4ae660) at (W − 8 − width, 8); the feedback text (`+0x990`, 0x4b5ba0) and the tooltip (`+0x998`, 0x4b5c30) centered in x each time they are shown.
* **Normal mode start** (0x4d01a0) sets the interface cursor area (0x4c2c00 on interface `+4`) to (0, 0, W − 1, H − 1) and places the countdown again.
* **Interface lifetime.** `CL_Session::Init` (0x4a0dd0, thiscall with 8 arguments, `ret 0x20`) builds the in-game interface (0x4a9800, which calls the constructor 0x4a8370 and `IngameInterface::Init`) and stores it at `CL_Session` `+0x38`. The client session destructor (0x4a0640) destroys it. The global `[0x6e611c]` holds the `SessionClient`, whose `+0xac` holds the `CL_Session`. So the interface exists when `[[0x6e611c]+0xac]+0x38` is not null.

## Fonts

All game text comes from bitmap fonts: a 32-bit TGA image with 7 rows of glyphs, and a `.txt` table next to it. The fonts are `gfx/font/font_mui*.tga` (menus; `_big`, `_chat`, `_white`, and `_ond` and `_px` variants) and `gfx/ingameinterface/_crayven|_order|_px/font/font_igui.tga` (in-game interface). The menu font image is 256x91, with letters about 7 pixels high, and draws lowercase letters as small capitals.

* **Load.** `VSpace2D::LoadV2D_Font` (0x431ac0, cdecl: file name such as `gfx/font/font_mui.tga`, returns the font) loads the image as a texture with the texture loader (0x42b8b0, cdecl: game string pointer, 1, 0, 0, 1, 0), wraps it in a 2D image (0x20 bytes, constructor 0x4316a0, texture at `+0x10`), and builds the font (0x1210 bytes, constructor 0x430f50, thiscall: image, file name).
* **Glyph table.** The constructor sets the glyph height `+4` to the image height / 7, then reads the `.txt` file: one glyph index per character code, −1 for none. It loads the image pixels again and finds the glyph boxes: in each of the 7 rows, a glyph is a run of columns that have a pixel of nonzero alpha (0x4313d0 for 32-bit images; 0x431230 checks for the color key 255, 0, 255 in 24-bit images). The k-th box goes to the character with the k-th smallest glyph index.
* **Menu font cache** (0x4573d0, thiscall on the cache: file name). It loads each font once with `LoadV2D_Font`, then sets its letter spacing to 0 (0x431610, thiscall on the font: byte), and keeps it in a list. The option slider constructor (0x4629b0) takes its font from it: `gfx/font/font_mui.tga`, or the `_ond` or `_px` variant by faction.
* **Font fields.** `+0` image, `+4` glyph height, `+8` space width (byte), `+0xa` glyph index per character (256 words), `+0x20c` source x and y per character (8 bytes each), `+0xa0c` width and height per character, `+0x120c` letter spacing (byte, 1).
* **Text draw** (0x431550, thiscall on the font: x pointer, y pointer, text, color float −1 for the image color). It queues one 2D image item per glyph (0x431830, thiscall on the image: x, y, width, height, source x, source y, color, flag; it clips to the renderer size and calls 0x44ccf0), and advances x by the glyph width plus the letter spacing. The text draw only reads x and y; it does not write the end position back.
* **Text width** (0x431620, thiscall on the font: text). It returns the width in pixels that the text draw (0x431550) would cover: the glyph widths plus the letter spacing, and the space width plus the letter spacing for each space.
* **2D image.** The image object (0x20 bytes, constructor 0x4316a0) holds the red, green and blue factors at `+0`, `+4` and `+8` (floats, 1.0 from the constructor), the alpha at `+0xc` (float, set by 0x431770), the texture at `+0x10`, the texture width and height at `+0x14` and `+0x18`, and at `+0x1c` the byte `+0x20` of its texture.
* **Glyph queue** (0x431830 → 0x44ccf0). The "color" argument of 0x431830 is the alpha. A value below 0.0 takes the image alpha `+0xc`. The queue function (0x44ccf0) packs the item color as ARGB from that alpha and the image factors `+0`, `+4`, `+8`, each times 255 (float constant at 0x611670). So the color is fixed when the item is queued. The last argument of 0x431830 selects the list: 0 for the first layer (`+0x930`), any other value for the last layer (`+0x944`). The text draw (0x431550) passes 0. An image whose byte `+0x1c` is set goes to the renderer slot 36 path instead (renderer vtable `+0x90`).
* **In-game interface font.** `IngameInterface::Init` (0x4a98b0) loads `font/font_igui.tga` from the interface folder of the faction (`gfx/ingameinterface/_crayven/`, `_order/` or `_px/`) with `LoadV2D_Font`, and stores the font at interface `+0x19c`. It sets the letter spacing to 0 and the image alpha to 1.0 (0x611ecc). The interface draws its texts with this font and alpha −1. The Crayven and Order font images are in `data/graphics.sdf`; the Phoenix one is in `data/mods/DARKCONS/DARKCONS0.sdf`. All three are 256x91 pixels, 32-bit.
* **Menu font cache owner.** The menu manager at `[0x6e5610]` is the cache object of the menu font cache (0x4573d0): its list head at `+0`, an iterator at `+4` and its tail at `+8`. Its callers pass a game string constant as the file name, such as `gfx/font/font_mui.tga` at 0x66faa8.
* **2D image draw** (renderer slot 40, 0x434ab0, thiscall: item). The item holds the texture at `+0`, the position at `+4`/`+8`, the size at `+0xc`/`+0x10` and the source corner at `+0x14`/`+0x18`. It draws a quad of the item size, with u = (source x + settings `+0x7ec`) / texture `+0x10` and v = (source y + settings `+0x7ec`) / texture `+0x14`, plus the size divided the same way. So a texture exactly 4 times larger, drawn with the size fields of the game texture, samples the same glyphs at 4 times the detail.

## Menu dialogs and the options window

Each menu page and the options window is a dialog that the menu manager shows and fades. A dialog gets its positions when it is built, so a later change to the menu origin does not move it. Some findings below were seen at run time in a test log (2026-11-29); they say so.

* **Menu manager** (`[0x6e5610]`):

  | Field | Meaning |
  |---|---|
  | `+0x70` | overlay dialog: the options window during a mission (seen at run time) |
  | `+0x74` | current dialog: each menu page outside a mission, the options window included; it stays null while the options show in a mission (seen at run time) |
  | `+0x78` | next dialog, built at a dialog change and shown after the fade |
  | `+0x7c` | set and cleared together with `+0x70` during a mission (TODO: confirm what it holds) |
  | `+0x80`, `+0x84` | fade value (float, 0 to 1) and fade rate |
  | `+0xcc` to `+0xcf` | fade flags: byte `+0xcc` is 1 while the options fade in, and byte `+0xcd` is 1 while a dialog fades out (seen at run time) |

* **Dialog change.** `Management::NewChangeDialogFunc` (0x459bc0, cdecl: command string) builds the next dialog (0x461200) and parses its text file (0x4574a0) at once. The parser adds the menu origin (settings `+0x82c`, `+0x830`) to each position at that moment.
* **Options commands.** The command "OPTIONS" and the commands that start with it open the options window and switch its tabs. The command "BACKFROMOPTIONS" closes it (from the Accept handler, 0x474db3; the Back button TODO: confirm). During a mission, the game calls the change function again with a null command after the fade-out, and that call clears `+0x70` and `+0x7c` (seen at run time).
* **Manager update** (0x456150, thiscall, `ret`; callers: the main loop 0x401f30 and the client session update 0x4a3a20). It lowers `+0x80` by `+0x84` × frame time while `+0xcd` is set. At the end of the fade, it destroys the current dialog and activates the next one (0x461800).
* **Options in a mission, as seen at run time:**
  1. "OPTIONS" sets `+0x70` and `+0x7c` at once, and the fade goes from 0 to 1.
  2. "BACKFROMOPTIONS" sets `+0xcd`, and the fade goes from 1 to 0. The options window shows during the whole fade.
  3. The change with a null command clears `+0x70` and `+0x7c`.

  Outside a mission, the options window is the current dialog, and the manager update replaces it at the end of the fade.
* **Options menu copy** (`[0x69c018]`, see [sound.md](sound.md#volume-options)). The copy is made (0x420580) after the options window frame, its title and its Reset button are built: these parts kept the old layout when a layout change ran at the copy creation (seen in game). The copy is also freed (0x4205e0) and made again between tabs (TODO: confirm).
* **Dialog parser** (0x4574a0, cdecl: page name, dialog). It reads `dialogs/<name>.txt` line by line. Each line builds a widget, which the parser adds to the dialog with 0x4616b0 (thiscall: dialog, widget). The base widget constructor (0x461f70) already sets the defaults that the parser writes for a line without options (`+0x18`, `+0x1c` and `+0x2c` 0, `+0x20` and `+0x24` −1).
* **PICTURE line.** The picture widget takes 0x58 bytes (constructor 0x46bdc0, vtable 0x611c70). The parser calls vtable slot 4 (thiscall: x, y, width, height) with the position plus the menu origin and −1, −1, then the image setter (0x46c070, thiscall: file name, full path flag, faction color flag; `ret 0xc`). The image setter fills a width or height of −1 from the image. Without the full path flag, the menu image path function (0x462360) puts the name in `textures/gfx/%s`, or, with the faction color flag, in `textures/gfx/pxcol/%s` or `textures/gfx/ondcol/%s` by `[0x69b69c]+0x44`. A missing image reaches the error function 0x42b8e0 with "VSpace2D::LoadV2D_Surface(%s)" (TODO: confirm whether it ends the game). The picture draw (vtable slot 2, 0x46c030, thiscall, starts with `push esi; mov esi, ecx; mov ecx, [esi + 0x44]`) skips a widget without an image at `+0x44`, passes the widget alpha `+0x14` to the image color setter (0x431770), and draws the image (0x431830). So a picture fades with its page, while a 3D movie keeps its full strength.
* **MOVIE line.** The movie widget takes 0x38 bytes (constructor 0x469660, vtable 0x611b58) and holds a 3D movie player at `+0x34` (0xd8 bytes, constructor 0x49d070). Slot 0 (0x469790) runs the player update, and slot 2 (0x4697a0) draws the movie only while the widget alpha `+0x14` (the page fade) is above 0.5, so a 3D movie shows only halfway through the fade-in of its page. Slot 4 of the widget calls the player area setter (0x49ec20), which stores x, y, width and height at player `+0xa4` to `+0xb0`. When the player has a camera at `+0x58`, the setter also sets its viewport (0x436640) to (x, H − height − y, width, height). The player load (0x4697d0 → 0x49e230) reads the `.cut` file, whose default view area is (0, 0, W, H). So the movie keeps the renderer size W and H of the moment the page is built.
* **Start page** (`dialogs/STARTUP.TXT`): the line `MOVIE 12 0 628 480 MOVIE/Krig7b.cut` draws the rotating planet with the Ground Control logo, then come the version line (`TEXT ID_VERSIONTEXT ... 0 450 637 28`) and the five buttons, from y 222 to 349. The turning stars behind them are the menu background movie (below). Seen at run time: a test log of the movie loads, and a slower game time in each.
* **Page build after a fade.** In the menus, the page that follows "BACKFROMOPTIONS" is built in the next dialog change, which has a null command (seen in a test log). Its movies load there, with the renderer size and the menu origin of that moment.
* **Menu background movie.** The menu manager holds a movie player of its own at `+0xc8`. At each page change, the page changer loads a file into it by the page name: `movie/mngm_login.cut` for "STARTUP", `movie/mngm_credits.cut` for "CREDITS", `movie/mngm_light.cut` for "BRIEFING", "DROPSHIPLOADOUT", "EQUIPSQUAD", "DEBRIEFING" and "MISSIONSTATS", no new file for the pages whose name starts with "OPTIONS", and `movie/mngm_main.cut` for the other pages. It takes the `_px` variants when 0x42c580 returns true (TODO: confirm what it tests), and loads nothing when settings `+0xd04` is 1 or during a mission.
  * The load (0x49e230, thiscall: file name, 0, 0; `ret 0xc`) does nothing when the file is the one already loaded (name at player `+0xa0`). So a return from the options to the start page keeps the movie as it was.
  * The load calls the reset (0x49db10), which makes a new camera at player `+0x5c` (0x644 bytes, constructor 0x436050). When player `+0xa4` is −1 (the constructor 0x49d070 sets it; the manager player keeps it), the reset sets the camera viewport (0x436640, thiscall: x, y, width, height as floats) to (0, 0, W, H) with the renderer size of that moment.
  * The update (0x49d340, thiscall, `ret`; called by the manager update at 0x456391) adds the frame time in seconds (settings `+0x1a0`, double) to the movie time at `+0x78` (double), which starts over after `+0x88`. The movie time only times the events of the `.cut` file.
  * The draw (0x49da70, thiscall, `ret`) draws the model instance at player `+0xd4` (0xa0 bytes, constructor 0x444920, vtable 0x611744; draw in slot 1, 0x445410). The instance evaluates its motions at the game time (settings `+0x198`, double) minus its start time (instance `+0xc`, float). So the turn of the planet and of the stars follows the game time, not the movie time; seen in game: a slower movie time left the spin unchanged.
* **Game time.** The frame step (0x428690) sets the frame time `+0x1a0` (0 while the byte `+0x1b0` is set, TODO: confirm that this is the pause) and adds it to the game time `+0x198`. Particles (0x4418a0) also use the game time minus their birth time, and the frame time for their moves.
* **"BACKFROMOPTIONS" by place.** In the menus, the page changer handles the command as "STARTUP" and builds the start page. During a mission (manager byte `+0xc4` set), it sets manager `+0x14` to 3 and returns; the overlay then fades out.
* **Widget handlers by id.** A table of name and handler pairs gives each `ID_...` name its handler, for example `ID_VERSIONTEXT` at 0x670a08 with 0x47f080. The version handler (cdecl: text widget) sets `+0x5c` to 5 (right alignment, TODO: confirm), formats the localized string 0x23 with the number in `gcversion.txt` (0x45a9e0, 1000 by default), adds " (%s)" with a second text when 0x42c560 returns 0 (TODO: confirm what that text is), and sets the text with the text setter (0x46abe0, thiscall: widget, text; `ret 4`). The French game shows "Ground Control version 1011 FR".
* **Loose files.** The game file open (0x411830) tries a loose file under `data/` before the archives, so a new image in `data/textures/gfx/` can be used by name.
* **Options tabs.** The options window has three tabs: General, Video and Controls. The command "OPTIONS" builds the window frame (`dialogs/OPTIONS.TXT`) and then the tab page "OPTIONS_GENERAL". Each tab page is a dialog file with the row of tab images at y 54 (x 68, 183 and 298; 128x32 each, with the tab name drawn into the image, such as "général" in the French game). The tab of the shown page is a PICTURE line, and the other two are BUTTON lines whose click sends "options_general", "options_video" or "options_control" to the dialog change. The Crayven images are `Mngm_<Tab>_Folder.tga` and `Mngm_<Tab>_Folder_Eff.tga`; the Order and Phoenix copies are in `ondcol/` and `pxcol/`.
* **Dialog file names.** For a page name that starts with "OPTIONS" (any letter case), the parser opens `dialogs/<name>.txt`, `dialogs/<name>_OND.txt` or `dialogs/<name>_PX.txt` by the faction at `[0x69b69c]+0x44` (0 Crayven, 1 Order, 2 Phoenix). The Phoenix files are in the Dark Conspiracy archive `data/mods/DARKCONS/DARKCONS0.sdf`. A missing file reaches the error function (0x42b8e0) with "Can't load UI dialog %s".
* **Dialog line reader** (0x4121e0). A line ends only at CR LF; a lone LF counts as white space, so a file with LF line ends would read as one line. The text after "//" is a comment. The parser splits a line at spaces.
* **Dialog object** (0x24 bytes, constructor 0x461200). The widget list starts at `+0`: first node, current node `+4`, last node `+8`, count `+0xc`. Each node (0xc bytes, appended by 0x50c800) holds the widget at `+0`, the next node at `+4` and the previous one at `+8`. The parser assigns the page name to the string at `+0x10`. The list at `+0x14` pairs widget ids with widgets (0x4616c0), and the activation (0x461800) calls the handler of each id (0x46c370).
* **Widget ids.** The table at 0x670a08 has 0x16f entries of 0x18 bytes, each starting with an `ID_...` name. An unknown name in a dialog file reaches the error function with "Id %s doesn't exist" (0x46c2a0).
* **Line options.** Before the widget type, the parser reads these words from a line, in any order: `MOUSE_CLICK <command>` (the click handler is the dialog change, 0x459bc0, and the command is copied to the game heap), `CLICK_SOUND <name>` and `MOUSEOVER_SOUND <name>` (indices into the menu sound table at 0x66f7e0: 8 bytes per entry, ERROR, MOUSEOVER1, MOUSEOVER2, BUTTONPRESS1 to BUTTONPRESS4, NOTAVAIL, FISH; names compared without letter case), `HELPTEXT <number>`, `KEY_<key>` and `ID_<name>`.
* **Widget lines:**

  | Line | Bytes | Constructor | Notes |
  |---|---|---|---|
  | `BUTTON x y image fade x y image` | 0x50 | 0x46ba10 | images 0x46bd50, fade value 0x46baf0 |
  | `LIST x y width height marker` | 0x78 | 0x4672c0 (vtable 0x611af0) | marker image 0x467df0, which also sets the item height to the marker height |
  | `SCROLLBAR x y height image` | 0x44 | 0x46b300 | linked both ways with the last LIST or TEXT before it in the file |
  | `SCROLLUP` / `SCROLLDOWN x y image image` | 0x58 | 0x46b070 | linked to the same widget as the scroll bar |
  | `TEXT font x y width height [text]` | 0x64 | 0x46a350 | font 0x46ab60; the text is entry `[text]` of `localization/interface.loc`, or empty |

* **Widget fields** (base constructor 0x461f70): x and y `+4`/`+8`, width and height `+0xc`/`+0x10`, alpha `+0x14` (set each frame from the page fade), command `+0x18`, click handler `+0x1c`, click sound `+0x20` and mouse-over sound `+0x24` (−1: none), key `+0x2c`, enabled byte `+0x30` (1), and byte `+0x31`. The base destructor (0x462040) frees `+0x18` and `+0x28` with the game heap.
* **Clicks.** The hover test (0x4621e0, from the per-widget update 0x462340) sets the widget under the cursor at 0x6e57d8, and while the button is down also at 0x6e57dc. On a click, the dialog update (0x4613a0) plays the click sound of the widget at 0x6e57dc and calls its click handler with its command. Any widget class reacts this way, a TEXT widget too.
* **List widget.** Its items are nodes of {widget, value, flag} from `+0x3c` (count `+0x48`, selected widget `+0x4c`). The item height is at `+0x68` (setter 0x467e40), the first shown item at `+0x70`, and the shown item count at `+0x74` (the list height divided by the item height). The draw (0x4679f0) places each item at the list x and its row y with vtable slot 4, and the items outside the shown range off screen. Byte `+0x6c` lets the keyboard and clicks select items; with byte `+0x6d` set, a click on an item stays with that item. The General page builder (0x4748f0) clears the list (0x467d50), sets the item height to 20 (0x14), `+0x6c` to 0 and `+0x6d` to 1, and adds each widget with 0x467cc0 (thiscall: list, widget, value 0). Vtable slots 6 to 9 (0x467b10, 0x467b50, 0x467bb0, 0x467c10) serve the scroll bar (TODO: confirm each slot).
* **Option widgets.** Each holds a label part at `+0x34`: value pointer `+0x34`, label text `+0x38`, label width `+0x3c`, and font `+0x44` (set by the constructor from the font cache, by faction). The label setter (0x462400, thiscall on `+0x34`) copies the text to the game heap and measures it. The constructor flag (byte `+0x40`) puts the label right of the control; without it, the label ends 5 pixels left of the control x. The video page builder (0x47e380) and the General page builder build them:

  | Widget | Bytes | Constructor (vtable) | Value |
  |---|---|---|---|
  | check box | 0x50 | 0x462470 (0x6118b0) | byte; a click flips it. Images `Mngm_Dropsbord_Checkbox1.tga` (off) and `Checkbox2.tga` (on), 16x16 |
  | radio box | 0x54 | 0x462710 (0x6118c8) | int; checked when it equals `+0x50` (the video device list) |
  | slider | 0x5c | 0x4629b0 (0x6118e0) | float (binding 0x462d40) or int (0x462d60); range `+0x50` to `+0x54`; bar `Mngm_Options_SliderBar.tga`, 241x19 |
  | choice row | 0x60 | 0x462d80 (0x6118f8) | int; entries added by 0x463200 (thiscall: row, text, value) widen the row; a click on an entry writes its value. The draw (0x463050) draws only the label when the row has no entries |

* **Text widget flags** (`+0x5c`, the constructor argument). Bits 0 and 1 place the text horizontally (0 left, 1 right, 2 centered), and bits 2 and 3 vertically (0 top, 4 bottom, 8 middle). The area setter (slot 4, 0x46a4d0) divides the height by the font height, so the font must be set first.
* **Menu fonts.** Besides `gfx/font/font_mui.tga` and its `_ond` and `_px` variants, the white fonts `gfx/font/font_mui_white.tga`, `font_mui_white_ond.tga` and `font_mui_white_px.tga` exist (the `_px` ones in the Dark Conspiracy archive).
* **Option slider drawing.** The option slider class (vtable 0x6118e0) draws itself in slot 2 (0x462c10). Its fields: x and y at `+4` and `+8`, color at `+0x14`, value pointer at `+0x34`, label text at `+0x38`, font at `+0x44`, bar image at `+0x48` (width at image `+0x14`), button image at `+0x4c` (height at image `+0x18`), range at `+0x50` and `+0x54`, and value type at `+0x58` (1 float, 2 integer). The text color is set with 0x431770 on the font image (`[font+0]`), and 0x431550 (thiscall on the font: x pointer, y pointer, text, −1.0) draws a text. The font height is at `[font+4]`.

## Frame end: `CD3duContext::UpdateFrame`

* `CD3duContext::UpdateFrame` (**0x4085c4**; vtable entry 0x60f294; stdcall: context, flags) runs once per shown frame, before the picture goes to the screen (Flip or Blt). Its first instruction is `mov eax, imm32` (5 bytes). The next vtable entry is `CD3duContext::DrawDebugText` (0x407d4d), which draws text with GDI on a DC of the render buffer.
* The render buffer of the D3DX context is the DirectDraw surface at context `+0x94`. `IDirectDrawSurface7::GetDC` is at vtable offset 0x44 and `ReleaseDC` at 0x68.
* Seen in game: at this point, the render buffer holds the full frame with the game interface, at 1920x1080 too.
* After a switch to another program, the surface could be lost, and `GetDC` would then fail (TODO: confirm).

## Models

Models of the world view are objects of one class (vtable **0x611744**, constructor 0x443f20). The vtable has 12 slots, up to a null entry at 0x611774.

| Slot | Address | Use |
|---|---|---|
| 1 | 0x445410 | draw (thiscall: model, view; `ret 4`). For a hidden model it returns −1 at once. The draw passes reach a model only through this slot and ignore its result |
| 2 | 0x444710 | starts an animation by name, such as `STAND`, `WALK` or `FIRE` |
| 4 | 0x4452c0 | hides the model |

| Offset | Meaning |
|---|---|
| `+8` | animation time of the model, which grows with the game clock in the model update (0x4444d0) |
| `+0x14` | data of a part: animations with name `+0xc4`, length `+0xd0` and `+0xd4`, name of the next animation `+0xc8` |
| `+0x18` | list of particle effects (node: definition `+0x10`, animation index `+0x14`, next `+0x24`) |
| `+0x1c` | list of animation sounds (empty for the dropship) |
| `+0x28`, `+0x30` | part count and array of parts; parts are models with their own animations |
| `+0x38` | shown flag, 1 after the constructor |

* Seen in game: the model data of the dropship ship listed no animation (count at `+0xc`); its parts hold the animations.
* The model update (**0x4444d0**) runs on the model and on each part. At the end of an animation, it starts the next one when the data names one; otherwise the model keeps the last pose. So an animation clock outside the model, such as the time of a dropship visual, does not hold the animation.
* Effects: the update calls the emission function (0x4406e0) only for the effect nodes of the current animation, with the option byte `[0x6a8094]+0x7d5`. An effect definition holds its emission step at `+0x58`, its end time at `+0x60` (below 0 = none) and a detail range at `+0x74`–`+0x78`, which is compared with `[0x6a8094]+0x86c`. A node emits when round((t − dt)/step) differs from round(t/step), so a time held still at a multiple of half a step could emit each frame (*inferred*; the dust seen on a held dropship fits it, TODO: confirm).
* The model loader (0x42e1e0) loads a model file by name.
* Scene: a scene function (0x42b190) adds a static model to a quadtree at `[0x6a8094]+0x84c` (insert 0x442c10, walk 0x443630) or to a list at `+0x894`. Another function (0x42b460) adds a model to that list, and 0x42b4f0 removes it. Client entities and their models: [sessions.md](sessions.md#client-entities).
* A function that only returns (`ret 4`) is at 0x50bb10. A model whose draw slot points to it is never drawn.
* Seen in game: a model and all its parts keep a pose while their animation times `+8` stay fixed, and an effect node with the animation index −1 emits nothing.

## Textures

* The texture loader (**0x42b8b0**, cdecl: game string with the file name, 0, 1, 0, 0, 0) loads a texture. It calls 0x429980, which looks up the loaded textures by name (*inferred*).
* The settings block keeps the loaded textures in a list at `+0x868`. A function (0x429940) deletes them all. The renderer reset (0x42b300) calls it, from 0x45a6d0 (called by 0x401f30) and from the `CL_Session` destruction (0x4a0640), as at a mission load. So a texture pointer kept across a mission load would point to freed memory. The roles of 0x45a6d0 and 0x401f30: TODO: confirm.
* The color scheme of the interface (`[interface+0x1a0]`, built by 0x4c3ac0; single player uses scheme 0) holds marker textures from `+0x80`, one per relation, indexed by 4 × team: `sp_dotted_marker_owned.tga` (green, RGB 48, 255, 0), enemy (red, 250, 11, 11), allied (yellow), neutral (white). The files are 16×16 32-bit dots in `gfx/ingameinterface/colorsandmarkers/`.
* Seen in game: a marker texture that was loaded in one mission no longer showed after a mission load, as the deletion above predicts.
* Texture objects: the settings block lists the game textures from `+0x868` (next at `+0x34`, name without extension at `+0x2c`; *inferred* with its folder, such as `textures/NAME`, since the load opens the name plus `.TGA`). Each one holds a device texture at `+0x3c` (0x48 bytes, constructor 0x44dac0, vtable 0x6117ac), which 0x44dac0 loads with the texture load below, and with `TEXTURES/PLACEHOLDER` when that fails. The game texture keeps copies of the device texture fields `+0x10`, `+0x14`, `+0x18`, `+0x1c` and `+0x20`. A function (0x44ebb0) recreates every device texture after a renderer change and copies these fields back.
* The texture reload (**0x44eb90**, thiscall: device texture) releases the surface at `+0x3c` (vtable `+8`) and runs the texture load again. The texture bind (0x44eb30, thiscall: device texture) sets the u and v scales in the settings block (`+0x1a50`, `+0x1a54`) and calls `IDirect3DDevice7::SetTexture` (stage `+0x24`, surface `+0x3c`) only when the device texture differs from the last bound one, kept at `0x6b08d8`.
* Texture files are 24-bit uncompressed TGA (image type 2, origin at the bottom left) in `TEXTURES/` of `graphics.sdf`, with copies for palette modes in `TEXTURES/PALS/*.PAL` and for software drawing in `TEXTURES/SWDS/*.SWD`. A function (0x429670) walks the `textures/` folder and its subfolders through the directory listing (0x412630) and adds the names without their extension to a list at `0x6a8088`. What the game uses that list for: TODO: confirm.
* The texture load (**0x44e010**, thiscall: texture object) reads the image (0x453f50) and rounds each side up to a power of two from 8 to 256; with the settings byte `[0x6a8094]+0x7e7` set, both sides take the larger value. When both image sides are at most 256 and the side ratio is within the float at `0x6117bc`, it creates a texture surface of the rounded size, with up to 6 mipmap levels when `+0x21` is set (count at `+0x40`, from the smaller side: 1 below 9, then one more per doubling, 6 from 129), and keeps the image share of it as the u and v scales at `+0x18` and `+0x1c`. Otherwise it sets `+0x20` and creates a plain offscreen surface of the image size in system memory (caps 0x840), which the 2D draw copies with `BltFast` (see above). Seen in game: sky textures of 512×512 and 1024×512 then showed pure white on the sky model.

## Sky

* The environment file of a mission (`<mission>.ENV`, text) names the sky model (for example `Sky_night_blue.lwo`), the sky height, the cloud speed and the texture style (for example `Winter`), next to the fog, sun and ambient colors.
* The sky load (around 0x4b9444): when the settings byte `[0x6a8094]+0x80c` is set, it loads `models/<sky name>_h.lwo` instead of the named model (string `_h.lwo`, 0x67ab94), through 0x43d5e0 on `[0x6a8094]+0x850`. The error "Skymodel %s is missing" (0x43d5ff) follows a failed load. Which option sets `+0x80c`: TODO: confirm. Seen in game: with the settings of one install, mission 14 showed the `_h` model (the cloud textures).
* The models are `SE2/MODELS/<name>.SE2` in `graphics.sdf`. `SKY_NIGHT_BLUE.SE2` has 4 sides, `XSKY_Y_1` to `XSKY_Y_4` (textures `Nightsky+moon.tga` on side 1, `Nightsky.tga` on the others), and a fog part (`Nightsky_Fog.tga`, 16×16). `SKY_NIGHT_BLUE_H.SE2` uses `Clouds_Night_2_1.tga` to `Clouds_Night_2_5.tga` and `NIGHTSKY_FOG.TGA`.
* *Inferred* from the pixels at the texture edges: a dome texture such as `NIGHTSKY.TGA` (128×128) is one quarter of a round sky with the zenith at its bottom right corner, turned by 90 degrees for each side, since its right edge matches its own bottom edge. `NIGHTSKY+MOON.TGA` has the same edges with a moon inside. The cloud sides `CLOUDS_NIGHT_2_1` to `_2_4` (256×128) form a ring in that order, each right edge matching the next left edge. The cap `CLOUDS_NIGHT_2_5` (256×256) meets their top rows: its bottom edge meets side 1, its right edge side 2 (reversed), its top edge side 3 (reversed) and its left edge side 4.

## 3D lines

* The 3D line object (0x4c bytes, constructor 0x42df60):

  | Offset | Meaning |
  |---|---|
  | `+0` | texture (set by slot 1) |
  | `+4` | start x, height, y |
  | `+0x10`, `+0x14`, `+0x18` | start width, start alpha, end alpha |
  | `+0x1c`–`+0x24` | red, green, blue (1.0 by default) |
  | `+0x28`, `+0x2c` | end width, texture v at the end |
  | `+0x30` | end x, height, y |
  | `+0x3c` | byte: gray mode, which uses the other queue |
  | `+0x48` | byte: 1 = beam |

* The queue function (0x42b540) adds a line to `[0x6a8094]+0x8bc` (count `+0x8b4`), or to `+0x8a8` when `+0x3c` is set, while `[0x6a8094]+0x7d6` is set. The world pass (0x42ab10) draws the queues (0x43ec20) and empties them.
* The order destination markers draw their rings with these lines; see [interface.md](interface.md#order-preview-and-markers).
