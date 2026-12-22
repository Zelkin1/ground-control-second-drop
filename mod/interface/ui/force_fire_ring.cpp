// Force-fire range rings: while the force-fire (attack ground) key is held, a red dotted line
// around each selected artillery squad shows where its first armed member can hit, centered on
// the mean member position. In each direction, the distance from the center to the line is the
// shell reach over the ground there. No line is drawn for squads without artillery. The cursor
// hook in mod/gameplay/dropship/dropship_call.cpp calls `fire::drawRings` while the cursor is
// over the game view in the normal interface mode.
//
// The addresses in the comments below are code addresses in gc.exe.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <tuple>

#include "interface.h"
#include "game_textures.h"
#include "gc_application.h"
#include "gc_entities.h"
#include "gc_markers.h"
#include "gc_input.h"
#include "gc_interface.h"
#include "gc_path_search.h"
#include "gc_sessions.h"
#include "vector.h"
#include "fast_math.h"

using namespace std;

namespace {

// Number of shell reach estimates in `findArcReachM`. TODO: confirm why 6 are enough.
constexpr int reachPassCount = 6;
constexpr int maxRingRadii = 32;             // chosen limit of radii with reused markers
constexpr int maxRingsPerRadius = 16;        // chosen limit of drawn markers of one radius

constexpr const char *ringTexturePath =
    "gfx/ingameinterface/colorsandmarkers/sp_dotted_marker_enemy.tga";

// Outline markers of one radius, built when first needed and reused in later frames.
struct RingSet_ {
    float radiusM;                         // weapon range, which sets the point count
    int builtCount;                        // markers built so far
    int usedCount;                         // markers drawn in the current frame
    void *rings[maxRingsPerRadius];        // from `gc::buildGroundOutline()`
};

constinit game_tex::KeptTexture_ KeptRingTexture = {};
constinit RingSet_ RingSets[maxRingRadii] = {};

constinit int RingSetCount = 0;


// `isForceFireKeyDown` tells whether the force-fire key is held, with the same test as the
// game's normal mode handler.
bool isForceFireKeyDown() {
    if (gc::areKeysBlocked())
        return false;

    int code = gc::readForceFireKeyCode();
    const uint8_t *states = gc::getKeyStates();
    bool isDown = states[code] != 0;
    return isDown;
}


// `getLaunchHeightM` returns the shell launch height of `entity`: its shown height plus the
// offsets that the aimer arc solver (0x4fb770) adds for the first muzzle.
float getLaunchHeightM(const void *entity) {
    const float *positionField = gc::getFieldAddress(entity, gc::clientEntityShownPosition);
    const void *unitType = gc::readPointer(entity, gc::clientEntityType);
    float height = positionField[1] + gc::readFloat(unitType, gc::typeChildOffsetHeight);
    if (gc::readByte(unitType, gc::typeHasBarrel) == 0)
        return height;

    height += gc::readFloat(unitType, gc::typeBarrelOffsetHeight);
    const void *fireOffsets = gc::readPointer(unitType, gc::typeFireOffsets);
    if (fireOffsets)
        height += gc::readFloat(fireOffsets, gc::fireOffsetHeight);
    return height;
}


// `measureSquadReach` returns the mean member position of `squad` on the map, and the weapon
// range and shell launch height of its first armed member, or nothing for a squad without
// artillery: when that member has no ballistic weapon with a positive range.
[[nodiscard]] optional<tuple<V2, float, float>> measureSquadReach(const void *squad) {
    V2 sum = {};
    int count = 0;
    const void *armedEntity = nullptr;
    for (int id : gc::getMemberIds(squad)) {
        const void *entity = gc::findClientEntity(id);
        if (!entity)
            continue;

        sum = vecAdd(sum, gc::readShownPosition(entity));
        count++;
        if (!armedEntity && gc::readPointer(entity, gc::clientEntityWeaponData))
            armedEntity = entity;
    }
    if (count == 0 || !armedEntity)
        return nullopt;

    // TODO: confirm why only the weapon of the first armed member counts.
    const void *weaponData = gc::readPointer(armedEntity, gc::clientEntityWeaponData);
    const void *moverData = gc::readPointer(weaponData, gc::weaponRecordMover);
    float rangeM = gc::readFloat(weaponData, gc::weaponRecordRange);
    bool isBallistic = gc::readInt(moverData, gc::moverDataKind) == gc::ballisticMoverKind;
    if (!isBallistic || rangeM <= 0.0f)
        return nullopt;

    V2 center = vecMult(sum, 1.0f / count);
    float launchHeightM = getLaunchHeightM(armedEntity);
    return tuple{center, rangeM, launchHeightM};
}


// `findArcReachM` returns how far a shell launched at `launchHeightM` by a weapon of range
// `rangeM` reaches from `center` toward `direction`, a unit vector, over the ground there.
float findArcReachM(V2 center, float rangeM, float launchHeightM, V2 direction) {
    // As in the arc solvers (0x4fb5a0, 0x4fb680), a shell leaves at `sqrt(g * Range)`, the speed
    // of a 45 degree shot, and reaches a height `h` only within `sqrt(Range^2 - 2 * Range * h)`.
    float reachM = rangeM;

    // The height depends on the reach: each pass reads the ground at the previous estimate.
    for (int i = 0; i < reachPassCount; i++) {
        V2 point = vecAdd(center, vecMult(direction, reachM));
        float gap = gc::getGroundHeight(point.x, point.y) - launchHeightM;
        float reach2 = squared(rangeM) - 2.0f * rangeM * gap;
        reachM = reach2 > 0.0f ? sqrt(reach2) : 0.0f;

        // The server range test also caps the reach at `Range`.
        reachM = min(reachM, rangeM);
    }
    return reachM;
}


// `shapeArcOutline` spreads the points of `outline` evenly around `center`, each at the reach in
// its direction of a shell launched at `launchHeightM` by a weapon of range `rangeM`.
void shapeArcOutline(void *outline, V2 center, float rangeM, float launchHeightM) {
    span<V2> Points = gc::getGroundOutlinePoints(outline);
    int count = ssize(Points);
    for (int i = 0; i < count; i++) {
        float angle = 2.0f * pi * i / count;

        V2 direction = {
            .x = sin(angle),
            .y = cos(angle),
        };

        float reachM = findArcReachM(center, rangeM, launchHeightM, direction);
        Points[i] = vecMult(direction, reachM);
    }
}


// `takeRing` returns an outline marker of `radiusM` that is not yet drawn in the current frame,
// or `nullptr` at a limit, and builds missing markers and the sets of new radii in `Sets`.
void *takeRing(float radiusM, span<RingSet_, maxRingRadii> Sets, int &setCount) {
    RingSet_ *Set = nullptr;
    for (int i = 0; i < setCount; i++) {
        if (Sets[i].radiusM == radiusM)
            Set = &Sets[i];
    }
    if (!Set) {
        if (setCount == maxRingRadii)
            return nullptr;
        Set = &Sets[setCount];
        setCount++;
        Set->radiusM = radiusM;
    }
    // The limits bound the game heap taken by the markers, which are never freed.
    if (Set->usedCount == maxRingsPerRadius)
        return nullptr;

    // Each ring of a frame needs its own marker: the game queues pointers to the marker lines.
    if (Set->usedCount == Set->builtCount) {
        Set->rings[Set->builtCount] = gc::buildGroundOutline(radiusM);
        Set->builtCount++;
    }
    void *ring = Set->rings[Set->usedCount];
    Set->usedCount++;
    return ring;
}

}        // --------------------- END namespace ---------------------


