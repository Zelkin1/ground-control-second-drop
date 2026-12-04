# Screen resolution, video menu and renderer

This file covers the screen sizes of the game, the video menu, the D3DX renderer that creates the screen, the windowed mode and the start-up movies. The 2D drawing and the interface layout are in [drawing.md](drawing.md). See [README.md](README.md) for the conventions.

## Screen resolution

The game draws through DirectDraw 7 and Direct3D 7 with the D3DX utility library linked into gc.exe. All video settings sit in the settings block (`[0x6a8094]`); the renderer object is at `[0x6a8090]`.

* **Choices.** The video menu offers 640x480, 800x600 and 1024x768, as the menu index `+0x7c8` (0, 1, 2; 3 = 1600x1200). The device table at `+0x98c` (16 bytes per device: type, name, D3DX index, widest menu width at `+0xc`) gives hardware devices 1024 as the widest width (0x402d90). The command line option `-1600` sets the width to 1600 and the index to 3 (0x402f50). `data/capabilities.txt` can lower the width per graphics card (`MAXRES`, only 640, 800 or 1024 allowed, 0x42c880); a card that is not in the file gets no limit there.
* **Size list of the menu.** The builder of the video page (0x47e380) takes its labels from `localization/options_video.loc` (a text function (0x420110) returns text number n; texts 2 to 4 are "640x480", "800x600" and "1024x768"). The sizes form one row of check boxes (constructor 0x462d80, vtable 0x6118f8), bound to the size index of the menu copy `[0x69c018]+8`. The entry adder (0x463200, thiscall: list, label, index; `ret 8`) adds one entry: it copies the label and widens the row by the check box, 15 pixels and the label. The builder calls it at 0x47ee28 (index 0), at 0x47ee5b (index 1, only for a device whose widest width is above 640) and at 0x47ee9e (index 2, only above 800), and nothing else calls it. Index 3 never gets an entry. The row draws (0x463050) the entry whose index equals `*[row+0x34]` as checked, and a click (0x462fb0) writes the index of the clicked entry there, so several rows bound to one index act as one choice. A page appends a widget with its add function (0x467cc0, thiscall: page, widget, flag) and shows each widget on a line of its own; a page function (0x467e40) sets the line height (20 pixels for the video page) and the number of visible lines (page height / line height). When the menu opens, a menu function (0x420760) copies the device, size index, full screen and color fields of the settings block into the menu copy, and it copies the 0x6c bytes from `+0x7c0` back when the menu closes.
* **Index outside 0 to 2.** The apply function (0x403f20) knows only the widths of indexes 0 to 2; for another index it reads an uninitialized width and then limits it to the widest width of the device. So index 3 works only when that width is 1600, and a new index needs its own code.
* **Saved choice.** `data/gcvideo.dat` (encrypted) holds the device table, the device `+0xd00`, the width `+0xd08` and 32-bit color `+0xd0d`. WinMain (0x404210) reads it at the start (0x402f50) and writes it at the exit. After it creates the renderer, WinMain sets the size index from the width (640 to 0, 800 to 1, 1024 to 2, 1600 to 3). A player profile also saves the 0x6c bytes from `+0x7c0`, but loading a profile keeps the device, size index and full screen fields of the running game.
* **Start.** The application constructor (0x401140) picks the height from the width: 640x480, 800x600, 1024x768 or 1600x1200. Any other width ends the game with the fatal error "Unsupported resolution: %d" (a game function (0x42b8e0) shows a fatal error and exits). It then calls slot 2 of the renderer vtable.
* **Renderer.** The D3DX renderer (vtable 0x611588, constructor 0x431cd0) keeps its width at `+0x1c` and its height at `+0x20` (getters 0x4294b0, 0x430140). Slot 1 (0x431e30) releases the D3DX context. Slot 2 (0x431eb0, thiscall: width, height, flag, `ret 0xc`) stores the size and calls slot 3 (0x431ed0), which creates the context, full screen or windowed (`+0x10`); the flag 1 means a change after the start and skips the capability lookup. The software renderer (0x51bfe0) has its own vtable.
* **Context creation.** In full screen, slot 3 calls D3DXCreateContextEx (0x404e53: device, flag 1 = full screen, window, color bits 16 or 32, one back buffer, width `+0x1c`, height `+0x20`). If it fails in 32-bit color, slot 3 sets `+0xd0d` to 16-bit. Then a failed 1024x768 tries 800x600, and a failed 800x600 tries 640x480. Any other failed size shows the error text (0x4293b0, which returns), and slot 3 returns 0x80004005 without a Direct3D device (`+0x40` stays NULL). Slot 2 returns that result. The next frame then crashes at 0x44e24b, which reads the device. In one test, 2560x1440 failed this way with DDERR_INVALIDOBJECT, though DirectDraw listed that mode at 8, 16 and 32 bits, and 1920x1080 worked.
* **Device choice.** Slot 2 passes the device index -1 to slot 3. Slot 3 uses a first argument of 0 or more, else the renderer's `+0x60` when it is 0 or more, else -1, and stores the result in `+0x60`. The game thus passes -1 (`D3DX_DEFAULT`) to D3DXCreateContextEx. The D3DX code linked into gc.exe maps that index to an entry of its device list (`CD3duGlobals::CheckAndMapD3duHandle` 0x4064f4, then 0x406585). The list has one entry per Direct3D device of each DirectDraw driver, with the level -3 for the reference device, -4 for RGB emulation, -5 for the HAL device and -6 for the T&L HAL device (device GUIDs at 0x6105d8, 0x6105f8, 0x6105e8 and 0x6105b8), and -2 for the device whose GUID is at 0x6105c8 (TODO: confirm which device). For -1, 0x406585 picks the first entry flagged at entry `+0x540` in the order -6, -5, -4, -3, -2. On a machine whose Direct3D lists the T&L HAL device, the game still got the HAL device (GUID from `GetCaps`). TODO: confirm why the T&L HAL entry is not picked.
* **Windowed mode.** The game window is a WS_POPUP window, which has no border (WinMain 0x404210). The base renderer (0x4293e0) keeps the window handle at `+0xc`, the windowed flag at `+0x10` and the window position at `+0x14`/`+0x18`. With the flag set, slot 3 creates a windowed D3DX context in the color depth of the desktop and moves the window to that position, but keeps its size (SetWindowPos with SWP_NOSIZE). If the windowed context fails, slot 3 clears the flag and creates a full-screen context of the same size.
  * The windowed call (0x432490) is D3DXCreateContextEx with the flag 0 (windowed), color bits 0 (the desktop depth) and the renderer size `+0x1c`/`+0x20` as the back buffer size. After it, SetWindowPos (0x4324bf) gets the flags 0x41 (SWP_NOSIZE and SWP_SHOWWINDOW). So a context larger than the window shows shrunk into the window.
  * WinMain passes the applied field `+0xd0c` to the renderer constructor (0x4045c8, then 0x431cd0), which stores it as the windowed flag. Right after, it sets the menu field `+0x7cc` to "`+0xd0c` is 0" (0x404653). The apply function (0x403f20) reads both fields at 0x40400d and finds a window mode change when `+0x7cc` equals `+0xd0c`. A change of the full-screen field `+0x7cc` makes the apply function (0x403f20) build a new renderer, but only WinMain writes the applied field `+0xd0c` (0 at the start), so that change would repeat at every pass; no widget of the video page seems to set `+0x7cc`.
