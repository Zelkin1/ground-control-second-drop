#include <cmath>
#include <cstring>
#include <iterator>
#include <optional>
#include <windows.h>
#include <d3d.h>

#include "game_object.h"
#include "gc_drawing.h"
#include "gc_screen.h"
#include "scene_view.h"
#include "screen_scale.h"
#include "fast_math.h"
#include "gc_camera.h"

using namespace std;

namespace {

constexpr float minDeterminant = 1e-12f;        // smallest |determinant| with a camera position

// `findDeterminant` returns the determinant of the 3x3 matrix `rows`.
float findDeterminant(const float rows[3][3]) {
    float first = rows[0][0] * (rows[1][1] * rows[2][2] - rows[1][2] * rows[2][1]);
    float second = rows[0][1] * (rows[1][0] * rows[2][2] - rows[1][2] * rows[2][0]);
    float third = rows[0][2] * (rows[1][0] * rows[2][1] - rows[1][1] * rows[2][0]);
    float determinant = first - second + third;
    return determinant;
}


// `solveCoordinate` solves the linear system `rows` * `p` = `targets` for the coordinate
// `column` of `p`, by Cramer's rule. `determinant` is the determinant of `rows`.
float solveCoordinate(const float rows[3][3],
                      const float targets[3],
                      int column,
                      float determinant) {

    float replaced[3][3];
    memcpy(replaced, rows, sizeof replaced);
    for (int i = 0; i < 3; i++) {
        replaced[i][column] = targets[i];
    }
    float coordinate = findDeterminant(replaced) / determinant;
    return coordinate;
}


// `findCameraPos` returns the camera position in the world, found from the world-to-clip
// `matrix`, or nothing when the matrix gives no single camera position.
optional<scene::WorldPoint_> findCameraPos(const float *matrix) {
    // Only the camera has clip coordinates x, y, and w of 0, from matrix columns 0, 1, and 3.
    const float rows[3][3] = {
        {matrix[0], matrix[4], matrix[8]},
        {matrix[1], matrix[5], matrix[9]},
        {matrix[3], matrix[7], matrix[11]},
    };
    const float targets[3] = {-matrix[12], -matrix[13], -matrix[15]};

    float determinant = findDeterminant(rows);
    if (fabs(determinant) < minDeterminant)
        return nullopt;

    float x = solveCoordinate(rows, targets, 0, determinant);
    float height = solveCoordinate(rows, targets, 1, determinant);
    float y = solveCoordinate(rows, targets, 2, determinant);
    return scene::WorldPoint_{
        .x = x,
        .height = height,
        .y = y,
    };
}


// `buildProjection` returns the `worldToClip` matrix of `View` with new x and y columns, so that
// Direct3D draws each point at the game's projected pixel, with the game's z and w.
D3DMATRIX buildProjection(const scene::View_ &View, const D3DVIEWPORT7 &viewport) {
    // Both `viewport` and the scales and offsets of `View` are in screen pixels.
    float width = viewport.dwWidth;
    float height = viewport.dwHeight;

    // Direct3D maps x / w from -1 to 1 across the viewport, and y / w from 1 to -1 down it.
    float xFactor = 2 * View.xScale / width;
    float yFactor = -2 * View.yScale / height;
    float xShift = 2 * (View.xOffset - viewport.dwX) / width - 1;
    float yShift = 1 - 2 * (View.yOffset - viewport.dwY) / height;

    float result[scene::matrixSide * scene::matrixSide];
    for (int row = 0; row < scene::matrixSide; row++) {
        int rowStart = row * scene::matrixSide;
        float *projectionRow = &result[rowStart];
        const float *gameRow = &View.worldToClip[rowStart];

        projectionRow[0] = gameRow[0] * xFactor + gameRow[scene::matrixWColumn] * xShift;
        projectionRow[1] = gameRow[1] * yFactor + gameRow[scene::matrixWColumn] * yShift;
        projectionRow[2] = gameRow[2];
        projectionRow[3] = gameRow[scene::matrixWColumn];
    }
    D3DMATRIX projection;
    memcpy(&projection, result, sizeof result);
    return projection;
}

}        // --------------------- END namespace ---------------------


// `scene::readScreenProjection` reads the scales and offsets of the game's projection into
// `View`, in screen pixels.
void scene::readScreenProjection(scene::View_ &View) {
    // The hooks of screen_scale.cpp do not stretch the world-space vertices drawn with `View`.
    const scale::ScreenScaling_ &ScreenScaling = scale::getScaling();
    float xScreenScale = ScreenScaling.isScaled ? ScreenScaling.xFactor : 1;
    float yScreenScale = ScreenScaling.isScaled ? ScreenScaling.yFactor : 1;

    gc::Viewport_ Projection = gc::readViewport();
    View.xScale = Projection.xScale * xScreenScale;
    View.yScale = Projection.yScale * yScreenScale;
    View.xOffset = Projection.xOffset * xScreenScale;
    View.yOffset = Projection.yOffset * yScreenScale;
}


