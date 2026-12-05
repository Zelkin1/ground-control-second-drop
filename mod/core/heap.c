// This file replaces `malloc`, `calloc`, `realloc` and `free` in the core DLL with versions that
// use a private Windows heap. The core and the formation code allocate their tables (lanes,
// clearance fields, smoothing buffers) with `malloc` and never free most of them. The loader
// destroys this heap after it unloads the core; without it, each reload would leave about 15 MB
// behind in the 32-bit address space of the game. The C runtime functions inside msvcrt.dll
// keep their own heap.
#include <stddef.h>
#include <windows.h>

#include "core.h"

static HANDLE core_heap;


// `get_heap` returns the private heap, and creates it at the first allocation. That allocation
// can come from the start-up code of the C runtime, before `start_core` runs.
static HANDLE get_heap(void) {
    if (!core_heap)
        core_heap = HeapCreate(0, 0, 0);
    return core_heap;
}


// `core_get_heap` returns the private heap for the loader, without creating it.
void *core_get_heap(void) {
    return core_heap;
}


// `malloc` allocates from the private heap. A request for 0 bytes is rounded up to 1 byte; the
// caller still gets a valid pointer that `free` accepts.
void *malloc(size_t size) {
    return HeapAlloc(get_heap(), 0, size ? size : 1);
}


// `calloc` allocates zeroed memory from the private heap, and rounds a total of 0 bytes up to 1,
// as `malloc` does.
void *calloc(size_t count, size_t size) {
    size_t byte_count = count * size;
    return HeapAlloc(get_heap(), HEAP_ZERO_MEMORY, byte_count ? byte_count : 1);
}


// `realloc` resizes `block` on the private heap. A NULL `block` gets a new allocation, and a
// size of 0 frees `block` and returns NULL. When resizing fails, `HeapReAlloc` returns NULL and
// keeps `block`.
void *realloc(void *block, size_t size) {
    if (!block)
        return malloc(size);
    if (size == 0) {
        HeapFree(get_heap(), 0, block);
        return NULL;
    }
    return HeapReAlloc(get_heap(), 0, block, size);
}


// `free` returns `block` to the private heap and ignores NULL, as the C standard requires.
void free(void *block) {
    if (block)
        HeapFree(get_heap(), 0, block);
}
