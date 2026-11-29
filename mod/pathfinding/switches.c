// On/off switches of the mod features and their command line names. docs/SWITCHES.md
// describes what each switch changes. The values below are the defaults.
#include <string.h>

#include "sim.h"

bool are_lanes_on = true;
bool is_formation_keeping_on = true;
bool is_smooth_on = true;
bool is_wide_bend_on = true;
bool is_driving_on = true;
bool is_detour_on = true;
bool is_park_reroute_on = true;
bool is_park_robust_on = true;
bool is_set_up_accumulate_on = false;   // off: spreading a set-up over ticks delays the squad
                                        // start
bool is_full_search_on = true;
bool is_set_up_threads_on = true;
bool is_fast_swap_on = true;
bool is_infantry_square_on = true;
bool is_smoothing_stop_on = true;
bool is_tight_bend_on = true;
bool is_faction_tuning_on = true;
bool is_orca_on = true;
bool is_orca_skip_on = true;
bool are_infantry_mates_ignored = false;
bool is_infantry_stamp_on = false;
bool is_squad_boarding_on = false;
bool is_smooth_reorder_on = true;
bool is_friend_coordination_on = true;
bool are_boarders_ignored = true;
bool is_parked_push_on = true;
bool is_squad_friend_on = true;
bool is_game_layout_on = true;
bool is_free_parking_on = true;
bool is_whole_parked_on = true;
bool is_move_ahead_on = true;
bool is_late_yield_on = true;
bool is_close_pass_on = true;
bool is_pass_on = true;
bool is_side_by_side_on = true;
bool is_teleport_guard_on = true;
bool is_turn_approach_on = true;
bool is_yield_predict_on = true;
bool is_reroute_anchor_on = true;
bool is_keep_order_on = true;
bool is_click_deselect_on = true;
bool is_avoid_parked_on = true;
bool is_middle_rotate_on = true;
bool is_group_focus_on = true;          // read only by the game mod (gcmod.ini `groupfocus`),
                                        // since the simulator has no player interface
bool is_group_center_on = true;         // read only by the game mod (gcmod.ini `groupcenter`)
bool is_reverse_on = true;
bool is_crush_on = true;
bool is_neural_pathing_on = false;
bool is_parallel_planning_on = true;
bool is_neural_game_reach_on = false;

// Command line name of a switch, and the flag that it sets.
typedef struct {
    const char *name;
    bool *value;
} OnOffSwitch;


static const OnOffSwitch ON_OFF_SWITCHES[] = {
    {
        .name = "--driving",
        .value = &is_driving_on,
    },
    {
        .name = "--smooth",
        .value = &is_smooth_on,
    },
    {
        .name = "--widebends",
        .value = &is_wide_bend_on,
    },
    {
        .name = "--formation",
        .value = &is_formation_keeping_on,
    },
    {
        .name = "--lanes",
        .value = &are_lanes_on,
    },
    {
        .name = "--detour",
        .value = &is_detour_on,
    },
    {
        .name = "--parkreroute",
        .value = &is_park_reroute_on,
    },
    {
        .name = "--parkrobust",
        .value = &is_park_robust_on,
    },
    {
        .name = "--setupaccumulate",
        .value = &is_set_up_accumulate_on,
    },
    {
        .name = "--fullsearch",
        .value = &is_full_search_on,
    },
    {
        .name = "--setupthreads",
        .value = &is_set_up_threads_on,
    },
    {
        .name = "--fastswap",
        .value = &is_fast_swap_on,
    },
    {
        .name = "--infantrysquare",
        .value = &is_infantry_square_on,
    },
    {
        .name = "--smoothstop",
        .value = &is_smoothing_stop_on,
    },
    {
        .name = "--tightbends",
        .value = &is_tight_bend_on,
    },
    {
        .name = "--factiontuning",
        .value = &is_faction_tuning_on,
    },
    {
        .name = "--orca",
        .value = &is_orca_on,
    },
    {
        .name = "--orcaskip",
        .value = &is_orca_skip_on,
    },
    {
        .name = "--infantrymates",
        .value = &are_infantry_mates_ignored,
    },
    {
        .name = "--infantrystamp",
        .value = &is_infantry_stamp_on,
    },
    {
        .name = "--squadboarding",
        .value = &is_squad_boarding_on,
    },
    {
        .name = "--smoothreorder",
        .value = &is_smooth_reorder_on,
    },
    {
        .name = "--friendcoord",
        .value = &is_friend_coordination_on,
    },
    {
        .name = "--ignoreboarders",
        .value = &are_boarders_ignored,
    },
    {
        .name = "--parkedpush",
        .value = &is_parked_push_on,
    },
    {
        .name = "--squadfriends",
        .value = &is_squad_friend_on,
    },
    {
        .name = "--gamelayout",
        .value = &is_game_layout_on,
    },
    {
        .name = "--freeparking",
        .value = &is_free_parking_on,
    },
    {
        .name = "--wholeparked",
        .value = &is_whole_parked_on,
    },
    {
        .name = "--moveahead",
        .value = &is_move_ahead_on,
    },
    {
        .name = "--lateyield",
        .value = &is_late_yield_on,
    },
    {
        .name = "--closepass",
        .value = &is_close_pass_on,
    },
    {
        .name = "--pass",
        .value = &is_pass_on,
    },
    {
        .name = "--sidebyside",
        .value = &is_side_by_side_on,
    },
    {
        .name = "--teleportguard",
        .value = &is_teleport_guard_on,
    },
    {
        .name = "--turnapproach",
        .value = &is_turn_approach_on,
    },
    {
        .name = "--yieldpredict",
        .value = &is_yield_predict_on,
    },
    {
        .name = "--rerouteanchor",
        .value = &is_reroute_anchor_on,
    },
    {
        .name = "--keeporder",
        .value = &is_keep_order_on,
    },
    {
        .name = "--clickdeselect",
        .value = &is_click_deselect_on,
    },
    {
        .name = "--avoidparked",
        .value = &is_avoid_parked_on,
    },
    {
        .name = "--middlerotate",
        .value = &is_middle_rotate_on,
    },
    {
        .name = "--groupfocus",
        .value = &is_group_focus_on,
    },
    {
        .name = "--groupcenter",
        .value = &is_group_center_on,
    },
    {
        .name = "--reverse",
        .value = &is_reverse_on,
    },
    {
        .name = "--crush",
        .value = &is_crush_on,
    },
    {
        .name = "--neuralpathing",
        .value = &is_neural_pathing_on,
    },
    {
        .name = "--parallelplanning",
        .value = &is_parallel_planning_on,
    },
    {
        .name = "--neuralgamereach",
        .value = &is_neural_game_reach_on,
    },
};


// `find_on_off_switch` returns the flag of the switch named `name`, or NULL when no switch has
// that name.
bool *find_on_off_switch(const char *name) {
    int switch_count = sizeof ON_OFF_SWITCHES / sizeof ON_OFF_SWITCHES[0];
    for (int switch_index = 0; switch_index < switch_count; switch_index++) {
        const OnOffSwitch *on_off_switch = &ON_OFF_SWITCHES[switch_index];
        if (!strcmp(name, on_off_switch->name))
            return on_off_switch->value;
    }
    return NULL;
}
