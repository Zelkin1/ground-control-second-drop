// This file sets the driving parameters per faction. `FactionTuning` lists the field meanings.

#include "formation.h"

// Parameters indexed by faction. Order and Phoenix squads drove worse than Crayven squads with
// shared values. The values below come from scans of 31 parameters, each scored by 100 to 300
// jittered runs and ranked by z-score on the result metrics. The Phoenix entry keeps the values
// that all factions shared before the scans, because its scanned set was no better. A second
// scan changed each field alone, over 50 jittered runs; the Order brake look-ahead comes from it.
static const FactionTuning FACTION_TUNING[FACTION_COUNT] = {
    // Longer bend look-ahead, faster steering response, wider ORCA margin, and a larger
    // member lag before the anchor slows down than the Phoenix entry.
    [FACTION_CRAYVEN] =
        {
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
    // Longer brake look-ahead and pursuit only from a larger slot distance than the Phoenix
    // entry.
    [FACTION_ORDER] =
        {
            .brake_look_seconds = 0.8f,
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
    [FACTION_PHOENIX] =
        {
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

// `formation_get_tuning` returns the parameter set for the faction of `unit_type`.
const FactionTuning *formation_get_tuning(const UnitType *unit_type) {
    return &FACTION_TUNING[unit_type->faction];
}
