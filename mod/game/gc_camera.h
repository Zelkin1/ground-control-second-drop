#pragma once

#include "game_object.h"

namespace gc {

constexpr uintptr_t setViewportAddress = 0x436640;
constexpr uintptr_t setFreeCameraModeAddress = 0x4aee50;
constexpr uintptr_t cameraKeysAddress = 0x4b0060;
constexpr int cameraKeysStolenBytes = 6;
constexpr uintptr_t borderRotationAddress = 0x4b6a80;
constexpr int borderRotationStolenBytes = 7;
constexpr uintptr_t cameraUpdateAddress = 0x4c09d0;
constexpr int cameraUpdateStolenBytes = 6;
constexpr uintptr_t setCameraTargetAddress = 0x4c0d00;
constexpr uintptr_t turnTiltAddress = 0x4c2330;
constexpr uintptr_t turnYawAddress = 0x4c23b0;
constexpr uintptr_t yawRateAddress = 0x6e6138;
constexpr uintptr_t tiltRateAddress = 0x6e613c;
constexpr int cameraFogColor = 0x620;
constexpr int cameraHeight = 0x644;
constexpr int cameraTrackingDistance = 0x648;
constexpr int cameraMode = 0x654;
constexpr int cameraShownTilt = 0x658;
constexpr int cameraShownYaw = 0x65c;
constexpr int cameraTilt = 0x664;
constexpr int cameraYaw = 0x668;
constexpr int cameraTargetX = 0x680;
constexpr int cameraTargetY = 0x688;
constexpr int cameraPointX = 0x68c;
constexpr int cameraPointAltitude = 0x690;
constexpr int cameraPointY = 0x694;
constexpr int cameraScrollDistanceX = 0x6a4;
constexpr int cameraScrollDistanceY = 0x6a8;
constexpr int freeCameraMode = 1;
constexpr float minCameraHeightM = 3.0f;
constexpr float cameraPointEasePerSec = 3.2f;

using SetViewportFunction =
    void(__thiscall *)(void *camera, float x, float y, float width, float height);

using SetFreeCameraModeFunction = void(__thiscall *)(void *gameInterface);

using CameraKeysFunction = void(__thiscall *)(void *gameInterface);

using CameraUpdateFunction = void(__thiscall *)(void *camera);

using SetCameraTargetFunction = void(__thiscall *)(void *camera,
                                                   float x,
                                                   float altitude,
                                                   float y,
                                                   int isSmooth,
                                                   int isCameraHeightAdded);

using TurnCameraFunction = void(__thiscall *)(void *camera, float angleRad);

inline void setFreeCameraMode(void *gameInterface) {
    reinterpret_cast<SetFreeCameraModeFunction>(setFreeCameraModeAddress)(gameInterface);
}


inline void setCameraTarget(void *camera,
                            float x,
                            float altitude,
                            float y,
                            bool isSmooth,
                            bool isCameraHeightAdded) {

    auto setTarget = reinterpret_cast<SetCameraTargetFunction>(setCameraTargetAddress);
    setTarget(camera, x, altitude, y, static_cast<int>(isSmooth),
              static_cast<int>(isCameraHeightAdded));
}


inline void setViewport(void *camera, float x, float y, float width, float height) {
    reinterpret_cast<SetViewportFunction>(setViewportAddress)(camera, x, y, width, height);
}


inline void turnTilt(void *camera, float angleRad) {
    reinterpret_cast<TurnCameraFunction>(turnTiltAddress)(camera, angleRad);
}


inline void turnYaw(void *camera, float angleRad) {
    reinterpret_cast<TurnCameraFunction>(turnYawAddress)(camera, angleRad);
}


inline float readTiltRadPerSec() {
    float tiltRadPerSec = gc::readGlobal<float>(tiltRateAddress);
    return tiltRadPerSec;
}


inline float readYawRadPerSec() {
    float yawRadPerSec = gc::readGlobal<float>(yawRateAddress);
    return yawRadPerSec;
}

}
