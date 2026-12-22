// A grass tuft is one textured quad that stands across the screen at a root on the ground.
// `grass::addTuft` gives each tuft a random size, brightness, and mirroring, tints it with the
// ground color under it, and leans its top with the wind, the gusts, the dropship downwash, and
// the unit tracks. Unit shadows cut the quad into pieces that each take the shade under them.
//
// The grass build calls it on the worker threads (grass_build.cpp), each job with its own vertex
// slice.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <tuple>
#include <windows.h>
#include <d3d.h>

#include "fast_math.h"
#include "rng.h"
#include "grass_noise.h"
#include "grass_tuft.h"
#include "fog_of_war.h"
#include "vector.h"

using namespace std;

namespace {

constexpr float rootSinkM = 0.15f;              // base depth below the ground. TODO: confirm why
constexpr float rootShade = 0.8f;               // color factor at the tuft base
constexpr float topShade = 1.1f;                // color factor at the tuft top
constexpr float minBrightness = 0.85f;          // smallest random color factor of a tuft
constexpr float brightnessSpread = 0.3f;        // largest random factor added to `minBrightness`
constexpr float mirrorChance = 0.5f;        // fraction of tufts with the texture flipped sideways
// Texture v range; at 0 and 1, filtering could blend in the opposite edge (TODO: confirm).
constexpr float textureTopV = 0.01f;
constexpr float textureBottomV = 0.99f;
// Widening of the view around its center for the vertex test of `buildWorldVertex`.
constexpr float guardBandFactor = 2.0f;
// Tint factor for `D3DTOP_MODULATE2X`, which draws twice the texture times the vertex color.
constexpr float modulate2xScale = 0.5f;
// Mean levels of the `W_WEEDS_02` pixels that pass the alpha test: (125, 137, 130) / 255.
constexpr float textureRedLevel = 0.49f;
constexpr float textureGreenLevel = 0.54f;
constexpr float textureBlueLevel = 0.51f;
// Light factor in a unit shadow, the game's shadow alpha (docs/game/drawing.md, "Models").
constexpr float unitShadowShade = 0.5f;        // TODO: confirm the shadow texture color
// Lean of the tuft top, as its flat move per tuft height; the gust lean at full gust strength.
constexpr float steadyLean = 0.03f;
constexpr float gustLean = 0.3f;
constexpr float downwashLean = 2.4f;        // lean at a push of 1; first guess, TODO: confirm
constexpr float groundLean = 0.5f;          // lean past which the top rises to higher ground
constexpr float flutterLean = 0.02f;        // flutter at `flutterTurnsPerSec` (grass_wind.cpp)
constexpr float calmFlutterFraction = 0.3f;        // fraction of the flutter lean outside gusts
// Brightness rise at the tuft base and top in a full gust at 100 % `grass_wind` or more.
constexpr float rootGustSheen = 0.2f;
constexpr float topGustSheen = 0.5f;
// Trampled tufts (grass_trample.cpp); fully bent means a flat fraction of 1. First guesses.
constexpr float maxFlatTurnRad = 0.35f;          // largest turn from the track direction
constexpr float flatTopSheen = 0.22f;            // top brightness rise, fully bent
constexpr float flatSwayFraction = 0.25f;        // wind lean factor, fully bent
constexpr float flatRootLiftM = 0.1f;            // root height above ground, fully bent
// Color patch sizes, and the largest changes (first guesses) as fractions of a color channel.
constexpr float huePatchM = 28.0f;
constexpr float shadePatchM = 9.0f;
constexpr float redHueVariety = 0.14f;
constexpr float greenHueVariety = 0.035f;
constexpr float blueHueVariety = -0.115f;
constexpr float shadeVariety = 0.12f;
constexpr uint32_t hueSalt = 0x51ed27u;        // hash salts of the two noises; any values
constexpr uint32_t shadeSalt = 0xa54ff5u;
constexpr float sizePatchM = 18.0f;             // size of the tuft height patches; first guess
constexpr uint32_t sizeSalt = 0x3c6ef3u;        // hash salt of the size noise; any value


// `varyGroundColor` returns the color of `Sample`, shifted at (`x`, `y`) by large patches, warmer
// and yellower or cooler and greener, and by small lighter or darker patches.
grass::GroundSample_ varyGroundColor(const grass::GroundSample_ &Sample, float x, float y) {
    // The noises average 0.5, so that the factors average 1 and the tufts the ground color.
    float hueLevel = grass::findPatchNoise(x / huePatchM, y / huePatchM, hueSalt);
    float shadeLevel = grass::findPatchNoise(x / shadePatchM, y / shadePatchM, shadeSalt);
    float hue = 2.0f * hueLevel - 1.0f;
    float shade = 1.0f + shadeVariety * (2.0f * shadeLevel - 1.0f);

    grass::GroundSample_ VariedSample = Sample;
    VariedSample.red = Sample.red * (1.0f + redHueVariety * hue) * shade;
    VariedSample.green = Sample.green * (1.0f + greenHueVariety * hue) * shade;
    VariedSample.blue = Sample.blue * (1.0f + blueHueVariety * hue) * shade;
    return VariedSample;
}


// `buildWorldVertex` fills a world-space vertex at `Point`, with its fog, or returns false
// outside the near and far planes or the sides widened by `guardBandFactor`.
bool buildWorldVertex(const grass::View_ &View,
                      scene::WorldPoint_ Point,
                      D3DCOLOR diffuse,
                      float u,
                      float v,
                      grass::Vertex_ &Vertex) {

    scene::ClipPoint_ Clip = scene::findClipPoint(View.scene->worldToClip, Point);

    // Tufts past the screen edges are kept for Direct3D to clip, so that large ones do not pop.
    float guardW = guardBandFactor * Clip.w;
    bool isInsideX = Clip.x >= -guardW && Clip.x <= guardW;
    bool isInsideY = Clip.y >= -guardW && Clip.y <= guardW;
    bool isOutsideZ = Clip.z <= 0 || Clip.z >= Clip.w;
    if (isOutsideZ || !isInsideX || !isInsideY)
        return false;

    // The device projects the point at the draw; the fog follows `w`, as in the game's projection.
    Vertex.x = Point.x;
    Vertex.height = Point.height;
    Vertex.y = Point.y;
    Vertex.specular = scene::findFogColor(View.scene->fogTable, View.scene->fogScale, Clip.w);
    Vertex.diffuse = diffuse;
    Vertex.u = u;
    Vertex.v = v;
    return true;
}


// `findSheenScale` returns the gust sheen factor at (`x`, `y`), blended from the hidden to the
// seen ground factor by the seen level, skipping that costly lookup when both factors are equal.
float findSheenScale(const grass::View_ &View, float x, float y) {
    if (View.gustSheenFogScale == View.gustSheenScale)
        return View.gustSheenScale;

    // The fraction 1 with the fog of war off gives every tuft the sheen of seen ground.
    float seenFraction = fog::findSeenFraction(x, y, 1);
    float sheenRange = View.gustSheenScale - View.gustSheenFogScale;
    float sheenScale = View.gustSheenFogScale + sheenRange * seenFraction;
    return sheenScale;
}


// `makeTintLevel` returns one channel's color byte: `ground` lit by `light` like the terrain,
// divided by `textureLevel`, times `sheen`, the bump texture level, and `grass_brightness`.
int makeTintLevel(const grass::View_ &View,
                  float ground,
                  float light,
                  float sheen,
                  float textureLevel) {

    // As in the terrain draw, the light is clamped at 1 and passed through the color table.
    int index = lrint(clamp(light, 0.0f, 1.0f) * scene::maxColorLevel);
    const uint8_t *colorTable = View.scene->colorTable;
    float tableByte = colorTable ? colorTable[index] : index;
    float tableLevel = tableByte / scene::maxColorLevel;

    // Applied before the table, the sheen would be clamped away in bright light.
    float litLevel = tableLevel * sheen;

    // The terrain draw scales the ground by the bump texture (docs/game/drawing.md, "Slot 29").
    float tintScale = View.bumpLevel * View.brightnessScale;

    // Dividing by the mean texture level gives the tuft the ground hue, not the texture's green.
    float tint = ground * litLevel * tintScale * modulate2xScale / textureLevel;
    int tintLevel = lrint(clamp(tint, 0.0f, 1.0f) * scene::maxColorLevel);
    return tintLevel;
}


// `makeTuftColor` returns the opaque vertex color of a tuft: the ground color of `Sample`, lit
// by `channelsLight` (red, green, blue) times `shade`, and brightened by the gust sheen `sheen`.
D3DCOLOR makeTuftColor(const grass::View_ &View,
                       const grass::GroundSample_ &Sample,
                       span<const float, grass::colorChannels> channelsLight,
                       float shade,
                       float sheen) {

    int red = makeTintLevel(View, Sample.red, channelsLight[0] * shade, sheen, textureRedLevel);
    int green =
        makeTintLevel(View, Sample.green, channelsLight[1] * shade, sheen, textureGreenLevel);
    int blue = makeTintLevel(View, Sample.blue, channelsLight[2] * shade, sheen, textureBlueLevel);
    D3DCOLOR tuftColor = RGBA_MAKE(red, green, blue, 0xff);
    return tuftColor;
}


// `offsetPoint` returns `Point` moved by `sideOffset` toward the right of the screen and by
// `heightOffset` up.
scene::WorldPoint_ offsetPoint(scene::WorldPoint_ Point,
                               float sideOffset,
                               float heightOffset,
                               const grass::View_ &View) {

    scene::WorldPoint_ MovedPoint = {
        .x = Point.x + View.rightX * sideOffset,
        .height = Point.height + heightOffset,
        .y = Point.y + View.rightY * sideOffset,
    };
    return MovedPoint;
}


// `findTuftTop` returns the point under the top center of a tuft at `Root`, `height` tall and sunk
// `sink`, and the rise of the center above it, leaned by the wind times `sway` and by `Trampled`.
tuple<scene::WorldPoint_, float> findTuftTop(const grass::View_ &View,
                                             const grass::GroundTables_ &Ground,
                                             scene::WorldPoint_ Root,
                                             float sink,
                                             float height,
                                             float gustStrength,
                                             V2 downwash,
                                             const grass::TrampledGrass_ *Trampled,
                                             float sway,
                                             uint32_t &randomState) {

    // Of the steady, gust, and flutter leans, only the gust lean follows `grass_wind`.
    float phase = rng::drawFraction(randomState);
    float flutter = sineTurns(View.wind->flutterPhase + phase);
    float tuftFlutterLean = flutterLean * (calmFlutterFraction + gustStrength) * flutter;
    float tuftGustLean = gustLean * gustStrength * View.wind->gustLeanScale;
    float windLean = steadyLean + tuftGustLean + tuftFlutterLean;
    float lean = sway * windLean;
    float tuftDownwashLean = sway * downwashLean;

    V2 topLean = {
        .x = View.wind->directionX * lean + downwash.x * tuftDownwashLean,
        .y = downwash.y * tuftDownwashLean,
    };

    // Past a lean of about 1.4, the second-order lowering would put the top below the root.
    float lean2 = vecLenSquared(topLean);
    if (lean2 > squared(grass::maxTuftLean)) {
        float scale = grass::maxTuftLean / sqrt(lean2);
        topLean = vecMult(topLean, scale);
        lean2 = squared(grass::maxTuftLean);
    }
    // The top drops by 1 - cos of the lean (to second order), so that the length is unchanged.
    scene::WorldPoint_ TopBase = Root;
    float topHeight = height * (1.0f - 0.5f * lean2);

    // The turn is random, so that the trampled tufts of a track do not all lie alike.
    if (Trampled) {
        float turnRad = maxFlatTurnRad * rng::drawSignedFraction(randomState);
        float c = cosine(turnRad);
        float s = sine(turnRad);
        float flatX = Trampled->directionX * c - Trampled->directionY * s;
        float flatY = Trampled->directionX * s + Trampled->directionY * c;
        float leanRad = grass::flatLeanRad * Trampled->flatFraction;
        float flatSine = sine(leanRad);
        topLean.x += flatX * flatSine;
        topLean.y += flatY * flatSine;
        topHeight *= cosine(leanRad);
    }
    TopBase.x = Root.x + topLean.x * height;
    TopBase.y = Root.y + topLean.y * height;

    // A top at root height cuts only into ground rising over (1 - lean^2 / 2) / lean per meter.
    bool isPastGroundLean = lean2 > squared(groundLean);
    if (Trampled || isPastGroundLean) {
        float topGround = get<0>(grass::findGroundHeight(Ground, TopBase.x, TopBase.y));
        float sunkGround = topGround - sink;
        TopBase.height = fmax(TopBase.height, sunkGround);
        if (Trampled)
            TopBase.height = sunkGround;
    }
    return tuple{TopBase, topHeight};
}

}        // --------------------- END namespace ---------------------


