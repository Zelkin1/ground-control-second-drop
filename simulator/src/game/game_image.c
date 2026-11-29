// game_image.c maps the real gc.exe into the memory of the simulator, at the image base of the
// exe. The simulator then calls game functions, such as the path search, directly.

#include "game.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

// Image base from the gc.exe PE header, and game addresses found in the disassembly of gc.exe.
// Expand is the game function that expands the nodes of a path search.
#define GC_BASE 0x400000u                               // image base of gc.exe
#define GC_LOGGER ((uint8_t *)0x4e13c0)                 // start of the game logger function
#define GC_EXPAND_GUARD ((uint8_t *)0x82f4e8)           // one-time guard of the `atexit` in Expand
#define EXPAND_GUARD_BIT 1                              // set: the `atexit` call is done
#define GC_STATIC_INITIALIZER ((void (*)(void))0x4e8130) // static initializer of the game

// Byte offsets in the headers of a 32-bit PE (Portable Executable) file, from the PE format.
#define DOS_NT_HEADER_OFFSET 0x3c                       // `e_lfanew`: file offset of NT headers
#define NT_SECTION_COUNT 6                              // `NumberOfSections`
#define NT_OPTIONAL_HEADER_SIZE 20                      // `SizeOfOptionalHeader`
#define NT_OPTIONAL_HEADER 24                           // start of the optional header
#define OPTIONAL_IMAGE_BASE 28                          // `ImageBase`
#define OPTIONAL_IMAGE_SIZE 56                          // `SizeOfImage`
#define OPTIONAL_HEADERS_SIZE 60                        // `SizeOfHeaders`
#define SECTION_HEADER_SIZE 40                          // bytes per section table entry
#define SECTION_VIRTUAL_ADDRESS 12                      // `VirtualAddress`, relative to the base
#define SECTION_RAW_SIZE 16                             // `SizeOfRawData`
#define SECTION_RAW_OFFSET 20                           // `PointerToRawData`

#define X86_JMP_REL32 0xe9                              // opcode of `jmp rel32`
#define X86_JMP_OFFSET_INDEX 1                          // position of the 32-bit jump offset
#define X86_JMP_REL32_SIZE 5                            // the offset counts from this end
#define X86_RET 0xc3                                    // opcode of `ret`

#define GAME_IMAGE_SPACE_BYTES 0xd00000                 // TODO: confirm how this size was chosen
#define PAGE_BYTES 4096

// Space in the .bss of sim.exe that must cover the address range of the gc.exe image. build.sh
// links sim.exe at 0x10000 and lists this file first, which places the array across 0x400000.
// TODO: confirm why the page alignment is needed.
static uint8_t game_image_space[GAME_IMAGE_SPACE_BYTES] __attribute__((aligned(PAGE_BYTES)));


// allocate_game_memory replaces the game's `operator new`. A request for 0 bytes gets 1 byte:
// `operator new` must return a valid pointer even then, and malloc(0) may return NULL.
static void *allocate_game_memory(unsigned byte_count) {
    return malloc(byte_count ? byte_count : 1);
}


// free_game_memory replaces the game's `operator delete`.
static void free_game_memory(void *pointer) {
    free(pointer);
}


// write_jump overwrites the code at `address` with a `jmp rel32` to `target`. It redirects a
// game function to a simulator function.
static void write_jump(uint32_t address, const void *target) {
    uint8_t *code = (uint8_t *)address;
    uint32_t next_instruction = address + X86_JMP_REL32_SIZE;
    int32_t offset = (int32_t)((uint32_t)target - next_instruction);
    code[0] = X86_JMP_REL32;
    *(int32_t *)&code[X86_JMP_OFFSET_INDEX] = offset;
}


// read_u16 reads the little-endian 16-bit value at `offset` in `bytes`.
static uint16_t read_u16(const uint8_t *bytes, uint32_t offset) {
    return *(const uint16_t *)&bytes[offset];
}


// read_u32 reads the little-endian 32-bit value at `offset` in `bytes`.
static uint32_t read_u32(const uint8_t *bytes, uint32_t offset) {
    return *(const uint32_t *)&bytes[offset];
}


// get_image_address converts an address relative to the gc.exe image base, as the PE headers
// store it, into a pointer into the mapped image.
static void *get_image_address(uint32_t relative_address) {
    return (void *)(GC_BASE + relative_address);
}


