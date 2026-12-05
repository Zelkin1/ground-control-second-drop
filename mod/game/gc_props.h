#ifndef GC_PROPS_H
#define GC_PROPS_H

// The addresses and offsets below are functions and data of gc.exe for the mission prop list,
// found by reverse engineering it and described in docs/game/drawing.md ("Props").

#include "game_object.h"

// The prop list load (cdecl: pointer to the file name string; returns a bool in `AL`) reads the
// `<mission>.PRP` file once per mission, in the world load. The stolen bytes are `push -1;
// push imm32`.
#define LOAD_PROP_LIST_ADDRESS 0x4e5cb0
#define LOAD_PROP_LIST_STOLEN_BYTES 7

// Globals of the doubly linked prop list: the first node, the last node, and the node count.
#define PROP_LIST_HEAD_ADDRESS 0x72b490
#define PROP_LIST_TAIL_ADDRESS 0x72b498
#define PROP_LIST_COUNT_ADDRESS 0x72b49c

// Offsets in a 12-byte list node from `operator new`.
#define PROP_NODE_RECORD 0                   // pointer to the prop record
#define PROP_NODE_NEXT 4                     // next node, or null at the last node
#define PROP_NODE_PREVIOUS 8                 // previous node, or null at the first node

// Offsets in a 0x28-byte prop record.
#define PROP_NAME 0                          // model name (game string)
#define PROP_COLLISION_TYPE 4                // one of the `PROP_COLLISION_*` values
#define PROP_RADIUS 8                        // collision radius of a `Single` prop
#define PROP_BOX_SIZE_X 0x10                 // box size along map x of a `Box` prop
#define PROP_BOX_SIZE_Y 0x14                 // box size along map y of a `Box` prop
#define PROP_X 0x18                          // map x of the prop position
#define PROP_Y 0x20                          // map y of the prop position

// Collision types of the `.PRP` file: none, one collision object with a radius and a height, or
// one box without rotation.
#define PROP_COLLISION_NONE 0
#define PROP_COLLISION_SINGLE 1
#define PROP_COLLISION_BOX 2

#endif
