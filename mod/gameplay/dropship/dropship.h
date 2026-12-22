// The dropship call feature lets the player call an empty dropship to a chosen point, and its
// files share the declarations below. The dropship lands and stays until it is destroyed. While it
// stands, it can bring lost squad members back and heal the units near it.
//
// Once a called dropship lands, the server creates a game building of the ship size at its
// position: the landed dropship (`building_cc_dropship`). This entity gives the dropship its hit
// points and a health bar in the team color, and makes it a target for enemies and for the
// game's guard order. It also owns the heal rays, and it is the entity under the cursor when the
// player points at the ship. The client hides the building model, and the player sees only the
// ship. When the landed dropship dies, the dropship is destroyed and the client removes the ship.
//
// The server dropship holds a `float` timer at `gc::serverDropshipTimer`. The game dropship
// update counts it down from 10 s, then places the squads. For a called dropship, the mod does
// not count it down and writes the marks below into it instead, to track the state that the
// server and client hooks share:
// - `touchdownMark`: the client ship has landed; the server hook creates the landed dropship.
// - `standingMark`: the dropship stands on the ground.
// - `destroyedMark`: the dropship was destroyed; the client hook removes the ship.
// - `removedMark`: the client ship is gone; the server hook removes the server dropship.
//
// The feature is split by side: `dropship_call.cpp` handles the player input,
// `dropship_server.cpp` the server dropship and its landed dropship, `dropship_visual.cpp` the
// client ship and the hidden building model, `dropship_reinforce.cpp` the returning squad members,
// `dropship_heal.cpp` the healing, and `dropship_guard.cpp` the guard order on a called dropship
// and the retreat key. `dropship_faction.cpp` hooks the server dropship constructor
// (gc_dropships.h) to fix the model of some mission-script dropships.
//
// Addresses are locations in the game executable; offsets are byte positions inside game
// objects. Game positions are `float[3]` arrays in (x, height, y) order.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <tuple>

#include "core_api.h"
#include "gc_dropships.h"
#include "gc_entities.h"
#include "gc_path_search.h"
#include "gc_sessions.h"
#include "gc_squads.h"
#include "fast_math.h"

