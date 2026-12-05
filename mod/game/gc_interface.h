#ifndef GC_INTERFACE_H
#define GC_INTERFACE_H

// This header holds the gc.exe 1.0.1.1 addresses of the in-game interface functions and
// globals, and the field offsets in the interface object and the minimap. Offsets are in bytes
// from the object start. docs/game/interface.md and drawing.md describe them. Each
// `*_STOLEN_BYTES` value is the length of the whole instructions at the start of a hooked
// function that the hook moves to its trampoline.

// Interface functions. The order markers are the destination markers of the order preview.
#define SELECT_SQUADS_ADDRESS 0x4aee70        // `Ingameinterface::SelectSquads`
#define PICK_NEAREST_ADDRESS 0x4af660         // entity nearest the cursor, within a radius
#define PICK_NEAREST_STOLEN_BYTES 7
#define SET_CURSOR_ENTITY_ADDRESS 0x4af810        // setter of `INTERFACE_CURSOR_ENTITY`
#define GROUP_POSITIONS_ADDRESS 0x4b1020          // `CalculateSquadFormationPoints`
#define GROUP_POSITIONS_STOLEN_BYTES 7
#define WIDGET_UPDATE_ADDRESS 0x4b1f10        // updates the widgets each frame
#define WIDGET_UPDATE_STOLEN_BYTES 7
#define ORDER_BUILDER_ADDRESS 0x4b6f90        // turns an order click into an order
#define ORDER_BUILDER_STOLEN_BYTES 7
#define SELECT_GROUP_ADDRESS 0x4b8520        // selects group 0 to 9
#define SELECT_GROUP_STOLEN_BYTES 6
#define PLACE_COUNTDOWN_ADDRESS 0x4b8b90        // moves the countdown widget
#define CURSOR_UPDATE_ADDRESS 0x4c2690          // sets the cursor shape and the cursor point
#define CURSOR_UPDATE_STOLEN_BYTES 7
#define ADD_ANNOUNCEMENT_ADDRESS 0x4c2f50           // queues a voice announcement
#define MARKER_SET_TEXTURE_ADDRESS 0x4c35b0         // order marker texture setter
#define MARKER_SET_POSITION_ADDRESS 0x4c3600        // order marker position setter
#define SET_SELECTED_ADDRESS 0x4c6870               // `CL_Squad::SetSelected`
#define MARKER_CONSTRUCT_ADDRESS 0x4c73d0           // order marker constructor
#define MARKER_DRAW_ADDRESS 0x4c7470                // order marker draw
#define MINIMAP_WIDTH_ADDRESS 0x4c8ea0              // minimap width of a state
#define MINIMAP_HEIGHT_ADDRESS 0x4c8eb0             // minimap height of a state
#define MINIMAP_POSITION_ADDRESS 0x4c8ec0           // minimap position of a state
#define DRAW_MINIMAP_ADDRESS 0x4c92f0
#define DRAW_MINIMAP_STOLEN_BYTES 6
#define BASE_SET_POSITION_ADDRESS 0x4cc850        // widget position setter; only stores it
#define NORMAL_MODE_INPUT_ADDRESS 0x4d04b0        // runs the view mouse and key handlers
#define NORMAL_MODE_INPUT_STOLEN_BYTES 6
#define NORMAL_MODE_KEYS_ADDRESS 0x4d04d0        // normal mode key handler
#define VIEW_MOUSE_ADDRESS 0x4d09f0              // mouse handler of the 3D view
#define VIEW_MOUSE_STOLEN_BYTES 7
#define NORMAL_MODE_EVENTS_ADDRESS 0x4d0f70        // normal mode widget event handler
#define NORMAL_MODE_EVENTS_STOLEN_BYTES 7

// Interface globals. `LEFT_CLICK_MOVEMENT_ADDRESS` holds the 32-bit console variable
// `leftclickmovement`. It is nonzero when a left click on the ground moves the selection. The
// five script flags from `CAMERA_MOVE_ALLOWED_ADDRESS` are bytes. The mission scripts set them
// with `EnableCameraMovement`, `EnableXRotation`, `EnableYRotation`, `EnableTrackSquad` and
// `EnableSelect`. The table at `SELECTABLE_SQUADS_ADDRESS` holds one byte per squad number. The
// group and click selections select a squad only when its byte is set. TODO: confirm the byte
// meaning.
#define LEFT_CLICK_MOVEMENT_ADDRESS 0x67773c
#define CAMERA_MOVE_ALLOWED_ADDRESS 0x67d0c4
#define PITCH_ALLOWED_ADDRESS 0x67d0c5
#define YAW_ALLOWED_ADDRESS 0x67d0c6
#define SQUAD_TRACKING_ALLOWED_ADDRESS 0x67d0c7
#define SELECT_ALLOWED_ADDRESS 0x67d0c8
#define EXTRA_BUTTON_OFFSETS_ADDRESS 0x6e61e0        // int pairs: x from the right edge, then y
#define CURSOR_POINT_ADDRESS 0x6e7748                // ground point under the cursor: x, height, y
#define RING_SHAPE_POINTER_ADDRESS 0x6e7770          // ring shape of the order markers
#define MINIMAP_SIZES_ADDRESS 0x6eb028               // float width and height per minimap state
#define SELECTABLE_SQUADS_ADDRESS 0x6eb09c

// Interface fields. `INTERFACE_SQUAD_LIST` is the linked list of the player's client squads, and
// `INTERFACE_CURSOR_ENTITY` the 16-bit id of the entity under the cursor, `NO_ENTITY` for none.
// The player object holds the team byte of the player at `PLAYER_TEAM`.
#define INTERFACE_SQUAD_LIST 0x1a4
#define INTERFACE_PLAYER 0x1b8
#define PLAYER_TEAM 0xd
#define INTERFACE_CAMERA 0x1c4
#define INTERFACE_MINIMAP 0x8e0
#define INTERFACE_CURSOR_ENTITY 0x9e4

// The minimap shows a square of the map. Its corner of smallest map x and y and its side are
// floats in meters. Its state is 0 for the small map and 1 for the large map.
#define MINIMAP_LEFT 0x24
#define MINIMAP_BOTTOM 0x28
#define MINIMAP_SIDE 0x2c
#define MINIMAP_STATE 0x40

#define ALL_SQUADS (-1)              // squad number that selects every squad with members
#define CURSOR_SHAPE_GUARD 12        // cursor shape `mouseguard`

#endif
