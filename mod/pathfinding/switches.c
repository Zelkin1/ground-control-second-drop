// This file defines the on/off switches of the mod features and their command line names.
// docs/SWITCHES.md describes what each switch changes. The values below are the defaults.
#include <string.h>

#include "sim.h"

bool is_smooth_route_on = true;
bool is_smooth_driving_on = true;
bool is_full_search_on = true;
bool is_set_up_threads_on = true;
bool is_orca_on = true;
bool is_squad_boarding_on = false;
bool is_formation_boarding_on = false;
bool is_parked_push_on = true;
bool is_squad_friend_on = true;
bool is_game_layout_on = true;
bool is_squad_coordination_on = true;
bool is_ignore_behind_on = true;
bool is_crush_on = true;
bool is_neural_pathing_on = false;
bool is_neural_parallel_on = true;

// Command line name of a switch, and the flag that it sets.
typedef struct {
    const char *name;
    bool *value;
} OnOffSwitch;


static const OnOffSwitch ON_OFF_SWITCHES[] = {
    {
        .name = "--smoothroute",
        .value = &is_smooth_route_on,
    },
    {
        .name = "--smoothdriving",
        .value = &is_smooth_driving_on,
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
        .name = "--orca",
        .value = &is_orca_on,
    },
    {
        .name = "--squadboarding",
        .value = &is_squad_boarding_on,
    },
    {
        .name = "--formationboarding",
        .value = &is_formation_boarding_on,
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
        .name = "--squadscoordination",
        .value = &is_squad_coordination_on,
    },
    {
        .name = "--ignorebehind",
        .value = &is_ignore_behind_on,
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
        .name = "--neuralparallel",
        .value = &is_neural_parallel_on,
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
