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

  Slot 40 hands a texture whose byte `+0x20` is set to slot 36 (0x434870) instead, which copies the image with `IDirectDrawSurface7::BltFast` to the surface that the D3DX context returns from its vtable offset 0x20. The game ends with the fatal error "Blitting Bitmap failed" when that copy fails.
* **Screen positions on the device.** The device is `IDirect3DDevice7` at renderer `+0x40`; the D3DX context is at `+0x48`. Every `DrawPrimitive` call with a vertex format of screen positions (`D3DFVF_XYZRHW`) is in the renderer (0x43338d to 0x434e19): format 0x2c4 (position and RHW, two colors, two texture coordinate sets; triangle fans) for quads, and 0x44 (position and RHW, one color) for lines and points. The game sets its viewports through the D3DX context (`CD3duContext::SetViewport`, device call at 0x409616), and the D3DX `Clear` (0x408a03) clears the rectangle of the stored viewport.
* **Lens flare test.** The test (0x433050) locks the Z buffer, clears one value at a screen point, draws a quad there and reads the value back, to find out whether the point is covered.
* **Mouse.** The game reads the mouse through DirectInput (`DIMouse`, 0x418ba0) and moves its own cursor by the reported movement, inside the area that the cursor area function (0x419330) sets (mouse object `+8` to `+0x14`: left, top, right, bottom). The cursor area function (0x419330) also centers the Windows cursor in the game window.
* **Context creation.** Slot 3 (0x431ed0, thiscall with two arguments, `ret 8`) creates the D3DX context. After a lost device, a renderer function (0x432b80) calls it with the size that the renderer holds.
* **Device calls seen at run time.** Seen in game: the Direct3D runtime replaced the `DrawPrimitive` entry of the device vtable with another function of its own after the first draw. The game made no `SetViewport` call during play: it transforms its 3D world into screen positions itself and draws everything with format 0x2c4.
* **Bink movies.** The movie frame function (0x4189c0, thiscall on the movie) shows one frame: it copies the frame into the surface of the movie (`+8`) and then copies that surface with `IDirectDrawSurface7::Blt` to the target surface of the movie (`+4`, the render surface of the context when the movie opened). The rectangle is centered with the renderer getters and the movie size (`+0x14`, `+0x18`), or NULL (stretched over the whole target) when `[[0x69b69c]+0x48]+0xa0` is set.

The image that slot 36 (0x434870) copies holds its texture at `+0`, its position at `+4`/`+8`, its size at `+0xc`/`+0x10` and the top left corner of the source area at `+0x14`/`+0x18`. The texture object holds the owner of its DirectDraw surface at `+0x3c`, and that owner holds the surface at `+0x3c`. Slot 8 of the D3DX context returns its render target surface.

## Frame end: `CD3duContext::UpdateFrame`

* `CD3duContext::UpdateFrame` (**0x4085c4**; vtable entry 0x60f294; stdcall: context, flags) runs once per shown frame, before the picture goes to the screen (Flip or Blt). Its first instruction is `mov eax, imm32` (5 bytes). The next vtable entry is `CD3duContext::DrawDebugText` (0x407d4d), which draws text with GDI on a DC of the render buffer.
* The render buffer of the D3DX context is the DirectDraw surface at context `+0x94`. `IDirectDrawSurface7::GetDC` is at vtable offset 0x44 and `ReleaseDC` at 0x68.
* Seen in game: at this point, the render buffer holds the full frame with the game interface, at 1920x1080 too.
* After a switch to another program, the surface could be lost, and `GetDC` would then fail (TODO: confirm in game).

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