* **Change during the game.** The main loop of WinMain calls the apply function (0x403f20) once per pass while the renderer is active. It computes the size of the menu index, at most the widest width of the device, and compares it with `+0xd08` and the color depth `+0x818` (menu) with `+0xd0d`. After a change it calls slot 1, then slot 2 with the flag 1, stores the new renderer width in `+0xd08`, and sets the cursor area with the cursor area function (0x419330, thiscall on the mouse object `[0x69b694]`: left, top, right, bottom). Another device or a change between window and full screen makes a new renderer object instead.
* **Intro movies.** The application object (`[0x6997cc]`) runs its states in the main loop (0x4018a0): states 0 to 2 open the Bink movies (sierra, massive, intro), state 7 plays one, with the movie object at `+0`, which is NULL without a movie.
* **Community resolution changer.** Its guides set the game menu to 800x600 before the changer is used. In the application constructor (0x401140), the 800x600 branch is the only one that pushes both the width and the height as constants: `push 0x258` at 0x4011af and `push 0x320` at 0x4011b4. The low 2 bytes of each constant are at file offsets 0x3b0–0x3b1 and 0x3b5–0x3b6, inside the first 1 KB of the file. So the changer most likely changed those 4 bytes; 1920x1080 changes exactly 4 bytes there. The menu then still says 800x600, so the apply function (0x403f20) sees no change, and gcvideo.dat keeps 800. This is inferred from the code, since no changed copy was kept (TODO: confirm).
* **Picture.** WSGF rates the game as "pixel-based" for wide screens with a "proper" HUD, with stretched movies (TODO: confirm). The default projection of the D3DX context (`CD3duContext::_InitViewport` 0x409676) takes its aspect ratio from the width `+0x38` and height `+0x3c` of the context. Whether the 3D view of the game uses another projection with a fixed aspect ratio is not checked (TODO: confirm).