// `fire::drawRings` marks all ring markers as unused in the current frame, then shapes and draws
// one marker per selected artillery squad while the force-fire key is held.
void fire::drawRings(const void *gameInterface) {
    for (int i = 0; i < RingSetCount; i++) {
        RingSets[i].usedCount = 0;
    }
    if (!isForceFireKeyDown())
        return;

    // A mission load frees all textures, and `game_tex::getOrLoad` then loads this one again.
    void *ringTexture = game_tex::getOrLoad(KeptRingTexture, ringTexturePath);
    if (!ringTexture)
        return;

    // The client squads give the selection, the members, and their weapon data.
    const void *node = gc::readPointer(gameInterface, gc::interfaceSquadList);
    while (node) {
        const void *squad = gc::readPointer(node, gc::nodeObject);
        node = gc::readPointer(node, gc::nodeNext);
        if (gc::readByte(squad, gc::clientSquadIsSelected) == 0)
            continue;

        optional<tuple<V2, float, float>> reach = measureSquadReach(squad);
        if (!reach)
            continue;

        auto [center, rangeM, launchHeightM] = *reach;
        void *ring = takeRing(rangeM, RingSets, RingSetCount);
        if (!ring)
            continue;
        shapeArcOutline(ring, center, rangeM, launchHeightM);
        gc::drawGroundRing(ring, center.x, center.y, ringTexture);
    }
}
