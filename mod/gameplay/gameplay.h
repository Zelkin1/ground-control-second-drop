// This header exposes the gameplay changes in mod/gameplay/ to the rest of the mod. Each install
// function logs the hooks that fail. The hooks are installed with the feature off too, and each
// one reads its setting at each call, so that a setting changed in the options needs no game
// restart. `apc::installHooks`, `budget::installHook`, and `drop::installFactionFix` have no
// setting.
#pragma once

#include "core_api.h"
#include "settings.h"

// Backward moves (reverse_order.cpp).
namespace reverse_order {

// `reverse_order::installHook` hooks the move order and the move queue, and stores the address
// of `Config`, so that squads ordered while the `reverse_key` key is held drive backward.
void installHook(api::InstallHookFunction installGameHook, const settings::ModConfig_ &Config);

}

// Run-over kills (crush.cpp).
namespace crush {

// `crush::installHook` hooks the unit physics step. The hook records the enemy foot units that
// touch a moving ground vehicle, and `crush::noteFrame` kills them.
void installHook(api::InstallHookFunction installGameHook);

// `crush::noteFrame`, called once per frame, kills the units run over while `isActive` (mission
// running, mod on, `crush` switch on); otherwise, it clears the unit lists that the hook tests.
void noteFrame(bool isActive);

}

// Hit slowdown (hit_slowdown.cpp).
namespace slow {

// `slow::installHook` hooks the speed effects of each unit, and stores the address of `Config`.
// While `disablehitslow` is on, damage does not slow units.
void installHook(api::InstallHookFunction installGameHook, const settings::ModConfig_ &Config);

}

// Squad route search budget (search_budget.cpp).
namespace budget {

// `budget::installHook` hooks the path search update, so that the game's squad route
// search runs `maxSearchExpansions` node expansions per frame instead of 60.
void installHook(api::InstallHookFunction installGameHook);

}

// APC exit side (apc_exit.cpp).
namespace apc {

// `apc::installHooks` makes infantry leave a Command APC toward its move or attack target: 45
// degrees to one side, then the other, then the two back diagonals.
void installHooks(api::InstallHookFunction installGameHook);

}

// Squad boarding (squad_boarding.cpp).
namespace boarding {

// `boarding::noteFrame` boards the rest of each squad with a member in a carrier, once per
// frame while `isActive` (mission running, mod on, `squadboarding` on). With `isActiveTestOn`
// (`boardingactivetest`), units that the game marks inactive are not boarded.
void noteFrame(bool isActive, bool isActiveTestOn);

}

// Called dropships and the dropship faction fix (dropship/).
namespace drop {

// `drop::installCallHooks` installs the dropship call, reinforcement, heal, and guard order hooks,
// and stores the address of `Config`. A failed required hook stops the install.
void installCallHooks(api::InstallHookFunction installGameHook,
                      const settings::ModConfig_ &Config);

// `drop::isCallOn` returns whether `dropship_reinforce` is on (the call, the reinforcement and
// heal, and their range rings). Valid once `drop::installCallHooks` has run.
bool isCallOn();

// `drop::installFactionFix` gives the Order model to the dropships of base game mission scripts
// that name the Crayven force but land Order units.
void installFactionFix(api::InstallHookFunction installGameHook);

// `drop::queueCallBadge` queues the number of calls left as a badge on the dropship button,
// when the button was shown in the current frame. The badge appears in the next frame.
void queueCallBadge();

// `drop::installHealHooks` stops the Command APC heal while `drop::isCallOn`, and removes the
// smoke of healed aircraft. `drop::installCallHooks` installs the dropship heal.
void installHealHooks(api::InstallHookFunction installGameHook);

// `drop::noteMapLoaded` resets the count of calls made, so that a new map starts with all its
// calls.
void noteMapLoaded();

// `drop::storeBlockedDiscs`, called by `stopCore`, copies the blocked-disc records out of the core
// while a map is loaded, so that a dropship called before a core reload unblocks its disc later.
void storeBlockedDiscs();

// `drop::restoreBlockedDiscs` moves the copy made by `drop::storeBlockedDiscs` into the records,
// after `bridge::noteMapLoaded`, which clears them; a copy of another record layout is dropped.
void restoreBlockedDiscs();

}