namespace drop {

// Scale of `gc::dropshipRadiusM` for called dropships, so that they can land closer together.
constexpr float calledDropshipRadiusFactor = 0.5f;
// Radius of the ground disc under a called dropship, marked as cliff for route searches.
constexpr float calledDropshipObstacleM = gc::dropshipRadiusM * calledDropshipRadiusFactor;
// Pause of the reinforcement and heal of a squad after it loses hit points or fires; chosen.
constexpr double combatPauseSec = 3.0;
// Ranges of the reinforcement and heal from the center of a called dropship; chosen.
constexpr float groundRangeM = 80.0f;
constexpr float aircraftRangeM = 180.0f;
// States of a called dropship in its server dropship timer (file overview).
constexpr float touchdownMark = 0.0f;
constexpr float standingMark = -1.0f;
constexpr float destroyedMark = -2.0f;
constexpr float removedMark = -3.0f;

// `drop::getSessionSquads` returns the squads of the server `session`, one per squad slot, with
// `gc::maxSquadSlots` slots; an empty slot holds null.
inline std::span<void *const, gc::maxSquadSlots> getSessionSquads(const void *session) {
    void *const *slots = gc::getPointerArray(session, gc::serverSessionSquadSlots);
    std::span<void *const, gc::maxSquadSlots> squads(slots, gc::maxSquadSlots);
    return squads;
}


// `drop::isSameSpot` tells whether `point` lies within `sameSpotM` of `spot`, so that an entity
// there counts as standing on the spot of a called dropship.
inline bool isSameSpot(V2 point, V2 spot) {
    constexpr float sameSpotM = 1.0f;        // chosen
    bool isSame = vecLenSquared(vecSub(point, spot)) <= squared(sameSpotM);
    return isSame;
}


// `drop::isAircraftType` tells whether the entity type `type` has the aircraft terrain class.
inline bool isAircraftType(const void *type) {
    bool isAircraft = gc::readByte(type, gc::typeTerrainClass) == gc::aircraftTerrainClass;
    return isAircraft;
}


// `drop::sumCombatTotals` returns the summed hit points of the members of a server squad, which
// fall on damage, and the summed next fire times of the armed ones, which rise when they fire.
inline std::tuple<int, double> sumCombatTotals(const void *squad) {
    int hitPointSum = 0;
    double fireTimeSum = 0.0;
    for (const void *member : gc::getSquadMembers(squad)) {
        hitPointSum += gc::readI16(member, gc::entityHitPoints);
        const void *weapon = gc::readPointer(member, gc::entityWeapon);
        if (weapon)
            fireTimeSum += gc::readFloat(weapon, gc::weaponNextFireTime);
    }
    return {hitPointSum, fireTimeSum};
}


// `drop::installServerHooks` hooks the server dropship update and the entity death, for the heal
// and, with `isReinforcementOn`, the reinforcement. Returns false if the update hook fails.
[[nodiscard]] bool installServerHooks(api::InstallHookFunction installGameHook,
                                      bool isReinforcementOn);

// `drop::findCalledServerShip` returns the server dropship with the special object `id`, or
// null if that object does not exist or is not a called dropship.
void *findCalledServerShip(int id);

// `drop::isLanded` tells whether an entity of `type` at `position` (a game position) is the
// landed dropship of a called dropship. Only the 32 most recent landings are recorded.
bool isLanded(const void *type, const float *position);

// `drop::installFactionFix` gives the Order model to the dropships of base game mission scripts
// that name the Crayven force but land Order units. It works with `dropship_reinforce` off too.
void installFactionFix(api::InstallHookFunction installGameHook);

// `drop::installHealHooks` stops the Command APC heal while `dropship_reinforce` is on, and
// removes the smoke of healed aircraft. `drop::installServerHooks` installs the dropship heal.
void installHealHooks(api::InstallHookFunction installGameHook);

// `drop::installVisualHooks` hooks three client functions, so that called dropships are held
// landed, and their buildings show no model and leave no wreck. Logs failures.
void installVisualHooks(api::InstallHookFunction installGameHook);

// `drop::reinforceNear` brings back a lost member of each idle, moving, searching, attacking, or
// guarding player squad of `team` near the game position `center`, after a wait per unit type.
void reinforceNear(void *session, const float *center, uint8_t team);

// `drop::healNear` heals, at most once per second, the damaged members of squads allied to `team`
// within range of the game position `center`, with a heal ray to each healed unit.
void healNear(void *session, const float *center, uint8_t team);

// `drop::findStanding` returns the center and the team of the standing called dropship with
// `point` in its ground disc, or nothing if there is none.
std::optional<std::tuple<V2, uint8_t>> findStanding(V2 point);

// `drop::installReinforceHook` hooks the client handler of squad member lists, so that the squad
// charges and selection are restored when a member comes back. Returns false on failure.
[[nodiscard]] bool installReinforceHook(api::InstallHookFunction installGameHook);

// `drop::isCalledUnderCursor` tells whether the entity under the mouse cursor, which
// `gameInterface` holds at `gc::interfaceCursorEntityId`, is a landed dropship.
bool isCalledUnderCursor(const void *gameInterface);

// `drop::handleRetreatKey` moves the range key off R while `isRetreatOn`. An R press then builds
// into `order` the guard order on the nearest called dropship, if `nextMode` is `gc::modeStays`.
void handleRetreatKey(void *gameInterface, void *order, bool isRetreatOn, int nextMode);

// `drop::installGuardHooks` hooks the order builder, for the guard order on a clicked called
// dropship, and the squad move, for guard moves off its 30 m disc; false if the first hook fails.
[[nodiscard]] bool installGuardHooks(api::InstallHookFunction installGameHook);

}
