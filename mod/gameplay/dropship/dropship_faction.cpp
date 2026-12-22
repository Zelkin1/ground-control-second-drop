// This file fixes the dropship model in mission scripts. Some `Dropship` actions in the base
// game mission scripts name the Crayven force for dropships that land Order units, and the game
// then shows them with the Crayven model. The mod hooks the server dropship constructor and
// gives these known drops the Order faction instead. This fix has no setting.
//
// The script action `Dropship` reads a force name, a position (x, z) and a rotation (parser
// 0x519100, case 8). Its perform function (0x51a110, case 8) turns the name into a faction with
// `Types::ForceTypeForName` (0x427b90), then calls the server dropship constructor. The server
// dropship holds the faction at offset 0x30, and its send function (0x50cc60) sends it to the
// clients. The client dropship visual (0x4da180) then loads `CC_`, `WC_` or
// `PX_Combatdropper.mdl` by this faction. Game faction numbers (0 Crayven, 1 Order, 2 Phoenix)
// match the `sim::Faction` values of pathfinding.h.
//
// Only the listed drops change; in custom missions with the same error, the Crayven model is used.

#include <cstdint>
#include <cstring>

#include "mod.h"
#include "dropship.h"
#include "pathfinding.h"
#include "fast_math.h"
#include "text.h"
#include "gc_dropships.h"

using namespace std;

// The server dropship constructor starts with `push -1` (2 bytes) and `push 0x600499` (5 bytes).
// Its hook overwrites these whole instructions (`serverDropshipConstructStolenBytes`).

namespace {

// Largest distance between a dropship and a listed drop that still matches it; chosen value.
constexpr float sameDropM = 1.0f;

// A `Dropship` script action that names the wrong force, which passes its position unchanged.
struct WrongFactionDrop_ {
    const char *mapFileName;        // file name of the map, without folders
    float x;                        // x value of the action, and of the game position (x, 0, z)
    float y;                        // z value of the action, and of the game position
};

// Drops that name CRAYVEN but land Order units (docs/game/dropships.md, "Script dropships").
constexpr WrongFactionDrop_ wrongFactionDrops[] = {
    {
        .mapFileName = "MISSION8.SLP",
        .x = 1144.320435f,
        .y = 1521.652954f,
    },
    {
        .mapFileName = "MISSION8.SLP",
        .x = 3199.545654f,
        .y = 1296.669434f,
    },
    {
        .mapFileName = "MISSION14.SLP",
        .x = 4167.258301f,
        .y = 2565.284424f,
    },
    {
        .mapFileName = "MISSION14.SLP",
        .x = 3778.993652f,
        .y = 2572.156494f,
    },
    {
        .mapFileName = "W_MISSION15.SLP",
        .x = 4187.827148f,
        .y = 839.576721f,
    },
    {
        .mapFileName = "W_MISSION15.SLP",
        .x = 3299.840088f,
        .y = 2798.719727f,
    },
    {
        .mapFileName = "M4.SLP",
        .x = 5183.356445f,
        .y = 3532.402588f,
    },
    {
        .mapFileName = "M4.SLP",
        .x = 5359.517090f,
        .y = 3532.402588f,
    },
    {
        .mapFileName = "M4.SLP",
        .x = 5281.477539f,
        .y = 3410.944092f,
    },
    {
        .mapFileName = "M9.SLP",
        .x = 3220.0f,
        .y = 3271.0f,
    },
};

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::ServerDropshipConstructFunction serverDropshipConstruct = nullptr;
};

constinit Originals_ Orig;


// `isWrongFactionDrop` tells whether a dropship at `position` (a game position) on the map loaded
// from `mapPath` is one of `wrongFactionDrops`.
bool isWrongFactionDrop(const float *position, const char *mapPath) {
    // Only the file name counts: the folders of Dark Conspiracy maps are unknown (TODO: confirm).
    int nameIndex = findFolderLength(mapPath);
    const char *name = &mapPath[nameIndex];
    for (const WrongFactionDrop_ &Drop : wrongFactionDrops) {
        // The map path mixes cases ("MISSION14.slp"), while the listed names are upper case.
        if (_stricmp(Drop.mapFileName, name) != 0)
            continue;

        V2 offset = V2{
            .x = position[0] - Drop.x,
            .y = position[2] - Drop.y,
        };

        if (vecLenSquared(offset) <= squared(sameDropM))
            return true;
    }
    return false;
}


// `hookServerDropshipConstruct` gives the script dropships in `wrongFactionDrops` the Order
// faction in place of Crayven, with a log line, then runs the game constructor.
void *__thiscall hookServerDropshipConstruct(void *dropship,
                                             const float *position,
                                             float direction,
                                             int faction,
                                             int team,
                                             const gc::GameString_ *Name,
                                             int flag,
                                             int spawnFlag) {

    // Only script drops (call at 0x51ab4f) pass a negative team, defined in the low byte alone.
    bool isScriptDrop = static_cast<int8_t>(team) < 0;
    if (isScriptDrop && faction == static_cast<int>(sim::Faction::CRAYVEN) &&
        isWrongFactionDrop(position, maps::getMapName())) {
        faction = static_cast<int>(sim::Faction::ORDER);
        mod::writeLog(
            "dropship: faction fix: Order faction set for the script dropship at (%.1f, %.1f)",
            position[0], position[2]);
    }
    void *constructedDropship = Orig.serverDropshipConstruct(dropship, position, direction,
                                                             faction, team, Name, flag, spawnFlag);
    return constructedDropship;
}

}        // --------------------- END namespace ---------------------


// `drop::installFactionFix` hooks the server dropship constructor. It works with or without
// the dropship call feature.
void drop::installFactionFix(api::InstallHookFunction installGameHook) {
    Orig.serverDropshipConstruct = mod::installTypedHook<&hookServerDropshipConstruct>(
        installGameHook, gc::serverDropshipConstructAddress,
        gc::serverDropshipConstructStolenBytes);
    if (!Orig.serverDropshipConstruct)
        mod::writeLog(
            "dropship: hook of the server dropship constructor failed: no dropship faction fix");
}
