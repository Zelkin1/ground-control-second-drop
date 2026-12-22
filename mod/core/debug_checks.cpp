// This file holds the handlers of the runtime checks in the debug core (gcsd_core_debug.dll),
// which the loader loads in place of the core while the `debug_mode` setting is on. UBSan, a
// compiler option, adds a check before each operation whose result C++ leaves undefined, such as
// an array index past the end or a signed overflow, and calls a handler of this file when the
// check fails. The handler writes the kind of the finding and its source line to gcsd.log, once
// per check, and the code goes on as it would without the check. A failed check of libc++ in its
// debug mode, such as an index past the end of a `span`, is logged, then stops the game,
// because the code after it would read or write outside the container. The core, built without
// these checks, compiles this file to nothing.
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <__verbose_abort>

#include "mod.h"

#if __has_feature(undefined_behavior_sanitizer)

using namespace std;

// A check inside a handler would call the handler again when it fails.
#pragma clang attribute push(__attribute__((no_sanitize("undefined"))), apply_to = function)

namespace {

constexpr uint32_t loggedColumn = UINT32_MAX;        // column that marks a logged check
constexpr int abortMessageSize = 256;                // libc++ message, cut at this length

// Source place of a check, which starts the data that the compiler passes to each handler.
struct SourceLocation_ {
    const char *fileName;
    uint32_t line;
    uint32_t column;        // `loggedColumn` once the failed check is logged
};


// `logFinding` writes the finding `kind` of the check at `Location` to gcsd.log, unless an earlier
// failure of that check was logged. The compiler stores each location in writable memory.
void logFinding(SourceLocation_ &Location, const char *kind) {
    // The exchange lets only one of two threads that fail the same check log it.
    uint32_t column = atomic_ref<uint32_t>(Location.column).exchange(loggedColumn);
    if (column == loggedColumn)
        return;

    mod::writeLog("debug: %s at %s:%u:%u", kind, Location.fileName, Location.line, column);
}

}        // --------------------- END namespace ---------------------


// The handlers declare only the location, the first argument. The other arguments describe the
// failed values, which the log leaves out; the cdecl caller removes them from the stack.
extern "C" void __ubsan_handle_type_mismatch_v1(SourceLocation_ &Location) {
    logFinding(Location, "use of a null or misaligned pointer, or of too small an object");
}


extern "C" void __ubsan_handle_pointer_overflow(SourceLocation_ &Location) {
    logFinding(Location, "pointer arithmetic overflow");
}


extern "C" void __ubsan_handle_out_of_bounds(SourceLocation_ &Location) {
    logFinding(Location, "array index out of bounds");
}


extern "C" void __ubsan_handle_add_overflow(SourceLocation_ &Location) {
    logFinding(Location, "signed overflow in an addition");
}


extern "C" void __ubsan_handle_sub_overflow(SourceLocation_ &Location) {
    logFinding(Location, "signed overflow in a subtraction");
}


extern "C" void __ubsan_handle_mul_overflow(SourceLocation_ &Location) {
    logFinding(Location, "signed overflow in a multiplication");
}


extern "C" void __ubsan_handle_negate_overflow(SourceLocation_ &Location) {
    logFinding(Location, "signed overflow in a negation");
}


extern "C" void __ubsan_handle_divrem_overflow(SourceLocation_ &Location) {
    logFinding(Location, "integer division by zero or overflow");
}


extern "C" void __ubsan_handle_shift_out_of_bounds(SourceLocation_ &Location) {
    logFinding(Location, "shift amount out of range, or shift of a negative value");
}


extern "C" void __ubsan_handle_float_cast_overflow(SourceLocation_ &Location) {
    logFinding(Location, "float value outside the range of its integer type");
}


extern "C" void __ubsan_handle_load_invalid_value(SourceLocation_ &Location) {
    logFinding(Location, "bool or enum value outside its range");
}


extern "C" void __ubsan_handle_nonnull_arg(SourceLocation_ &Location) {
    logFinding(Location, "null argument for a parameter declared nonnull");
}


// `__ubsan_handle_builtin_unreachable` stops the game: the compiler placed no code after the call.
extern "C" [[noreturn]] void __ubsan_handle_builtin_unreachable(SourceLocation_ &Location) {
    logFinding(Location, "unreachable code reached");
    __builtin_trap();
}


// The libc++ headers inline each check of the debug mode, and call `__libcpp_verbose_abort` when
// it fails; this definition replaces the one in the libc++ library.
namespace std {
inline namespace _LIBCPP_ABI_NAMESPACE {

// `__libcpp_verbose_abort` writes the message of the failed libc++ check, which names the
// container header and the condition, to gcsd.log, and stops the game.
[[noreturn]] void __libcpp_verbose_abort(const char *format, ...) noexcept {
    char message[abortMessageSize];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(message, sizeof message, format, arguments);
    va_end(arguments);

    mod::writeLog("debug: libc++: %s", message);
    __builtin_trap();
}

}        // ------------------ END namespace _LIBCPP_ABI_NAMESPACE ------------------
}        // --------------------- END namespace std ---------------------

#pragma clang attribute pop

#endif
