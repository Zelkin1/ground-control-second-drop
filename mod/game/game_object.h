#pragma once

#include <cstdint>
#include <cstring>

namespace gc {

inline float readFloat(const void *object, int offset) {
    float value;
    std::memcpy(&value, &static_cast<const uint8_t *>(object)[offset], sizeof value);
    return value;
}


inline void writeFloat(void *object, int offset, float value) {
    std::memcpy(&static_cast<uint8_t *>(object)[offset], &value, sizeof value);
}


inline void *readPointer(const void *object, int offset) {
    void *pointer;

    std::memcpy(static_cast<void *>(&pointer), &static_cast<const uint8_t *>(object)[offset],
                sizeof pointer);
    return pointer;
}


inline void writePointer(void *object, int offset, const void *pointer) {
    std::memcpy(&static_cast<uint8_t *>(object)[offset], static_cast<const void *>(&pointer),
                sizeof pointer);
}


inline int readByte(const void *object, int offset) {
    int value = static_cast<const uint8_t *>(object)[offset];
    return value;
}


inline void writeByte(void *object, int offset, int value) {
    static_cast<uint8_t *>(object)[offset] = static_cast<uint8_t>(value);
}


inline int readU16(const void *object, int offset) {
    uint16_t field;
    std::memcpy(&field, &static_cast<const uint8_t *>(object)[offset], sizeof field);
    int value = field;
    return value;
}


inline int readI16(const void *object, int offset) {
    int16_t field;
    std::memcpy(&field, &static_cast<const uint8_t *>(object)[offset], sizeof field);
    int value = field;
    return value;
}


inline uint32_t readU32(const void *object, int offset) {
    uint32_t value;
    std::memcpy(&value, &static_cast<const uint8_t *>(object)[offset], sizeof value);
    return value;
}


inline int readInt(const void *object, int offset) {
    int value;
    std::memcpy(&value, &static_cast<const uint8_t *>(object)[offset], sizeof value);
    return value;
}


inline void writeInt(void *object, int offset, int value) {
    std::memcpy(&static_cast<uint8_t *>(object)[offset], &value, sizeof value);
}


inline double readDouble(const void *object, int offset) {
    double value;
    std::memcpy(&value, &static_cast<const uint8_t *>(object)[offset], sizeof value);
    return value;
}


inline void *getFieldAddress(const void *object, int offset) {
    void *fieldAddress = const_cast<uint8_t *>(&static_cast<const uint8_t *>(object)[offset]);
    return fieldAddress;
}

template <typename T> struct Field_ {
    int offset;
};

template <typename T> T *readPointer(const void *object, Field_<T *> Field) {
    auto pointer = static_cast<T *>(readPointer(object, Field.offset));
    return pointer;
}


template <typename T> void writePointer(void *object, Field_<T *> Field, T *pointer) {
    writePointer(object, Field.offset, static_cast<const void *>(pointer));
}


template <typename T> T *getFieldAddress(const void *object, Field_<T> Field) {
    auto fieldAddress = static_cast<T *>(getFieldAddress(object, Field.offset));
    return fieldAddress;
}


inline bool hasVtable(const void *object, uintptr_t vtableAddress) {
    bool isClassVtable = readPointer(object, 0) == reinterpret_cast<const void *>(vtableAddress);
    return isClassVtable;
}


template <typename Function> Function readMethod(const void *object, int slot) {
    auto vtable = static_cast<void *const *>(readPointer(object, 0));
    auto method = reinterpret_cast<Function>(vtable[slot]);
    return method;
}


inline void *const *getPointerArray(const void *object, int offset) {
    auto pointers = static_cast<void *const *>(getFieldAddress(object, offset));
    return pointers;
}


template <typename T> T readGlobal(uintptr_t address) {
    T value;

    std::memcpy(static_cast<void *>(&value), reinterpret_cast<const void *>(address), sizeof(T));
    return value;
}

}
