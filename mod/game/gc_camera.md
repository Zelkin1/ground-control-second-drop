# gc_camera.h

Addresses in gc.exe of the game camera functions and data, the field offsets in the camera object in bytes, and the call forms of the camera functions, found by reverse engineering, with typed wrappers that call the functions and read the data. Each `*StolenBytes` count is the length of the whole instructions at the function start that a hook overwrites, read from the disassembly; a wrong count would cut an instruction.

- `setViewportAddress`: viewport setter of a camera, with x, y, width, and height as floats
- `setFreeCameraModeAddress`: switches to free mode without a jump of the view
- `cameraKeysAddress`: camera keys and mouse wheel zoom
- `cameraKeysStolenBytes`
- `borderRotationAddress`, `borderRotationStolenBytes`: turns the camera at the screen borders
- `cameraUpdateAddress`: camera update, run each frame on the interface camera (thiscall)
- `cameraUpdateStolenBytes`
- `setCameraTargetAddress`: moves the view without turning or zooming it
- `turnTiltAddress`: tilts the camera up or down
- `turnYawAddress`: turns the camera around the vertical axis
- Border rotation rates in radians per second, from the rotation speed option of the game:
  - `yawRateAddress`: rate of the yaw
  - `tiltRateAddress`: rate of the tilt
- Camera fields and their values (docs/game/camera.md, section 'Camera object'):
  - `cameraFogColor`: `D3DCOLOR` of the fog
  - `cameraHeight`: height above the ground in meters, also the zoom
  - `cameraTrackingDistance`: distance along the ground in tracking mode
  - `cameraMode`: `freeCameraMode` or a squad tracking mode
  - `cameraShownTilt`: tilt of the view on screen, in radians
  - `cameraShownYaw`: yaw of the view on screen
  - `cameraTilt`: free mode tilt, which the shown tilt eases toward
  - `cameraYaw`: free mode yaw, clockwise from north
  - `cameraTargetX`: x coordinate of the target point
  - `cameraTargetY`: y coordinate of the target point
  - `cameraPointX`: x coordinate of the camera position, eased toward the target point
  - `cameraPointAltitude`: altitude of the camera position
  - `cameraPointY`: y coordinate of the camera position
  - `cameraScrollDistanceX`: pending scroll move along x, cleared by the free mode update
  - `cameraScrollDistanceY`: pending scroll move along y
  - `freeCameraMode`: value of `cameraMode` in free mode
- `minCameraHeightM`: lowest `cameraHeight` after a camera update
- `cameraPointEasePerSec`: ease rate of the camera point (float 0x6120d4)

- `SetViewportFunction` is the viewport setter (`setViewportAddress`) of a camera.

- `SetFreeCameraModeFunction` is the free mode switch (`setFreeCameraModeAddress`). It sets `freeCameraMode` without a jump of the view (docs/game/camera.md, section 'Updates').

- `CameraKeysFunction` is the camera key handler (`cameraKeysAddress`), which runs the scroll and zoom keys and the wheel zoom from `mouseWheelDirection` (docs/game/camera.md, section 'Zoom').

- `CameraUpdateFunction` is the camera update (`cameraUpdateAddress`), which runs each frame on the interface camera (docs/game/camera.md, section 'Updates').

- `SetCameraTargetFunction` is the target setter (`setCameraTargetAddress`). `isSmooth` 0 moves the view at once, and `isCameraHeightAdded` 1 adds `cameraHeight` to `altitude`.

- `TurnCameraFunction` is the yaw or tilt turn (`turnYawAddress`, `turnTiltAddress`), which adds `angleRad` to `cameraYaw` or `cameraTilt` (docs/game/camera.md, section 'Rotation').

- `gc::setFreeCameraMode` switches the camera of `gameInterface` to `freeCameraMode`, with the free mode angles copied from the tracking angles, so that the view does not jump.

- `gc::setCameraTarget` moves the target point of `camera` to (`x`, `altitude`, `y`), and without `isSmooth` the camera point at once. `isCameraHeightAdded` adds `cameraHeight` to `altitude`.

- `gc::setViewport` sets the viewport of `camera` to the screen rectangle at (`x`, `y`) of `width` by `height` pixels.

- `gc::turnTilt` adds `angleRad` to the free mode tilt (`cameraTilt`) of `camera`.

- `gc::turnYaw` adds `angleRad` to the free mode yaw (`cameraYaw`) of `camera`.

- `gc::readTiltRadPerSec` returns the border rotation rate of the tilt, in radians per second, from the rotation speed option of the game.

- `gc::readYawRadPerSec` returns the border rotation rate of the yaw, in radians per second, from the rotation speed option of the game.
