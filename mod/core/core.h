// This header declares the core services that the mod features use besides the hooks: the core
// heap and the writes over gc.exe code.

#ifndef CORE_H
#define CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// `core_get_heap` returns the private heap that holds all core allocations, or NULL when the core
// never allocated. It does not create the heap. The loader destroys this heap after it unloads
// the core.
void *core_get_heap(void);

// `core_write_game_code` copies `byte_count` bytes from `bytes` over the gc.exe code at `address`,
// and returns false if the code pages could not be made writable.
bool core_write_game_code(uintptr_t address, const uint8_t *bytes, size_t byte_count);

#endif
