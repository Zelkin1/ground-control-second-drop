// Hit slowdown setting (`disablehitslow`): damage does not slow units. For each
// projectile that ends within a 4 m box around a unit, the game adds 1 s, up to 4 s, to the
// unit's slow timer. While the timer runs, the speed effects function of the game (0x4fb940)
// lowers the top speed (x0.5 Crayven, x0.9 Order, x0.75 Phoenix); a hook hides the timer from it.

#include <algorithm>

#include "mod.h"
#include "gameplay.h"
#include "gc_application.h"
#include "gc_entities.h"

using namespace std;

namespace {

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::SpeedEffectsFunction speedEffects = nullptr;
};

constinit Originals_ Orig;

// The hook reads `disablehitslow` from the mod config at each call.
constinit const settings::ModConfig_ *HookConfig = nullptr;


// `hookSpeedEffects` leaves out the slowdown while `disablehitslow` is on: it runs the speed
// effects with the slow timer run out, then sets the timer as the game countdown would.
void __thiscall hookSpeedEffects(void *entity) {
    if (!HookConfig->isHitSlowdownDisabled) {
        Orig.speedEffects(entity);
        return;
    }
    float slowSec = gc::readFloat(entity, gc::entitySlowSec);
    gc::writeFloat(entity, gc::entitySlowSec, gc::runOutSlowSec);
    Orig.speedEffects(entity);

    // Other readers of the timer still see it count down. TODO: confirm which code reads it.
    float remainingSec = max(slowSec - gc::readFrameSec(), 0.0f);
    gc::writeFloat(entity, gc::entitySlowSec, remainingSec);
}

}        // --------------------- END namespace ---------------------


// `slow::installHook` hooks the speed effects function of the game, also while `disablehitslow`
// is off, so that a change in the options needs no game restart.
void slow::installHook(api::InstallHookFunction installGameHook,
                       const settings::ModConfig_ &Config) {
    HookConfig = &Config;
    Orig.speedEffects = mod::installTypedHook<&hookSpeedEffects>(
        installGameHook, gc::speedEffectsAddress, gc::speedEffectsStolenBytes);
    if (!Orig.speedEffects)
        mod::writeLog("hit_slowdown: hook of the speed effects failed: hit units still slow down");
}
