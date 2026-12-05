// Addresses in gc.exe of the game camera functions and data, found by reverse engineering. Each
// `*_STOLEN_BYTES` count is the length of the whole instructions at the function start that a
// hook overwrites, read from the disassembly; a wrong count would cut an instruction.

#ifndef GC_CAMERA_H
#define GC_CAMERA_H

#define SET_VIEWPORT_ADDRESS 0x436640        // camera: x, y, width, height as floats
// The free camera and the camera target setter move the camera without turning or zooming it.
// The game calls them with the same flags when the player clicks an object in a side panel list.
#define FREE_CAMERA_ADDRESS 0x4aee50
#define KEY_CAMERA_ADDRESS 0x4b0060        // camera keys and mouse wheel zoom
#define KEY_CAMERA_STOLEN_BYTES 6
#define BORDER_ROTATION_ADDRESS 0x4b6a80        // turns the camera at the screen borders
#define BORDER_ROTATION_STOLEN_BYTES 7
#define CAMERA_UPDATE_ADDRESS 0x4c09d0        // thiscall on the interface camera
#define CAMERA_UPDATE_STOLEN_BYTES 6
#define SET_CAMERA_TARGET_ADDRESS 0x4c0d00
#define TURN_PITCH_ADDRESS 0x4c2330        // tilts the camera up or down
#define TURN_YAW_ADDRESS 0x4c23b0          // turns the camera around the vertical axis
// Border rotation rates (angle per second), from the rotation speed option of the game.
#define YAW_RATE_ADDRESS 0x6e6138
#define PITCH_RATE_ADDRESS 0x6e613c

#endif
