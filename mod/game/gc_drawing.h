// The addresses below are functions and data of gc.exe for the 3D and 2D drawing, the textures,
// and the menus, found by reverse engineering it and described in docs/game/drawing.md. Each
// `*_STOLEN_BYTES` count is the length of the first whole instructions of its function. A hook
// copies these instructions into its trampoline.

#ifndef GC_DRAWING_H
#define GC_DRAWING_H

// The menu options load (thiscall: menu copy, byte flag; `ret 4`) gets 0 from the copy
// constructor and the Back button, and 1 from the Reset button. The menu options save (thiscall:
// menu copy) runs only at Accept.
#define LOAD_MENU_OPTIONS_ADDRESS 0x4206f0
#define LOAD_MENU_OPTIONS_STOLEN_BYTES 6
#define SAVE_MENU_OPTIONS_ADDRESS 0x420610
#define SAVE_MENU_OPTIONS_STOLEN_BYTES 6

// The scene draw (0x42ad50) first draws the static models of the settings list `+0x8f8` through
// the lit model draw, each with the point lights that reach it. It then draws the animated props
// and the entity models through the scene model draw. Both draws are cdecl with the view.
#define DRAW_LIT_MODELS_ADDRESS 0x42a2e0
#define DRAW_LIT_MODELS_STOLEN_BYTES 7
#define SCENE_MODEL_DRAW_ADDRESS 0x42a750
#define SCENE_MODEL_DRAW_STOLEN_BYTES 7

// The texture loader (cdecl: game string pointer, five flags) returns an already loaded texture
// of the same name, and loads the file only when no such texture is loaded.
#define LOAD_TEXTURE_ADDRESS 0x42b8b0
// `Texture::GetTexture` (0x429980) finds loaded textures with a binary search in a pointer array
// sorted by name. The globals hold the array pointer and the entry count. The texture destructor
// (thiscall: texture) removes the texture from that array, and the deletion of all textures (no
// arguments) runs at a renderer reset, such as a mission load.
#define TEXTURE_ARRAY_ADDRESS 0x6a8068
#define TEXTURE_COUNT_ADDRESS 0x6a8060
#define DESTROY_TEXTURE_ADDRESS 0x429e50
#define DESTROY_TEXTURE_STOLEN_BYTES 7
#define DELETE_ALL_TEXTURES_ADDRESS 0x429940
#define DELETE_ALL_TEXTURES_STOLEN_BYTES 5

// 2D drawing and fonts (docs/game/drawing.md, "Interface layout and 2D drawing" and "Fonts").
// The renderer slots are slots of the D3DX renderer vtable.
#define DRAW_TEXT_ADDRESS 0x431550              // font text draw: x and y pointers, text, -1
#define TEXT_WIDTH_ADDRESS 0x431620             // width that the game text draw would cover
#define SET_IMAGE_COLOR_ADDRESS 0x431770        // sets the color factors of an image
#define QUEUE_IMAGE_ADDRESS 0x431830            // queues one 2D image item, in the image color
#define LOAD_FONT_ADDRESS 0x431ac0              // `VSpace2D::LoadV2D_Font` (cdecl: file name)
#define LOAD_FONT_STOLEN_BYTES 7
// Renderer slot 35 draws the queued 2D items at the end of each frame, then empties their lists.
#define DRAW_2D_ITEMS_ADDRESS 0x434630
#define DRAW_2D_ITEMS_STOLEN_BYTES 5
// Renderer slot 36 copies an image from a texture surface to the render target.
#define BLIT_IMAGE_ADDRESS 0x434870
#define BLIT_IMAGE_STOLEN_BYTES 5
// Renderer slot 37 copies the clipped polygon vertices and draws them as one triangle fan
// (docs/game/drawing.md, "Polygon pipeline").
#define POLYGON_DRAW_ADDRESS 0x434910
#define POLYGON_DRAW_STOLEN_BYTES 7
#define DRAW_IMAGE_ADDRESS 0x434ab0        // renderer slot 40 (thiscall: 2D image item)
#define DRAW_IMAGE_STOLEN_BYTES 8

