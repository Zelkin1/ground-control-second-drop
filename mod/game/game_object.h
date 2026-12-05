#ifndef GAME_OBJECT_H
#define GAME_OBJECT_H

// These helpers read and write fields of game objects, given the field's byte offset from the
// object start. The copies go through `memcpy`; a pointer cast would be undefined behavior for
// fields that are not aligned to their type, or that the compiler assumes are not aliased. The
// header also defines `THISCALL`, the calling convention of the game methods.

#include <stdint.h>
#include <string.h>

// Calling convention of the game methods (MSVC `thiscall`): the object pointer goes in `ECX`, and
// the callee pops the stack arguments. With clang's default `cdecl`, a call would pass the object
// on the stack instead. The loader (mod/loader/hooks.c) and mod/pathfinding/game/game.c also take
// `THISCALL` from this header.
#define THISCALL __attribute__((thiscall))

// `gc_read_float` returns the float at byte `offset` in `object`.
static inline float gc_read_float(const void *object, int offset) {
    float value;
    memcpy(&value, &((const uint8_t *)object)[offset], sizeof value);
    return value;
}

// `gc_write_float` stores `value` at byte `offset` in `object`.
static inline void gc_write_float(void *object, int offset, float value) {
    memcpy(&((uint8_t *)object)[offset], &value, sizeof value);
}

// `gc_read_pointer` returns the pointer at byte `offset` in `object`.
static inline void *gc_read_pointer(const void *object, int offset) {
    void *value;
    memcpy((void *)&value, &((const uint8_t *)object)[offset], sizeof value);
    return value;
}

// `gc_write_pointer` stores the pointer `value` at byte `offset` in `object`.
static inline void gc_write_pointer(void *object, int offset, const void *value) {
    memcpy(&((uint8_t *)object)[offset], (const void *)&value, sizeof value);
}

// `gc_read_byte` returns the byte at `offset` in `object`.
static inline uint8_t gc_read_byte(const void *object, int offset) {
    return ((const uint8_t *)object)[offset];
}

// `gc_write_byte` stores `value` at byte `offset` in `object`.
static inline void gc_write_byte(void *object, int offset, uint8_t value) {
    ((uint8_t *)object)[offset] = value;
}

// `gc_read_u16` returns the unsigned 16-bit integer at byte `offset` in `object`.
static inline uint16_t gc_read_u16(const void *object, int offset) {
    uint16_t value;
    memcpy(&value, &((const uint8_t *)object)[offset], sizeof value);
    return value;
}

// `gc_read_i16` returns the signed 16-bit integer at byte `offset` in `object`.
static inline int16_t gc_read_i16(const void *object, int offset) {
    int16_t value;
    memcpy(&value, &((const uint8_t *)object)[offset], sizeof value);
    return value;
}

// `gc_read_int` returns the `int` at byte `offset` in `object`.
static inline int gc_read_int(const void *object, int offset) {
    int value;
    memcpy(&value, &((const uint8_t *)object)[offset], sizeof value);
    return value;
}

// `gc_write_int` stores `value` at byte `offset` in `object`.
static inline void gc_write_int(void *object, int offset, int value) {
    memcpy(&((uint8_t *)object)[offset], &value, sizeof value);
}

// `gc_read_double` returns the double at byte `offset` in `object`.
static inline double gc_read_double(const void *object, int offset) {
    double value;
    memcpy(&value, &((const uint8_t *)object)[offset], sizeof value);
    return value;
}

// `gc_get_field_address` returns the address of the field at byte `offset` in `object`, for fields
// that are passed by pointer or hold embedded objects. The result is not `const`, even when
// `object` is.
static inline void *gc_get_field_address(const void *object, int offset) {
    return (void *)&((const uint8_t *)object)[offset];
}


// `gc_read_vtable` returns the vtable of the C++ object `object`, an array of function pointers.
// The vtable pointer is the first field of the object.
static inline void *const *gc_read_vtable(const void *object) {
    return (void *const *)gc_read_pointer(object, 0);
}


// `gc_get_pointer_array` returns the array of pointers embedded at byte `offset` in `object`. The
// caller knows the array length from the object layout.
static inline void *const *gc_get_pointer_array(const void *object, int offset) {
    return (void *const *)gc_get_field_address(object, offset);
}

#endif