## Renderer object (`[0x6a8090]`)

| Offset | Meaning |
|---|---|
| vtable | 0x611588 for the D3DX renderer |
| `+0x0c` | window handle (base renderer 0x4293e0) |
| `+0x10` | windowed flag |
| `+0x14`, `+0x18` | window position |
| `+0x1c`, `+0x20` | width and height; the interface layout reads them through the getters 0x4294b0 and 0x430140 |
| `+0x40` | `IDirect3DDevice7` of the D3DX context, NULL after a failed creation |
| `+0x48` | D3DX context (`CD3duContext`) |

| Slot | Address | Use |
|---|---|---|
| 1 | 0x431e30 | releases the D3DX context; it checks each pointer before the release |
| 2 | 0x431eb0 | thiscall: width, height, flag; `ret 0xc`. Stores the size, calls slot 3 and returns its HRESULT. Only reached through the vtable |
| 3 | 0x431ed0 | thiscall with two arguments; `ret 8`. Creates the D3DX context and sets the menu origin (0x432351, 0x432585; see [drawing.md](drawing.md)) |
| 35, 36, 40–42 | 0x434630, 0x434870, 0x434ab0, 0x434c90, 0x434d20 | 2D drawing, see [drawing.md](drawing.md#interface-layout-and-2d-drawing) |

* After a lost device, a renderer function (0x432b80) calls slot 1 and then slot 3 with the size that the renderer holds.
* At a device change, the apply function (0x403f20) deletes the old renderer before the constructor of the new one runs, and the global pointer `0x6a8090` gets the new renderer only after its construction (0x4045dc, 0x404151).
* Other renderer functions: the full-screen path of slot 3 is at 0x4324d0.

## Video menu widgets

* The size row (constructor 0x462d80, thiscall: row, flag; 0x60 bytes; vtable 0x6118f8; check box images `Mngm_Dropsbord_Checkbox1.tga` and `Mngm_Dropsbord_Checkbox2.tga`). Its field `+0x34` points to the size index that it sets. Slot 4 of the widget vtable (0x4620c0, thiscall: left, top, right, bottom) sets the widget area; −1 takes an edge from the content.
* An entry of the size row holds its index, a copy of its label (game heap) and the label width. The first bytes of the entry adder (0x463200) are `push ebx; push ebp; mov ebx, ecx; push 0xc` (6 bytes), then a call.
* The page add function (0x467cc0) has 99 callers. Its first bytes are `push ebx; push esi; push edi; mov esi, ecx` (5 bytes). A page deletes its widgets through slot 1 of their vtables.
* The menu lowers the size index of the menu copy when the widest width of the device is below 641 or below 801 (code near 0x47ee00).
* The menu copy (`[0x69c018]`) holds the device at `+4`, the size index at `+8`, the full screen flag at `+0xc` and the color at `+0x58` (copied from `+0x7c4`, `+0x7c8`, `+0x7cc` and `+0x818` by 0x420760 with the flag 1). With the flag 0 the menu function copies 0x1b double words back to `+0x7c0`.

## Start-up movies

The movie object is 0x54 bytes: open 0x4183f0, start 0x418730, frame 0x4189c0, skip and free 0x418460 (thiscall on the movie; then `operator delete` 0x5e89e7).

| Offset | Meaning |
|---|---|
| `+4` | target surface: the render surface of the D3DX context that existed when the movie opened |
| `+8` | surface of the movie, which receives each decoded frame (BinkCopyToBuffer) |
| `+0x14`, `+0x18` | movie width and height |

The frame function (0x4189c0, thiscall on the movie; first bytes `sub esp, 0x20; push esi; mov esi, ecx`) copies the movie surface to the target with `IDirectDrawSurface7::Blt` (vtable `+0x14`). The rectangle is centered with the renderer getters, or NULL (stretched over the whole target) when `[[0x69b69c]+0x48]+0xa0` is set. So a new D3DX context during a movie would leave the movie with a released target surface (*inferred*).
* Seen in game: the renderer runs at 1920x1080 after slot 1, then slot 2 with the flag 1, then the cursor area function (0x419330).
