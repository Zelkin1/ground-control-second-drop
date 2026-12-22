// game_image.cpp maps the real gc.exe into the memory of the simulator, at the image base of the
// exe. The simulator then calls game functions, such as the path search, directly.

#include "simulator.h"
#include "gc_application.h"
#include "gc_path_search.h"

#include <cstdio>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <vector>
#include <windows.h>

using namespace std;

namespace {

// Image base from the gc.exe PE header, and game addresses found in the disassembly of gc.exe.
// Expand is the game function that expands the nodes of a path search.
constexpr uint32_t gcBase = 0x400000u;        // image base of gc.exe
// Bit of the one-time guard of the `atexit` call in Expand (`gc::expandGuardAddress`).
constexpr int expandGuardBit = 1;        // set: the `atexit` call is done
// Byte offsets in the headers of a 32-bit PE (Portable Executable) file, from the PE format.
constexpr int dosNtHeaderOffset = 0x3c;              // `e_lfanew`: file offset of NT headers
constexpr int ntSectionCount = 6;                    // `NumberOfSections`
constexpr int ntOptionalHeaderSize = 20;             // `SizeOfOptionalHeader`
constexpr int ntOptionalHeader = 24;                 // start of the optional header
constexpr int optionalImageBase = 28;                // `ImageBase`
constexpr int optionalImageSize = 56;                // `SizeOfImage`
constexpr int optionalHeadersSize = 60;              // `SizeOfHeaders`
constexpr int sectionHeaderSize = 40;                // bytes per section table entry
constexpr int sectionVirtualAddress = 12;            // `VirtualAddress`, relative to the base
constexpr int sectionRawSize = 16;                   // `SizeOfRawData`
constexpr int sectionRawOffset = 20;                 // `PointerToRawData`
constexpr int x86JmpRel32 = 0xe9;                    // opcode of `jmp rel32`
constexpr int x86JmpOffsetIndex = 1;                 // position of the 32-bit jump offset
constexpr int x86JmpRel32Size = 5;                   // the offset counts from this end
constexpr int x86Ret = 0xc3;                         // opcode of `ret`
constexpr int gameImageSpaceBytes = 0xd00000;        // TODO: confirm how this size was chosen
constexpr int pageBytes = 4096;

// .bss space over the gc.exe image: build.sh links sim.exe at 0x10000 with this file first.
// TODO: confirm why the page alignment is needed.
uint8_t game_image_space[gameImageSpaceBytes] __attribute__((aligned(pageBytes)));


// `allocateGameMemory` replaces the game's `operator new`, and returns `nullptr` when memory runs
// out.
void *allocateGameMemory(unsigned count) {
    return ::operator new(count, nothrow);
}


// `freeGameMemory` replaces the game's `operator delete`.
void freeGameMemory(void *p_Pointer) {
    ::operator delete(p_Pointer);
}


// `writeJump` redirects the game function at `address` to `jumpTarget` with a `jmp rel32`. The
// game function type `Function` makes the compiler reject a `jumpTarget` of another signature.
template <typename Function> void writeJump(uint32_t address, Function jumpTarget) {
    uint8_t *p_Code = reinterpret_cast<uint8_t *>(address);
    uint32_t next_instruction = address + x86JmpRel32Size;
    int32_t offset =
        static_cast<int32_t>(reinterpret_cast<uint32_t>(jumpTarget) - next_instruction);
    p_Code[0] = x86JmpRel32;

    // The offset after the opcode is not 4-byte aligned, which a store through `int32_t *` needs.
    memcpy(&p_Code[x86JmpOffsetIndex], &offset, sizeof offset);
}


// `getImageAddress` converts an address relative to the gc.exe image base, as the PE headers
// store it, into a pointer into the mapped image.
void *getImageAddress(uint32_t relative_address) {
    return reinterpret_cast<void *>(gcBase + relative_address);
}


// `mapImage` copies the gc.exe headers and sections in `file_bytes` to their addresses at
// `gcBase` and returns the image size; none means bad bounds, another base, or short `reserved`.
optional<uint32_t> mapImage(span<const uint8_t> file_bytes, span<const uint8_t> reserved) {

    int64_t file_size = ssize(file_bytes);
    int64_t nt_offset_end = dosNtHeaderOffset + static_cast<int64_t>(sizeof(uint32_t));
    if (nt_offset_end > file_size)
        return nullopt;
    int64_t nt_offset = gc::readU32(file_bytes.data(), dosNtHeaderOffset);
    int64_t optional_end = ntOptionalHeader + optionalHeadersSize + sizeof(uint32_t);
    if (nt_offset + optional_end > file_size)
        return nullopt;
    const uint8_t *p_Header = &file_bytes[static_cast<size_t>(nt_offset)];
    int section_count = gc::readU16(p_Header, ntSectionCount);
    int optional_size = gc::readU16(p_Header, ntOptionalHeaderSize);
    const uint8_t *p_OptionalHeader = &p_Header[ntOptionalHeader];
    uint32_t image_base = gc::readU32(p_OptionalHeader, optionalImageBase);
    uint32_t image_size = gc::readU32(p_OptionalHeader, optionalImageSize);
    int64_t headers_size = gc::readU32(p_OptionalHeader, optionalHeadersSize);
    int64_t section_table_offset = nt_offset + ntOptionalHeader + optional_size;
    int64_t size = int64_t{section_count} * sectionHeaderSize;
    bool are_headers_inside = headers_size <= file_size && headers_size <= image_size &&
                              section_table_offset + size <= file_size;
    if (!are_headers_inside) {
        fprintf(stderr, "cannot map gc.exe: headers outside the file\n");
        return nullopt;
    }
    // The image must sit at its own base: `mapImage` applies no relocations. It does not fill in
    // the import table either. TODO: confirm that the called game functions use no imports.
    uint32_t reserved_start = reinterpret_cast<uint32_t>(reserved.data());
    uint32_t reserved_end = reserved_start + reserved.size();
    bool is_at_base = image_base == gcBase;
    bool is_covered = reserved_start <= gcBase && reserved_end >= gcBase + image_size;
    if (!is_at_base || !is_covered) {
        fprintf(stderr, "cannot map gc.exe: base %08x size %08x, reserved %08x..%08x\n",
                image_base, image_size, reserved_start, reserved_end);
        return nullopt;
    }
    // The .bss is not executable by default; the game code needs it to be.
    DWORD old_protection;
    void *p_ImageStart = getImageAddress(0);
    VirtualProtect(p_ImageStart, image_size, PAGE_EXECUTE_READWRITE, &old_protection);
    memcpy(p_ImageStart, file_bytes.data(), static_cast<size_t>(headers_size));

    // The section table follows the optional header. Section bytes past the raw data stay zero
    // in the .bss, as the Windows loader would leave them.
    const uint8_t *p_Table = &p_OptionalHeader[optional_size];
    for (int i = 0; i < section_count; i++) {
        const uint8_t *p_Section = &p_Table[i * sectionHeaderSize];
        uint32_t virtual_address = gc::readU32(p_Section, sectionVirtualAddress);
        int64_t raw_size = gc::readU32(p_Section, sectionRawSize);
        int64_t raw_offset = gc::readU32(p_Section, sectionRawOffset);
        bool is_section_inside =
            raw_offset + raw_size <= file_size && virtual_address + raw_size <= image_size;
        if (!is_section_inside) {
            fprintf(stderr, "cannot map gc.exe: section %d outside the file\n", i);
            return nullopt;
        }
        memcpy(getImageAddress(virtual_address), &file_bytes[static_cast<size_t>(raw_offset)],
               static_cast<size_t>(raw_size));
    }
    return image_size;
}

}        // --------------------- END namespace ---------------------


