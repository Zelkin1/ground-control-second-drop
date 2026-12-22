// This file replaces `malloc`, `calloc`, `realloc`, and `free` in the core DLL with versions that
// use a private Windows heap. The core and the formation code allocate their tables (lanes,
// clearance fields, smoothing buffers) with `new`, which calls `malloc`, and never free most of
// them. The loader destroys this heap after it unloads the core. Without this heap, each reload
// would leave about 15 MB behind in the 32-bit address space of the game. The C runtime functions
// inside msvcrt.dll allocate from a separate heap.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <windows.h>

#include "core.h"

using namespace std;

namespace {

constinit HANDLE CoreHeap = nullptr;


// `getOrCreateHeap` returns the private `heap`, and creates it when it is null, as at the first
// allocation, which can come from the start-up code of the C runtime, before `start_core` runs.
HANDLE getOrCreateHeap(HANDLE &heap) {
    if (!heap)
        heap = HeapCreate(0, 0, 0);
    return heap;
}

}        // --------------------- END namespace ---------------------


// `core::getHeap` returns the private heap for the loader, without creating it.
void *core::getHeap() {
    return CoreHeap;
}


// C linkage makes these functions replace the C runtime ones for the `new` of the core.
extern "C" {

// `malloc` allocates from the private heap, and rounds a request for 0 bytes up to 1 byte, so that
// the caller receives a valid pointer that `free` accepts. It returns `nullptr` without a heap.
void *malloc(size_t size) {
    HANDLE heap = getOrCreateHeap(CoreHeap);
    if (!heap)
        return nullptr;

    void *block = HeapAlloc(heap, 0, max(size, size_t{1}));
    return block;
}


// `calloc` allocates zeroed memory from the private heap, and rounds a total of 0 bytes up to 1,
// as `malloc` does. It returns `nullptr` when the total byte count exceeds `SIZE_MAX`.
void *calloc(size_t count, size_t size) {
    if (size != 0 && count > SIZE_MAX / size)
        return nullptr;
    HANDLE heap = getOrCreateHeap(CoreHeap);
    if (!heap)
        return nullptr;

    void *block = HeapAlloc(heap, HEAP_ZERO_MEMORY, max(count * size, size_t{1}));
    return block;
}


// `realloc` resizes `block` on the private heap, or allocates a block for a null `block`. For a
// `size` of 0, it frees `block`; a failed resize leaves `block` allocated. Both return `nullptr`.
void *realloc(void *block, size_t size) {
    if (!block) {
        void *newBlock = malloc(size);
        return newBlock;
    }

    // A block from `malloc` or `calloc` means that the private heap exists.
    if (size == 0) {
        HeapFree(CoreHeap, 0, block);
        return nullptr;
    }
    void *resizedBlock = HeapReAlloc(CoreHeap, 0, block, size);
    return resizedBlock;
}


// `free` returns `block` to the private heap and ignores `nullptr`, as the C standard requires.
void free(void *block) {
    if (block)
        HeapFree(CoreHeap, 0, block);
}
}