// `grass::addTuft` builds the tuft quad at `Root`, leaned by `gustStrength`, `downwash`, and
// `Trampled`, and cuts it across the screen into pieces at the outlines of the unit shadows
// `Shadows`:
//
//         top left *-------*---* top right      texture v = `textureTopV`
//                  |       |///|
//                  |  lit  |///| height         /// = inside a unit shadow
//                  |       |///|
//      bottom left *-----+-*---* bottom right   texture v = `textureBottomV`
//                      root
//                  <- width ->   height * width ratio, toward the right of the screen
//
int grass::addTuft(const grass::View_ &View,
                   const grass::GroundSample_ &GroundSample,
                   span<const float, grass::colorChannels> channelsLight,
                   scene::WorldPoint_ Root,
                   uint32_t &randomState,
                   float sizeFactor,
                   float gustStrength,
                   V2 downwash,
                   const grass::TrampledGrass_ *Trampled,
                   const grass::GroundTables_ &Ground,
                   const grass::BlockShadows_ &Shadows,
                   span<grass::Vertex_> Vertices) {

    // The downwash brightens the tufts like a gust of the same strength, up to a strength of 1.
    float push = vecLen(downwash);
    float sheenGustStrength = fmax(gustStrength, fmin(push, 1.0f));

    // With the random height alone, every area would show the same mix of tuft sizes.
    float heightSpreadFraction = rng::drawFraction(randomState);
    float baseHeight = grass::minTuftHeightM + grass::tuftHeightSpreadM * heightSpreadFraction;
    float sizeLevel = grass::findPatchNoise(Root.x / sizePatchM, Root.y / sizePatchM, sizeSalt);
    float patchSizeFactor = 1.0f + grass::maxPatchHeightFraction * (2.0f * sizeLevel - 1.0f);
    float height = baseHeight * View.sizeScale * sizeFactor * patchSizeFactor;

    float widthSpread = grass::tuftWidthRatioSpread * rng::drawFraction(randomState);
    float widthRatio = grass::minTuftWidthRatio + widthSpread;
    float halfWidth = 0.5f * height * widthRatio;

    float brightness = minBrightness + brightnessSpread * rng::drawFraction(randomState);
    bool isMirrored = rng::drawFraction(randomState) < mirrorChance;
    float leftU = isMirrored ? 1.0f : 0.0f;
    float rightU = 1.0f - leftU;

    grass::GroundSample_ Sample = varyGroundColor(GroundSample, Root.x, Root.y);

    // Bent grass shows more of its sunlit side, the top the most, and so does a trampled top.
    float flatFraction = Trampled ? Trampled->flatFraction : 0.0f;
    float sway = 1.0f - (1.0f - flatSwayFraction) * flatFraction;        // wind lean factor
    float flatSheen = flatTopSheen * flatFraction;
    float sheenScale = findSheenScale(View, Root.x, Root.y);

    // At 0 % `grass_wind`, neither the gusts nor the downwash add sheen.
    float sheen = fmin(View.wind->gustLeanScale, 1.0f) * sheenGustStrength * sway * sheenScale;
    float tuftTopShade = topShade * (1.0f + flatSheen);
    float rootSheen = 1.0f + rootGustSheen * sheen;
    float topSheen = 1.0f + topGustSheen * sheen;

    D3DCOLOR rootColor =
        makeTuftColor(View, Sample, channelsLight, rootShade * brightness, rootSheen);
    D3DCOLOR topColor =
        makeTuftColor(View, Sample, channelsLight, tuftTopShade * brightness, topSheen);
    float shadowBrightness = unitShadowShade * brightness;
    D3DCOLOR shadowRootColor = rootColor;
    D3DCOLOR shadowTopColor = topColor;

    // A lying tuft with a sunk root could flicker against the ground. TODO: confirm
    float sink = rootSinkM - (rootSinkM + flatRootLiftM) * flatFraction;
    Root.height -= sink;
    auto [TopBase, topHeight] = findTuftTop(View, Ground, Root, sink, height, gustStrength,
                                            downwash, Trampled, sway, randomState);

    // Shaded per piece, the tuft does not switch at once as a shadow edge crosses its root.
    scene::WorldPoint_ LeftRoot = offsetPoint(Root, -halfWidth, 0, View);
    scene::WorldPoint_ RightRoot = offsetPoint(Root, halfWidth, 0, View);
    grass::ShadowSpan_ Spans[grass::maxShadowSpans];
    int spanCount =
        grass::splitByUnitShadow(Shadows, LeftRoot.x, LeftRoot.y, RightRoot.x, RightRoot.y, Spans);

    // When the pieces overflow `Vertices`, the tuft is drawn whole, shaded as its leftmost piece.
    if (spanCount * grass::quadVertexCount > ssize(Vertices)) {
        spanCount = 1;
        Spans[0].endFraction = 1;
    }
    bool isAnyShaded = ranges::any_of(span(Spans, spanCount), &grass::ShadowSpan_::isShaded);
    if (isAnyShaded) {
        shadowRootColor =
            makeTuftColor(View, Sample, channelsLight, rootShade * shadowBrightness, rootSheen);
        shadowTopColor =
            makeTuftColor(View, Sample, channelsLight, tuftTopShade * shadowBrightness, topSheen);
    }
    // The quad index table (grass_draw.cpp) sets the vertex order of each piece.
    for (int i = 0; i < spanCount; i++) {
        D3DCOLOR spanRootColor = Spans[i].isShaded ? shadowRootColor : rootColor;
        D3DCOLOR spanTopColor = Spans[i].isShaded ? shadowTopColor : topColor;
        float leftOffset = (2.0f * Spans[i].startFraction - 1.0f) * halfWidth;
        float rightOffset = (2.0f * Spans[i].endFraction - 1.0f) * halfWidth;
        float spanLeftU = leftU + (rightU - leftU) * Spans[i].startFraction;
        float spanRightU = leftU + (rightU - leftU) * Spans[i].endFraction;

        int vertexIndex = i * grass::quadVertexCount;
        grass::Vertex_ *Quad = &Vertices[vertexIndex];
        scene::WorldPoint_ BottomLeft = offsetPoint(Root, leftOffset, 0, View);
        scene::WorldPoint_ BottomRight = offsetPoint(Root, rightOffset, 0, View);
        scene::WorldPoint_ TopLeft = offsetPoint(TopBase, leftOffset, topHeight, View);
        scene::WorldPoint_ TopRight = offsetPoint(TopBase, rightOffset, topHeight, View);

        bool isShown =
            buildWorldVertex(View, BottomLeft, spanRootColor, spanLeftU, textureBottomV, Quad[0]);
        isShown = isShown && buildWorldVertex(View, BottomRight, spanRootColor, spanRightU,
                                              textureBottomV, Quad[1]);
        isShown = isShown &&
                  buildWorldVertex(View, TopLeft, spanTopColor, spanLeftU, textureTopV, Quad[2]);
        isShown = isShown &&
                  buildWorldVertex(View, TopRight, spanTopColor, spanRightU, textureTopV, Quad[3]);
        if (!isShown)
            return 0;
    }
    int vertexCount = spanCount * grass::quadVertexCount;
    return vertexCount;
}