// `gc::load` reads the whole gc.exe file into a temporary buffer and maps it with `mapImage`.
// It then patches the game code and runs the game's static initializer, before any game call.
bool gc::load(const char *p_Path) {
    // Read the whole file.
    FILE *p_File = fopen(p_Path, "rb");
    if (!p_File) {
        fprintf(stderr, "cannot open %s\n", p_Path);
        return false;
    }
    fseek(p_File, 0, SEEK_END);
    long file_size = ftell(p_File);
    fseek(p_File, 0, SEEK_SET);
    vector<uint8_t> bytes(file_size > 0 ? static_cast<size_t>(file_size) : 0);
    size_t count = fread(bytes.data(), 1, bytes.size(), p_File);
    fclose(p_File);
    if (bytes.empty() || count != bytes.size()) {
        fprintf(stderr, "cannot read %s\n", p_Path);
        return false;
    }
    optional<uint32_t> image_size = mapImage(bytes, game_image_space);
    if (!image_size)
        return false;

    // Patches before any game code runs: game allocations go to the C heap, the logger returns
    // at once, and Expand skips its one-time `atexit` call. TODO: confirm why each is needed.
    writeJump<gc::GameNewFunction>(gc::gameNewAddress, allocateGameMemory);
    writeJump<gc::GameDeleteFunction>(gc::gameDeleteAddress, freeGameMemory);
    *reinterpret_cast<uint8_t *>(gc::loggerAddress) = x86Ret;
    *reinterpret_cast<uint8_t *>(gc::expandGuardAddress) |= expandGuardBit;

    // The static initializer sets the inverse cell size (0x82f4ec). The raycast, the cell
    // lookup, and the search read it. Without it, every position would fall in cell 0.
    reinterpret_cast<void (*)()>(gc::staticInitializerAddress)();

    // Windows asks for an instruction cache flush after code is written to memory.
    FlushInstructionCache(GetCurrentProcess(), getImageAddress(0), *image_size);
    return true;
}
