// Addresses in gc.exe of the game functions that move units, found by reverse engineering. Each
// `*_STOLEN_BYTES` count is the length of the whole instructions at the function start that a
// hook overwrites, read from the disassembly; a wrong count would cut an instruction.

#ifndef GC_MOVEMENT_H
#define GC_MOVEMENT_H

#define CALCULATE_FORMATION_POINTS_ADDRESS 0x4e7be0        // formation layout, a plain function
// Mover tick (slot 0 of the mover vtable 0x613498), once per unit per game tick.
#define MOVER_TICK_ADDRESS 0x50e5b0
#define MOVER_TICK_STOLEN_BYTES 7
#define STOP_MOVER_ADDRESS 0x50e690        // stops a mover at a given point
#define SET_MOVE_ADDRESS 0x50e7e0          // `Mover::SetMove`, after a move order
#define SET_MOVE_STOLEN_BYTES 7
// Replaces the mover velocity with the pending one.
#define APPLY_PENDING_VELOCITY_ADDRESS 0x50ee80
// Physics step after each move: pushes the unit out of the unit bodies it overlaps.
#define PHYSICS_ADDRESS 0x510b20
#define PHYSICS_STOLEN_BYTES 6
#define HOVER_MOVER_TICK_ADDRESS 0x513f50        // tick in the hover mover vtable (0x61353c)
#define HOVER_MOVER_TICK_STOLEN_BYTES 6

#endif
