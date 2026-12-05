#ifndef GAMEPLAY_H
#define GAMEPLAY_H

// Gameplay changes (mod/gameplay/). Each install function logs the hooks that fail. The hooks
// are installed with the feature off too, and each one reads its setting at each call. A setting
// changed in the options then needs no game restart. `apc_exit_install_hooks`,
// `search_budget_install_hook`, and `dropship_install_faction_fix` have no setting.

#include <stdbool.h>

#include "core_api.h"
#include "settings.h"

void reverse_order_install_hook(InstallHookFunction install_hook, const ModConfig *config);
void crush_install_hook(InstallHookFunction install_hook);
void hit_slowdown_install_hook(InstallHookFunction install_hook, const ModConfig *config);
void search_budget_install_hook(InstallHookFunction install_hook);
// `tree_removal_install_hook` hooks the prop list load. While `remove_map_trees` is on, the hook
// removes the map trees, keeps the other plants without collision, and frees the map cells that
// all of them block. A changed setting applies at the next mission start.
void tree_removal_install_hook(InstallHookFunction install_hook, const ModConfig *config);
// `procedural_trees_install_hook` hooks the client world set-up. While `remove_map_trees` and
// `procedural_trees` are both on, the hook plants trees in woods and clearings, and hands them to
// the procedural tree draw (graphics.h). These trees have no collision. A change to these two
// settings, `procedural_tree_density`, or `procedural_tree_clumps` applies at the next mission
// start.
void procedural_trees_install_hook(InstallHookFunction install_hook, const ModConfig *config);
// `procedural_trees_clear_map_prop_counts` and `procedural_trees_count_map_prop` count the map
// props of each texture-only tree model. The planted trees use the models in the same proportions,
// or a default mix when the map has none. While `tree_removal.c` removes the map trees, it clears
// the counts first, then passes the upper-case model name of each plant prop.
void procedural_trees_clear_map_prop_counts(void);
void procedural_trees_count_map_prop(const char *upper_name);
// `apc_exit_install_hooks` makes infantry leave a Command APC toward its move destination or
// attack target: first 45 degrees to one side of that direction, then 45 degrees to the other
// side, with the two back diagonals as fallbacks.
void apc_exit_install_hooks(InstallHookFunction install_hook);
// `crush_note_frame` runs each frame. It runs the run-over kills while `is_active` and the
// `crush` switch is on, and clears their unit lists otherwise.
void crush_note_frame(bool is_active);
// `squad_boarding_note_frame` runs once per frame. While `is_active` (a mission runs and the mod
// is on) and `squadboarding` is on, it boards the rest of each squad that has a member in a
// carrier.
void squad_boarding_note_frame(bool is_active);

void dropship_install_call_hooks(InstallHookFunction install_hook, const ModConfig *config);
// `dropship_is_call_on` returns whether the `dropship_reinforce` setting is on: the dropship call,
// the reinforcement and heal near called dropships, and their range rings. It returns false
// before `dropship_install_call_hooks` runs.
bool dropship_is_call_on(void);
// `dropship_install_faction_fix` gives the Order model to the base game script dropships that
// name the Crayven force but land Order units.
void dropship_install_faction_fix(InstallHookFunction install_hook);
// `dropship_queue_call_badge` queues the number of calls left as a badge on the dropship button,
// when the button was shown in this frame. The badge appears in the next frame.
void dropship_queue_call_badge(void);
// `dropship_install_heal_hook` installs the hooks that stop the Command APC heal, and let healed
// aircraft lose their hurt smoke on the clients, while `dropship_is_call_on`. The heal around
// called dropships runs in the dropship server hooks; `dropship_install_call_hooks` installs
// them.
void dropship_install_heal_hook(InstallHookFunction install_hook);
// `dropship_reset_calls` gives the mission its full number of dropship calls: one call for every
// two dropship buttons, rounded up. The core calls it at each map load, including the load of a
// saved game.
void dropship_reset_calls(void);
// `dropship_keep_blocked_discs` keeps a copy of the blocked-disc records outside the core. A core
// reload unloads the records with the core; without them, a dropship called before the reload
// would leave its ground blocked once destroyed. `stop_core` calls it; it keeps nothing before the
// first map load.
void dropship_keep_blocked_discs(void);
// `dropship_restore_blocked_discs` puts the copy from `dropship_keep_blocked_discs`, if any, back
// into the records, and frees it. It must run after `bridge_note_map_loaded`; otherwise,
// `maps_select_map_clearance` would clear the restored records. A copy from a core with another
// record layout is dropped.
void dropship_restore_blocked_discs(void);

#endif