// `scene::read` derives the camera position and the view planes from the matrix of `gameView`,
// then reads the projection, fog, and color values.
bool scene::read(const void *gameView, scene::View_ &View) {
    View.worldToClip = gc::getFieldAddress(gameView, gc::viewWorldToClip);
    optional<scene::WorldPoint_> CameraPos = findCameraPos(View.worldToClip);
    if (!CameraPos)
        return false;
    View.cameraPos = *CameraPos;

    // Clip planes x >= -w, x <= w, y >= -w, y <= w, and z >= 0, positive on their inner side.
    constexpr int wColumn = scene::matrixWColumn;
    constexpr int columns[scene::frustumPlaneCount] = {0, 0, 1, 1, 2};
    constexpr float signs[scene::frustumPlaneCount] = {1.0f, -1.0f, 1.0f, -1.0f, 1.0f};
    constexpr float wWeights[scene::frustumPlaneCount] = {1.0f, 1.0f, 1.0f, 1.0f, 0.0f};

    const float *matrix = View.worldToClip;
    for (int i = 0; i < scene::frustumPlaneCount; i++) {
        int column = columns[i];
        View.planesXFactor[i] = signs[i] * matrix[column] + wWeights[i] * matrix[wColumn];
        View.planesHeightFactor[i] =
            signs[i] * matrix[4 + column] + wWeights[i] * matrix[4 + wColumn];
        View.planesYFactor[i] = signs[i] * matrix[8 + column] + wWeights[i] * matrix[8 + wColumn];
        View.planesOffset[i] = signs[i] * matrix[12 + column] + wWeights[i] * matrix[12 + wColumn];
    }
    scene::readScreenProjection(View);

    View.fogScale = gc::readFogScale();
    View.fogTable = gc::getFogTable();
    View.colorTable = gc::readColorTable();
    View.depthScale = static_cast<float>(gc::readDepthScale());

    // Later draws can change the device fog color set from the camera (docs/game/camera.md).
    const void *camera = gc::readPointer(gameView, gc::viewCamera);
    View.isFogColorKnown = camera != nullptr;
    View.fogColor = 0;
    if (camera)
        View.fogColor = gc::readU32(camera, gc::cameraFogColor);
    return true;
}


// `scene::findDistance` returns the distance between two world points.
float scene::findDistance(scene::WorldPoint_ From, scene::WorldPoint_ To) {
    float xOffset = To.x - From.x;
    float yOffset = To.y - From.y;
    float heightOffset = To.height - From.height;
    float distance = sqrt(squared(xOffset) + squared(heightOffset) + squared(yOffset));
    return distance;
}


// `scene::findClipPoint` multiplies the row vector (x, height, y, 1) by the 4 by 4 `matrix`,
// whose element (row, column) lies at row * 4 + column, as in the game's matrices.
scene::ClipPoint_ scene::findClipPoint(const float *matrix, scene::WorldPoint_ Point) {
    float x = Point.x * matrix[0] + Point.height * matrix[4] + Point.y * matrix[8] + matrix[12];
    float y = Point.x * matrix[1] + Point.height * matrix[5] + Point.y * matrix[9] + matrix[13];
    float z = Point.x * matrix[2] + Point.height * matrix[6] + Point.y * matrix[10] + matrix[14];
    float w = Point.x * matrix[3] + Point.height * matrix[7] + Point.y * matrix[11] + matrix[15];

    return scene::ClipPoint_{
        .x = x,
        .y = y,
        .z = z,
        .w = w,
    };
}


// `scene::isBoxVisible` tests each view plane at the box corner farthest toward its inner side.
bool scene::isBoxVisible(const scene::View_ &View,
                         scene::WorldPoint_ LowCorner,
                         scene::WorldPoint_ HighCorner) {

    for (int i = 0; i < scene::frustumPlaneCount; i++) {
        float x = View.planesXFactor[i] >= 0 ? HighCorner.x : LowCorner.x;
        float height = View.planesHeightFactor[i] >= 0 ? HighCorner.height : LowCorner.height;
        float y = View.planesYFactor[i] >= 0 ? HighCorner.y : LowCorner.y;

        float distance = View.planesXFactor[i] * x + View.planesHeightFactor[i] * height;
        distance += View.planesYFactor[i] * y;
        distance += View.planesOffset[i];
        if (distance < 0)
            return false;
    }
    return true;
}


