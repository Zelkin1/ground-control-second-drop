// Game weeds: while the `grass_hide_game_weeds` setting is on, the map load leaves out the weed
// props. Weed props are the grass models that the mission prop lists place on the ground.

#include <cstdint>

#include "mod.h"
#include "text.h"
#include "graphics.h"
#include "gc_application.h"
#include "gc_drawing.h"

using namespace std;

namespace {

// `CL_Session::CreateProps` (0x4a1b30) creates each prop of the `<mission>.PRP` list with
// `CL_Session::CreateProp` (0x4a4280, thiscall: session, name, position, angle; `ret 0xc`), and
// stops the map load at a `nullptr` result. A call from that loop returns at
// `createPropsReturnAddress`; the wreck props of dead entities come from other callers.
// The weed props of the base missions are `D_weeds_01` to `D_weeds_03`, `W_weeds_01`, and
// `W_weeds_02`, without collision: about 30600 of the 50600 props.

constexpr const char *weedNamePart = "_weeds_";        // in each weed prop name, in any case
// TODO: confirm that `CL_Session::CreateProps` uses the result only for the `nullptr` test.
constexpr uintptr_t skippedPropResult = 1;        // not `nullptr`, which would stop the map load

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::CreatePropFunction createProp = nullptr;
};

constinit Originals_ Orig;

constinit int HiddenWeedCount = 0;        // left out since the previous `logHiddenWeeds` call
constinit const settings::ModConfig_ *WeedConfig = nullptr;


// `hookCreateProp` creates the prop `Name` at `position` as the game does, but counts and
// leaves out a weed prop of the mission prop list with `grass_hide_game_weeds`.
void *__thiscall hookCreateProp(void *session,
                                const gc::GameString_ *Name,
                                const float *position,
                                float angle) {

    uintptr_t returnAddress = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    bool isMapProp = returnAddress == gc::createPropsReturnAddress;
    bool isHiding = WeedConfig->areGameWeedsHidden;
    bool hasText = (Name != nullptr) && (Name->text != nullptr);
    bool isWeed = hasText && containsIgnoringCase(Name->text, weedNamePart);

    if (isMapProp && isHiding && isWeed) {
        HiddenWeedCount++;
        return reinterpret_cast<void *>(skippedPropResult);
    }
    return Orig.createProp(session, Name, position, angle);
}

}        // --------------------- END namespace ---------------------


// `grass::logHiddenWeeds` logs how many weed props were left out since its previous call, and
// resets the count.
void grass::logHiddenWeeds() {
    if (HiddenWeedCount > 0) {
        mod::writeLog("grass: game weeds: %d weed props not created since the previous map load",
                      HiddenWeedCount);
    }
    HiddenWeedCount = 0;
}


// `grass::installWeedHook` hooks the prop creation, and stores `Config` for the
// `grass_hide_game_weeds` setting.
void grass::installWeedHook(api::InstallHookFunction installGameHook,
                            const settings::ModConfig_ &Config) {

    WeedConfig = &Config;
    Orig.createProp = mod::installTypedHook<&hookCreateProp>(
        installGameHook, gc::createPropAddress, gc::createPropStolenBytes);
    if (!Orig.createProp)
        mod::writeLog("grass: hook of the prop creation failed: the game weeds are not left out");
}
