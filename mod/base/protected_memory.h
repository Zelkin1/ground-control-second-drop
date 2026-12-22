// This header gives every area of the mod, the loader included, the functions that write to
// memory pages that are not writable by default, such as program code, vtables, and import tables.
#pragma once

#include <cstring>
#include <type_traits>
#include <windows.h>

namespace memory {

// `memory::writeProtected` copies `count` bytes from `source` to `target`, then restores the
// page protection. It returns false and changes nothing when the pages cannot be made writable.
[[nodiscard]] inline bool writeProtected(void *target, const void *source, int count) {
    DWORD oldProtection;
    SIZE_T size = static_cast<SIZE_T>(count);
    if (VirtualProtect(target, size, PAGE_EXECUTE_READWRITE, &oldProtection) == 0)
        return false;

    std::memcpy(target, source, size);

    // A failed restore would only leave the pages writable, so that its result is not checked.
    VirtualProtect(target, size, oldProtection, &oldProtection);

    // When the bytes are code, the processor could otherwise still run the replaced instructions.
    FlushInstructionCache(GetCurrentProcess(), target, size);
    return true;
}

// `memory::writeFunctionPointer` writes `newFunction` into the protected slot `slot`, such as
// a vtable entry or an import table slot, and returns false when the slot cannot be made writable.
template <typename Function>
[[nodiscard]] bool writeFunctionPointer(void **slot, std::type_identity_t<Function> newFunction) {
    // The caller must name `Function`, so that a hook of another signature fails to compile.
    void *slotValue = reinterpret_cast<void *>(newFunction);
    bool isWritten = writeProtected(static_cast<void *>(slot),
                                    static_cast<const void *>(&slotValue), sizeof slotValue);
    return isWritten;
}

}
