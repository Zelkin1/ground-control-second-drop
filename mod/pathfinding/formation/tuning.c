// Driving parameters per faction. The field meanings are listed in `FactionTuning`.

#include "formation.h"

// Parameters for all factions while the faction-tuning switch is off. They match the Phoenix
// entry below.
static const FactionTuning DEFAULT_TUNING = {
    .brake_look_seconds = 0.4f,
    .far_bend_look_seconds = 1.2f,
    .heading_time_constant_seconds = 0.1f,
    .pursuit_slot_meters = 4.0f,
    .pursuit_look_seconds = 0.8f,
    .orca_margin_meters = 0.5f,
    .squeezed_gap_meters = 3.0f,
    .column_gap_radii = 2.2f,
    .corner_cut_margin_meters = 8.0f,
    .lag_wait_meters = 8.0f,
};

// Parameters while the faction-tuning switch is on, indexed by faction. Order and Phoenix
// squads drove worse than Crayven squads with shared values. The values below come from scans
// of 31 parameters, each scored by 100 to 300 jittered runs and ranked by z-score on the result
// metrics. Only the Crayven and Order entries differ from the defaults; Phoenix keeps them,
// because its scanned set was no better.
static const FactionTuning FACTION_TUNING[FACTION_COUNT] = {
    // Longer bend look-ahead, faster steering response, wider ORCA margin, and more tolerated
    // member lag than the defaults.
    [FACTION_CRAYVEN] = {
        .brake_look_seconds = 0.4f,
        .far_bend_look_seconds = 1.6f,
        .heading_time_constant_seconds = 0.05f,
        .pursuit_slot_meters = 4.0f,
        .pursuit_look_seconds = 0.8f,
        .orca_margin_meters = 1.0f,
        .squeezed_gap_meters = 3.0f,
        .column_gap_radii = 2.2f,
        .corner_cut_margin_meters = 8.0f,
        .lag_wait_meters = 16.0f,
    },
    // Longer brake look-ahead, which gives nearly all the gain, and pursuit only from a larger
    // slot distance than the defaults.
    [FACTION_ORDER] = {
        .brake_look_seconds = 1.6f,
        .far_bend_look_seconds = 1.2f,
        .heading_time_constant_seconds = 0.1f,
        .pursuit_slot_meters = 8.0f,
        .pursuit_look_seconds = 0.8f,
        .orca_margin_meters = 0.5f,
        .squeezed_gap_meters = 3.0f,
        .column_gap_radii = 2.2f,
        .corner_cut_margin_meters = 8.0f,
        .lag_wait_meters = 8.0f,
    },
    [FACTION_PHOENIX] = {
        .brake_look_seconds = 0.4f,
        .far_bend_look_seconds = 1.2f,
        .heading_time_constant_seconds = 0.1f,
        .pursuit_slot_meters = 4.0f,
        .pursuit_look_seconds = 0.8f,
        .orca_margin_meters = 0.5f,
        .squeezed_gap_meters = 3.0f,
        .column_gap_radii = 2.2f,
        .corner_cut_margin_meters = 8.0f,
        .lag_wait_meters = 8.0f,
    },
};

// `get_tuning` picks the parameter set for the faction of `unit_type`, or the defaults while the
// faction-tuning switch is off.
const FactionTuning *get_tuning(const UnitType *unit_type) {
    if (!is_faction_tuning_on)
        return &DEFAULT_TUNING;
    return &FACTION_TUNING[unit_type->faction];
}