// The terrain draw (thiscall: terrain, view, static model tree; `ret 8`) calls the quadtree walk
// once per frame. The walk calls the tile draw for each visible tile at level 2, after it binds
// the tile texture.
#define TERRAIN_DRAW_ADDRESS 0x43b7a0
#define TERRAIN_DRAW_STOLEN_BYTES 10
#define TERRAIN_WALK_ADDRESS 0x43bae0
#define TERRAIN_WALK_STOLEN_BYTES 7
#define TILE_DRAW_ADDRESS 0x43c4c0
#define TILE_DRAW_STOLEN_BYTES 10

// The image loaders return an object from the game's `operator new`, with the pixels top row
// first, in red, green, blue (and alpha) order. The object must go back to the game's
// `operator delete`; the mod's `free` would use the heap of another C runtime.
#define FREE_IMAGE_PIXELS_ADDRESS 0x44c880
#define LOAD_RGB_IMAGE_ADDRESS 0x44c890         // 24-bit TGA
#define LOAD_RGBA_IMAGE_ADDRESS 0x44cac0        // 32-bit TGA
// Code locations in the texture load: the start of the rounding for the texture width and
// height, then the two size limit tests.
#define TEXTURE_SIZE_ROUNDING_ADDRESS 0x44e092
#define TEXTURE_WIDTH_LIMIT_ADDRESS 0x44e13c         // `cmp eax, 0x100`
#define TEXTURE_HEIGHT_LIMIT_ADDRESS 0x44e143        // `cmp edi, 0x100`
// The texture reload (thiscall: device texture) releases the texture surface and loads the
// file again.
#define RELOAD_TEXTURE_ADDRESS 0x44eb90

// The shadow part draw (thiscall: part; view, shadow, height offset; `ret 0xc`).
#define DRAW_SHADOW_PART_ADDRESS 0x450550
#define DRAW_SHADOW_PART_STOLEN_BYTES 7

// Menu dialogs (docs/game/drawing.md, "Menu dialogs and the options window"). The menu manager
// update (thiscall) runs the dialog fades and replaces the current dialog at the end of a fade.
#define MANAGER_UPDATE_ADDRESS 0x456150
#define MANAGER_UPDATE_STOLEN_BYTES 6
#define FIND_MENU_FONT_ADDRESS 0x4573d0        // menu font cache lookup
// The dialog parser (cdecl: page name, dialog) builds the widgets of a page from its text file.
#define DIALOG_PARSE_ADDRESS 0x4574a0
#define DIALOG_PARSE_STOLEN_BYTES 7
// `Management::NewChangeDialogFunc` (cdecl: command name) changes the dialog.
#define CHANGE_DIALOG_ADDRESS 0x459bc0
#define CHANGE_DIALOG_STOLEN_BYTES 7
#define ADD_DIALOG_WIDGET_ADDRESS 0x4616b0        // adds a widget to a dialog