// `scene::findDevice` returns the Direct3D device of the game's renderer, or `nullptr` when
// there is no renderer or no device, or the renderer is not the D3DX one.
IDirect3DDevice7 *scene::findDevice() {
    const void *renderer = gc::readRenderer();
    if (!renderer || !gc::hasVtable(renderer, gc::d3dxRendererVtableAddress))
        return nullptr;

    IDirect3DDevice7 *Device = gc::readPointer(renderer, gc::rendererDevice);
    return Device;
}


// `scene::setTransformStates` saves the viewport and the render states that it changes into
// `Saved`, then sets them and the transforms for the camera of `View`.
void scene::setTransformStates(IDirect3DDevice7 *Device,
                               const scene::View_ &View,
                               scene::SavedTransformStates_ &Saved) {

    Device->GetViewport(&Saved.viewport);
    Device->GetRenderState(D3DRENDERSTATE_LIGHTING, &Saved.lighting);
    Device->GetRenderState(D3DRENDERSTATE_CLIPPING, &Saved.clipping);
    Device->GetRenderState(D3DRENDERSTATE_FOGVERTEXMODE, &Saved.fogVertexMode);

    // The depth range from 0 to `depthScale` gives the game's depth, `depthScale` z / w.
    D3DVIEWPORT7 viewport = Saved.viewport;
    viewport.dvMinZ = 0;
    viewport.dvMaxZ = View.depthScale;

    D3DMATRIX identity = {};
    identity._11 = 1;
    identity._22 = 1;
    identity._33 = 1;
    identity._44 = 1;

    D3DMATRIX projection = buildProjection(View, Saved.viewport);

    // The viewport hook (screen_scale.cpp) would stretch `viewport` again: it is in screen pixels.
    scale::setPrescaledViewport(Device, &viewport);

    // Direct3D lighting and vertex fog would replace the vertex colors and the fog of each vertex.
    Device->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    Device->SetRenderState(D3DRENDERSTATE_FOGVERTEXMODE, D3DFOG_NONE);

    // Without clipping, the triangles that cross the near plane would be drawn wrong.
    Device->SetRenderState(D3DRENDERSTATE_CLIPPING, TRUE);

    // The transforms are not restored: the game's screen-space vertices skip them.
    Device->SetTransform(D3DTRANSFORMSTATE_WORLD, &identity);
    Device->SetTransform(D3DTRANSFORMSTATE_VIEW, &identity);
    Device->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &projection);
}


// `scene::restoreTransformStates` puts back the game viewport and render states that
// `scene::setTransformStates` saved in `Saved`, and the screen scale hooks (screen_scale.cpp).
void scene::restoreTransformStates(IDirect3DDevice7 *Device, scene::SavedTransformStates_ &Saved) {
    scale::setPrescaledViewport(Device, &Saved.viewport);
    Device->SetRenderState(D3DRENDERSTATE_LIGHTING, Saved.lighting);
    Device->SetRenderState(D3DRENDERSTATE_CLIPPING, Saved.clipping);
    Device->SetRenderState(D3DRENDERSTATE_FOGVERTEXMODE, Saved.fogVertexMode);

    // Direct3D can replace hooked methods during the grass and terrain calls that skip the hooks.
    scale::keepDeviceHooks();
}


// `scene::setRenderStates` reads each listed render state before it sets the listed value.
void scene::setRenderStates(IDirect3DDevice7 *Device,
                            span<const scene::RenderStateValue_> States,
                            span<DWORD> savedValues) {

    for (int i = 0; i < ssize(States); i++) {
        Device->GetRenderState(States[i].state, &savedValues[i]);
        Device->SetRenderState(States[i].state, States[i].value);
    }
}


// `scene::restoreRenderStates` sets the saved values from the final listed state to the first.
void scene::restoreRenderStates(IDirect3DDevice7 *Device,
                                span<const scene::RenderStateValue_> States,
                                span<const DWORD> savedValues) {

    for (int i = ssize(States) - 1; i >= 0; i--) {
        Device->SetRenderState(States[i].state, savedValues[i]);
    }
}


// `scene::setStageStates` reads each listed texture stage state before it sets the listed value.
void scene::setStageStates(IDirect3DDevice7 *Device,
                           span<const scene::StageStateValue_> States,
                           span<DWORD> savedValues) {

    for (int i = 0; i < ssize(States); i++) {
        Device->GetTextureStageState(States[i].stage, States[i].type, &savedValues[i]);
        Device->SetTextureStageState(States[i].stage, States[i].type, States[i].value);
    }
}


// `scene::restoreStageStates` sets the saved values from the final listed state to the first.
void scene::restoreStageStates(IDirect3DDevice7 *Device,
                               span<const scene::StageStateValue_> States,
                               span<const DWORD> savedValues) {

    for (int i = ssize(States) - 1; i >= 0; i--) {
        Device->SetTextureStageState(States[i].stage, States[i].type, savedValues[i]);
    }
}
