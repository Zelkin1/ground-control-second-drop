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
// on the stack instead. mod/loader/hooks.c and mod/pathfinding/game/game.c keep their own copies:
// the loader includes no core headers, and builds of game.c outside the mod have no include path
// to mod/core.
#define THISCALL __attribute__((thiscall))

// `read_float` returns the float at byte `offset` in `object`.
static inline float read_float(const void *object, int offset) {
    float value;
    memcpy(&value, &((const uint8_t *)object)[offset], sizeof value);
    return value;
}

// `write_float` stores `value` at byte `offset` in `object`.
static inline void write_float(void *object, int offset, float value) {
    memcpy(&((uint8_t *)object)[offset], &value, sizeof value);
}

// `read_pointer` returns the pointer at byte `offset` in `object`.
static inline void *read_pointer(const void *object, int offset) {
    void *value;
    memcpy(&value, &((const uint8_t *)object)[offset], sizeof value);
    return value;
}

// `write_pointer` stores the pointer `value` at byte `offset` in `object`.
static inline void write_pointer(void *object, int offset, const void *value) {
    memcpy(&((uint8_t *)object)[offset], &value, sizeof value);
}

// `read_byte` returns the byte at `offset` in `object`.
static inline uint8_t read_byte(const void *object, int offset) {
    return ((const uint8_t *)object)[offset];
}

// `write_byte` stores `value` at byte `offset` in `object`.
static inline void write_byte(void *object, int offset, uint8_t value) {
    ((uint8_t *)object)[offset] = value;
}

// `read_u16` returns the unsigned 16-bit integer at byte `offset` in `object`.
static inline uint16_t read_u16(const void *object, int offset) {
    uint16_t value;
    memcpy(&value, &((const uint8_t *)object)[offset], sizeof value);
    return value;
}

static inline int16_t read_i16(const void *object, int offset) {
    int16_t value;
    memcpy(&value, &((const uint8_t *)object)[offset], sizeof value);
    return value;
}

// `read_int` returns the `int` at byte `offset` in `object`.
static inline int read_int(const void *object, int offset) {
    int value;
    memcpy(&value, &((const uint8_t *)object)[offset], sizeof value);
    return value;
}

// `write_int` stores `value` at byte `offset` in `object`.
static inline void write_int(void *object, int offset, int value) {
    memcpy(&((uint8_t *)object)[offset], &value, sizeof value);
}

// `read_double` returns the double at byte `offset` in `object`.
static inline double read_double(const void *object, int offset) {
    double value;
    memcpy(&value, &((const uint8_t *)object)[offset], sizeof value);
    return value;
}

// `get_field_address` returns the address of the field at byte `offset` in `object`, for fields
// that are passed by pointer or hold embedded objects. The result is not `const`, even when
// `object` is.
static inline void *get_field_address(const void *object, int offset) {
    return (void *)&((const uint8_t *)object)[offset];
}

#endif