// Menu widget functions.
#define SET_CLICK_ADDRESS 0x462160        // thiscall: widget, click handler, command
#define SET_LABEL_ADDRESS 0x462400        // thiscall on the label part; copies the text
#define CONSTRUCT_CHECKBOX_ADDRESS 0x462470
#define CONSTRUCT_SLIDER_ADDRESS 0x4629b0
#define SLIDER_DRAW_ADDRESS 0x462c10        // slot 2 of the slider vtable (0x6118e0)
#define SLIDER_DRAW_STOLEN_BYTES 6
#define BIND_FLOAT_SLIDER_ADDRESS 0x462d40        // binds a float value to a slider
#define BIND_FLOAT_SLIDER_STOLEN_BYTES 11
#define BIND_WHOLE_SLIDER_ADDRESS 0x462d60          // binds an int value to a slider
#define CONSTRUCT_CHOICE_ROW_ADDRESS 0x462d80       // row of labeled choices, such as screen sizes
#define ADD_CHOICE_ADDRESS 0x463200                 // thiscall: row, text, value; widens the row
#define ADD_CHOICE_STOLEN_BYTES 6
#define LIST_UPDATE_ADDRESS 0x467460        // slot 0 of `LIST_VTABLE_ADDRESS`
#define LIST_UPDATE_STOLEN_BYTES 6
#define ADD_LIST_ITEM_ADDRESS 0x467cc0        // adds a widget to a list, such as a menu page
#define ADD_LIST_ITEM_STOLEN_BYTES 5
#define CLEAR_LIST_ADDRESS 0x467d50
#define SET_ITEM_HEIGHT_ADDRESS 0x467e40
#define MOVIE_WIDGET_DRAW_ADDRESS 0x4697a0        // thiscall: movie widget
#define MOVIE_WIDGET_DRAW_STOLEN_BYTES 9
#define CONSTRUCT_TEXT_ADDRESS 0x46a350
#define SET_TEXT_FONT_ADDRESS 0x46ab60
#define SET_TEXT_ADDRESS 0x46abe0        // thiscall: text widget, text
#define SET_TEXT_STOLEN_BYTES 7
#define CONSTRUCT_PICTURE_ADDRESS 0x46bdc0
// The picture draw (slot 2 of vtable 0x611c70) tints the image with the widget alpha.
#define PICTURE_DRAW_ADDRESS 0x46c030
#define PICTURE_DRAW_STOLEN_BYTES 6
#define SET_PICTURE_IMAGE_ADDRESS 0x46c070
#define BUILD_GENERAL_PAGE_ADDRESS 0x4748f0        // builds the General page of the options
#define BUILD_GENERAL_PAGE_STOLEN_BYTES 6
#define VERSION_TEXT_SETUP_ADDRESS 0x47f080        // `ID_VERSIONTEXT` handler (cdecl: text widget)
#define VERSION_TEXT_SETUP_STOLEN_BYTES 7

// The 3D movie player update, draw, and load (thiscall: player).
#define MOVIE_UPDATE_ADDRESS 0x49d340
#define MOVIE_UPDATE_STOLEN_BYTES 6
#define MOVIE_DRAW_ADDRESS 0x49da70
#define MOVIE_DRAW_STOLEN_BYTES 9
#define MOVIE_LOAD_ADDRESS 0x49e230
#define MOVIE_LOAD_STOLEN_BYTES 7

// `CL_Session::CreateProps` (0x4a1b30) creates each prop of the `<mission>.PRP` list with
// `CL_Session::CreateProp` (thiscall: session, name, position, angle; `ret 0xc`). A call from
// that loop returns at `CREATE_PROPS_RETURN_ADDRESS`.
#define CREATE_PROPS_RETURN_ADDRESS 0x4a1b6d
#define CREATE_PROP_ADDRESS 0x4a4280
#define CREATE_PROP_STOLEN_BYTES 7

// The client heal beam constructor (0x4d8ba0) sets the beam width 1.5 at the healer with the
// `mov` at `HEAL_BEAM_START_WIDTH_ADDRESS`. Its update (0x4d8d70) sets the width at the healed
// unit to the unit radius times 1.5 (float at 0x6116c4), with the `fmul` at the second address.
#define HEAL_BEAM_START_WIDTH_ADDRESS 0x4d8c06
#define HEAL_BEAM_END_WIDTH_FACTOR_ADDRESS 0x4d8eb9

