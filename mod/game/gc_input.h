#pragma once

#include <cstdint>

#include "game_object.h"

struct IDirectInputDevice7A;

namespace gc {

constexpr uintptr_t setMouseAreaAddress = 0x419330;
constexpr uintptr_t setCursorAddress = 0x4c2aa0;
constexpr uintptr_t selectButtonReleasedAddress = 0x4c2b20;
constexpr uintptr_t orderButtonReleasedAddress = 0x4c2b80;

using SetMouseAreaFunction =
    void(__thiscall *)(void *mouse, int left, int top, int right, int bottom);

using ButtonTestFunction = int(__thiscall *)(void *input);

constexpr uintptr_t keyCreateAcquireJumpAddress = 0x41f91e;
constexpr uint8_t keyCreateAcquireJumpCode[] = {0x75, 0x17};
constexpr uintptr_t mouseDevicePointerAddress = 0x69b690;
constexpr uintptr_t keyEventsAddress = 0x69bc74;
constexpr uintptr_t previousKeyStatesAddress = 0x69bd98;
constexpr uintptr_t keyStatesAddress = 0x69bebc;
constexpr uintptr_t keyBlockAddress = 0x69bfe0;
constexpr uintptr_t forceFireKeyBindingAddress = 0x6a7f8e;
constexpr uintptr_t rangeKeyBindingAddress = 0x6a7fc2;
constexpr int gameRangeKeyCode = 0x13;
constexpr uintptr_t mousePointerAddress = 0x69b694;
constexpr int mouseCursorX = 0x28;
constexpr int mouseCursorY = 0x2c;
constexpr int mouseWheelDirection = 0x30;
constexpr int wheelUp = 1;
constexpr int wheelDown = 2;

using SetCursorFunction = void(__stdcall *)(int x, int y);


inline bool isOrderButtonReleased(void *input) {
    bool isReleased = reinterpret_cast<ButtonTestFunction>(orderButtonReleasedAddress)(input) != 0;
    return isReleased;
}


inline bool isSelectButtonReleased(void *input) {
    bool isReleased =
        reinterpret_cast<ButtonTestFunction>(selectButtonReleasedAddress)(input) != 0;
    return isReleased;
}


inline void setCursor(int x, int y) {
    reinterpret_cast<SetCursorFunction>(setCursorAddress)(x, y);
}


inline void setMouseArea(void *mouse, int left, int top, int right, int bottom) {
    reinterpret_cast<SetMouseAreaFunction>(setMouseAreaAddress)(mouse, left, top, right, bottom);
}


inline int readForceFireKeyCode() {
    int keyCode = gc::readGlobal<uint16_t>(forceFireKeyBindingAddress);
    return keyCode;
}


inline bool areKeysBlocked() {
    bool isBlocked = gc::readGlobal<int>(keyBlockAddress) != 0;
    return isBlocked;
}


inline const uint8_t *getKeyEvents() {
    auto keyEvents = reinterpret_cast<const uint8_t *>(keyEventsAddress);
    return keyEvents;
}


inline const uint8_t *getKeyStates() {
    auto keyStates = reinterpret_cast<const uint8_t *>(keyStatesAddress);
    return keyStates;
}


inline const uint8_t *getPreviousKeyStates() {
    auto previousKeyStates = reinterpret_cast<const uint8_t *>(previousKeyStatesAddress);
    return previousKeyStates;
}


inline void *readMouse() {
    auto mouse = gc::readGlobal<void *>(mousePointerAddress);
    return mouse;
}


inline IDirectInputDevice7A *readMouseDevice() {
    auto MouseDevice = gc::readGlobal<IDirectInputDevice7A *>(mouseDevicePointerAddress);
    return MouseDevice;
}


inline uint16_t *getRangeKeySlot() {
    auto bindingSlot = reinterpret_cast<uint16_t *>(rangeKeyBindingAddress);
    return bindingSlot;
}

}