// map_image copies the headers and sections of the gc.exe file in `file_bytes` to their
// addresses at `GC_BASE`, and stores the image size in `image_size`. It returns false when the
// exe uses another base, or when `game_image_space` does not cover the image.
static bool map_image(const uint8_t *file_bytes, uint32_t *image_size) {
    uint32_t nt_offset = read_u32(file_bytes, DOS_NT_HEADER_OFFSET);
    const uint8_t *nt_header = &file_bytes[nt_offset];
    uint16_t section_count = read_u16(nt_header, NT_SECTION_COUNT);
    uint16_t optional_size = read_u16(nt_header, NT_OPTIONAL_HEADER_SIZE);
    const uint8_t *optional_header = &nt_header[NT_OPTIONAL_HEADER];
    uint32_t image_base = read_u32(optional_header, OPTIONAL_IMAGE_BASE);
    *image_size = read_u32(optional_header, OPTIONAL_IMAGE_SIZE);
    uint32_t headers_size = read_u32(optional_header, OPTIONAL_HEADERS_SIZE);

    // The image must sit at its own base: map_image() applies no relocations. It does not fill in
    // the import table either. TODO: confirm that the called game functions use no imports.
    uint32_t reserved_start = (uint32_t)game_image_space;
    uint32_t reserved_end = reserved_start + sizeof game_image_space;
    bool is_at_base = image_base == GC_BASE;
    bool is_covered = reserved_start <= GC_BASE && reserved_end >= GC_BASE + *image_size;
    if (!is_at_base || !is_covered) {
        fprintf(stderr, "cannot map gc.exe: base %08x size %08x, reserved %08x..%08x\n",
                image_base, *image_size, reserved_start, reserved_end);
        return false;
    }

    // The .bss is not executable by default; the game code needs it to be.
    DWORD old_protection;
    void *image_start = get_image_address(0);
    VirtualProtect(image_start, *image_size, PAGE_EXECUTE_READWRITE, &old_protection);
    memcpy(image_start, file_bytes, headers_size);

    // The section table follows the optional header. Section bytes past the raw data stay zero
    // in the .bss, as the Windows loader would leave them.
    const uint8_t *section_table = &optional_header[optional_size];
    for (int section_index = 0; section_index < section_count; section_index++) {
        const uint8_t *section = &section_table[section_index * SECTION_HEADER_SIZE];
        uint32_t virtual_address = read_u32(section, SECTION_VIRTUAL_ADDRESS);
        uint32_t raw_size = read_u32(section, SECTION_RAW_SIZE);
        uint32_t raw_offset = read_u32(section, SECTION_RAW_OFFSET);
        memcpy(get_image_address(virtual_address), &file_bytes[raw_offset], raw_size);
    }
    return true;
}


// gc_load maps the gc.exe at `exe_path` into memory and prepares it for calls from the
// simulator. It returns false when the file cannot be read or mapped.
bool gc_load(const char *exe_path) {
    // Read the whole file.
    FILE *file = fopen(exe_path, "rb");
    if (!file) {
        fprintf(stderr, "cannot open %s\n", exe_path);
        return false;
    }
    fseek(file, 0, SEEK_END);
    long file_size = ftell(file);
    fseek(file, 0, SEEK_SET);
    uint8_t *bytes = malloc(file_size);
    if (fread(bytes, 1, file_size, file) != (size_t)file_size) {
        fclose(file);
        return false;
    }
    fclose(file);

    // The file bytes are no longer needed once the image is mapped.
    uint32_t image_size;
    bool is_mapped = map_image(bytes, &image_size);
    free(bytes);
    if (!is_mapped)
        return false;

    // Patches before any game code runs: game allocations go to the C heap, the logger returns
    // at once, and Expand skips its one-time `atexit` call. TODO: confirm why each is needed.
    write_jump(GC_OPERATOR_NEW, (const void *)allocate_game_memory);
    write_jump(GC_OPERATOR_DELETE, (const void *)free_game_memory);
    *GC_LOGGER = X86_RET;
    *GC_EXPAND_GUARD |= EXPAND_GUARD_BIT;

    // The static initializer sets the inverse cell size (0x82f4ec), which the raycast, the cell
    // lookup, and the search read. Without it, every position would fall in cell 0.
    GC_STATIC_INITIALIZER();

    // Windows asks for an instruction cache flush after code is written to memory.
    FlushInstructionCache(GetCurrentProcess(), get_image_address(0), image_size);
    return true;
}
