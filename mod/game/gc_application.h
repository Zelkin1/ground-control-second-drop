#ifndef GC_APPLICATION_H
#define GC_APPLICATION_H

// This header holds the gc.exe 1.0.1.1 build timestamp, the addresses of the window, frame,
// logger, memory and string functions, the settings block offsets, and the layout of the game
// lists and vectors. Offsets are in bytes from the object start. docs/game/application.md
// describes them. Each `*_STOLEN_BYTES` value is the length of the whole instructions at the
// start of a hooked function that the hook moves to its trampoline.

#include "game_object.h"

// `GC_EXE_TIMESTAMP` is the `TimeDateStamp` in the PE file header of gc.exe 1.0.1.1, and the GOG
// and Steam copies have the same value. The addresses in the gc_*.h headers hold only for that
// build; exe_check.c compares this value with the running gc.exe.
#define GC_EXE_TIMESTAMP 0x3a19640b

// Game functions. The window procedure (0x403280) belongs to the game window, and
// `CD3duContext::UpdateFrame` (0x4085c4) runs once per shown frame, before the picture goes to
// the screen. The game logger starts at 0x4e13c0. `operator new` (0x5e89be) and
// `operator delete` (0x5e89e7) use the heap of the game's C runtime. An object that game code
// later frees must come from `operator new`; otherwise, the game would free memory of another
// heap. The game string class has a constructor (0x5e8599), a destructor (0x5e852b), and an
// assignment (0x5e8668, thiscall: string, text).
#define WINDOW_PROC_ADDRESS 0x403280
#define WINDOW_PROC_STOLEN_BYTES 8
#define UPDATE_FRAME_ADDRESS 0x4085c4
#define UPDATE_FRAME_STOLEN_BYTES 5
#define LOGGER_ADDRESS 0x4e13c0
#define STRING_DESTROY_ADDRESS 0x5e852b
#define STRING_CONSTRUCT_ADDRESS 0x5e8599
#define STRING_ASSIGN_ADDRESS 0x5e8668
#define GAME_NEW_ADDRESS 0x5e89be
#define GAME_DELETE_ADDRESS 0x5e89e7

// Game globals: the import table slot of `CreateFileA`, the pointer to the application object,
// and the float duration of the current game frame. The application object plays the start-up
// movies.
#define CREATE_FILE_IMPORT_ADDRESS 0x60d124
#define APP_POINTER_ADDRESS 0x6997cc
#define GAME_FRAME_SECONDS_ADDRESS 0x82f5cc

// The global pointer at `SETTINGS_POINTER_ADDRESS` leads to the settings block. The block
// holds the timing values, the video settings and the draw queues. The game clock and the frame
// time are doubles in seconds, and the game time step is 0 while the game is paused. The menu
// origin is the top left corner of the 640x480 menu pages on the layout, as floats. The terrain
// draw fills the static model list of the frame from the static model quadtree, and it uses the
// world color table.
#define SETTINGS_POINTER_ADDRESS 0x6a8094
#define SETTINGS_GAME_CLOCK 0x198
#define SETTINGS_TIME_STEP 0x1a0
#define SETTINGS_FRAME_SECONDS 0x1a8
#define SETTINGS_WORLD_COLOR_TABLE 0x5c0
#define SETTINGS_IS_CLOUD_ON 0x7e4        // byte, nonzero with cloud shadows on
#define SETTINGS_MENU_ORIGIN_X 0x82c
#define SETTINGS_MENU_ORIGIN_Y 0x830
#define SETTINGS_TERRAIN 0x850        // terrain object
#define SETTINGS_STATIC_MODEL_COUNT 0x8f0
#define SETTINGS_STATIC_MODELS 0x8f8

// Node of a game linked list: the stored object and the next node.
#define NODE_OBJECT 0
#define NODE_NEXT 4

// Game vector: a pointer to the first entry of an array, and a pointer just past its last entry.
#define VECTOR_BEGIN 0x00
#define VECTOR_END 0x0c

// Game string object, built and freed only through the game string functions.
typedef struct {
    char *text;
} GameString;

typedef void *(*GameNewFunction)(unsigned size);
typedef void(THISCALL *StringConstructFunction)(GameString *string, const char *text);
typedef void(THISCALL *StringDestroyFunction)(GameString *string);


// `gc_make_game_string` builds a game string that holds a copy of `text`. The caller frees it with
// `gc_free_game_string`, unless a game function takes it over.
static inline void gc_make_game_string(GameString *string, const char *text) {
    ((StringConstructFunction)STRING_CONSTRUCT_ADDRESS)(string, text);
}


// `gc_free_game_string` frees a string built by `gc_make_game_string`.
static inline void gc_free_game_string(GameString *string) {
    ((StringDestroyFunction)STRING_DESTROY_ADDRESS)(string);
}


// `gc_get_game_clock` returns the game clock in seconds.
static inline double gc_get_game_clock(void) {
    const void *settings = gc_read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    return gc_read_double(settings, SETTINGS_GAME_CLOCK);
}

#endif