#define NO_DRAW_FUNCTION_ADDRESS 0x50bb10        // game function that only returns
#define CLOUDLESS_LEVEL_ADDRESS 0x6116ec         // float 150 / 255: cloud level with clouds off
#define DEPTH_SCALE_ADDRESS 0x6116c8             // double 0.98: tile depth = 0.98 z / w
// The draw passes reach a model only through slot 1 of the model class vtable.
#define MODEL_VTABLE_ADDRESS 0x611744
// Model field: the position (x, height, y). A model keeps its transform at `+0x3c`, and the
// position setter (0x43e450) writes the position at transform `+0x34`; this offset is their sum.
#define MODEL_POSITION 0x70
#define LIST_VTABLE_ADDRESS 0x611af0        // list widget vtable
// The quadtree walk and the subdivision vertices (0x43b290) index the heightmap and the tile
// grid with the shifts and masks in these globals.
#define MAP_SHIFT_ADDRESS 0x66eda0
// Scale factors of the texture coordinates in the tile draw.
#define TEXTURE_U_SCALE_ADDRESS 0x66edcc
#define TEXTURE_V_SCALE_ADDRESS 0x66edd0
#define MENU_FONT_NAME_ADDRESS 0x66faa8              // game string `gfx/font/font_mui.tga`
#define GAME_OPTIONS_POINTER_ADDRESS 0x69b69c        // game options, such as the faction
// The options menu copy exists while the options pages are open (0x420580 creates it, and
// 0x4205e0 frees it).
#define MENU_COPY_POINTER_ADDRESS 0x69c018
// The quadtree walk copies the camera matrix (view `+0x474`) here. It works on row vectors:
// clip point = (x, height, y, 1) * matrix.
#define CAMERA_MATRIX_ADDRESS 0x6ad5a8
#define GRID_SHIFT_ADDRESS 0x6ad670
#define GRID_MASK_ADDRESS 0x6ad674
#define MAP_MASK_ADDRESS 0x6ad67c
// The tile draw takes the fog color from the fog table (256 colors, from renderer slot 21) at
// index round(`[FOG_SCALE_ADDRESS]` * w), at most 255.
#define FOG_SCALE_ADDRESS 0x6ad9ec
#define FOG_TABLE_ADDRESS 0x6ad9f0
// The tile draw projects each clip point to the screen point (X scale * x / w + X offset,
// Y scale * y / w + Y offset).
#define VIEWPORT_Y_OFFSET_ADDRESS 0x6addf0
#define VIEWPORT_Y_SCALE_ADDRESS 0x6addf4
#define VIEWPORT_X_OFFSET_ADDRESS 0x6addf8
#define VIEWPORT_X_SCALE_ADDRESS 0x6addfc
// Pointer to the 256-byte table that converts each color channel in the draws.
#define COLOR_TABLE_POINTER_ADDRESS 0x6ade00
#define BOUND_TEXTURE_ADDRESS 0x6b08d8        // device texture that the texture bind set last
#define MENU_MANAGER_POINTER_ADDRESS 0x6e5610        // menu manager; it owns the menu font cache
#define TILE_NAMES_POINTER_ADDRESS 0x82f4a8          // tile name array of the map

// Menu widget fields.
// The area setter (vtable slot `SET_AREA_SLOT`) takes x, y, width, and height. A width or height
// of `AREA_FROM_CONTENT` is left to the widget. TODO: confirm `AREA_FROM_CONTENT`.
#define SET_AREA_SLOT 4
#define AREA_FROM_CONTENT (-1)
#define SLIDER_BYTES 0x5c            // size of a slider object
#define SLIDER_MIN_VALUE 0x50        // float slider range, for both value types
#define SLIDER_MAX_VALUE 0x54
#define MOVIE_FILE_NAME 0xa0        // movie file name in the movie player

// Fields that a device texture holds and the game texture copies.
#define TEXTURE_WIDTH 0x10
#define TEXTURE_HEIGHT 0x14

// Terrain object fields (settings `+0x850`).
#define TERRAIN_TILE_GRID 4
#define TERRAIN_CLOUD_MAP 0xc        // pointer to 128 x 128 bytes
#define TERRAIN_HEIGHTMAP 0x10
#define TERRAIN_CLOUD_OFFSET 0x28        // int, in 1/256 map cells along map x
#define TERRAIN_ADDED_LIGHT 0x34         // table inside the terrain object
// A map cell is 4 bytes: the height, then the red, green, and blue lightmap bytes. Each cell is
// one terrain vertex, 12.5 m from the next.
#define MAP_SIDE_CELLS 512
#define MAP_CELL_BYTES 4
#define CELL_HEIGHT 0
#define MAP_CELL_METERS 12.5f
#define CLOUD_MAP_SIDE 128
#define CLOUD_MAP_MASK 0x7f             // `CLOUD_MAP_SIDE - 1`, for modulo
#define CLOUD_STEP_SHIFT 8              // cloud offset bits below a whole cell
#define CLOUD_FRACTION_MASK 0xff        // offset steps past a whole cloud map column
#define CLOUD_STEPS_PER_CELL (1 << CLOUD_STEP_SHIFT)

#endif
