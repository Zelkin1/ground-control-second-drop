// This file defines the on/off switches of the mod features and their command line names.
// docs/SWITCHES.md describes what each switch changes. The values below are the defaults.
#include <string.h>

#include "sim.h"

bool switches_is_smooth_route_on = true;
bool switches_is_smooth_driving_on = true;
bool switches_is_full_search_on = true;
bool switches_is_set_up_threads_on = true;
bool switches_is_orca_on = true;
bool switches_is_squad_boarding_on = false;
bool switches_is_formation_boarding_on = false;
bool switches_is_parked_push_on = true;
bool switches_is_squad_friend_on = true;
bool switches_is_game_layout_on = true;
bool switches_is_squad_coordination_on = true;
bool switches_is_crush_on = true;
bool switches_is_neural_pathing_on = false;
bool switches_is_neural_parallel_on = true;

// Command line name of a switch, and the flag that it sets.
typedef struct {
    const char *name;
    bool *value;
} OnOffSwitch;


static const OnOffSwitch ON_OFF_SWITCHES[] = {
    {
        .name = "--smoothroute",
        .value = &switches_is_smooth_route_on,
    },
    {
        .name = "--smoothdriving",
        .value = &switches_is_smooth_driving_on,
    },
    {
        .name = "--fullsearch",
        .value = &switches_is_full_search_on,
    },
    {
        .name = "--setupthreads",
        .value = &switches_is_set_up_threads_on,
    },
    {
        .name = "--orca",
        .value = &switches_is_orca_on,
    },
    {
        .name = "--squadboarding",
        .value = &switches_is_squad_boarding_on,
    },
    {
        .name = "--formationboarding",
        .value = &switches_is_formation_boarding_on,
    },
    {
        .name = "--parkedpush",
        .value = &switches_is_parked_push_on,
    },
    {
        .name = "--squadfriends",
        .value = &switches_is_squad_friend_on,
    },
    {
        .name = "--gamelayout",
        .value = &switches_is_game_layout_on,
    },
    {
        .name = "--squadscoordination",
        .value = &switches_is_squad_coordination_on,
    },
    {
        .name = "--crush",
        .value = &switches_is_crush_on,
    },
    {
        .name = "--neuralpathing",
        .value = &switches_is_neural_pathing_on,
    },
    {
        .name = "--neuralparallel",
        .value = &switches_is_neural_parallel_on,
    },
};


// `switches_find_on_off_switch` returns the flag of the switch named `name`, or NULL when no
// switch has that name.
bool *switches_find_on_off_switch(const char *name) {
    int switch_count = sizeof ON_OFF_SWITCHES / sizeof ON_OFF_SWITCHES[0];
    for (int switch_index = 0; switch_index < switch_count; switch_index++) {
        const OnOffSwitch *on_off_switch = &ON_OFF_SWITCHES[switch_index];
        if (!strcmp(name, on_off_switch->name))
            return on_off_switch->value;
    }
    return NULL;
}
