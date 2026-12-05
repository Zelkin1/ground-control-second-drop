// This file defines the unit types of the three factions, and the table that maps each Crayven
// type to the type with the same role in another faction. Scenarios are written with the
// Crayven types, and `--faction` swaps them for the chosen faction. Only `bigsquads` uses an
// Order type directly.
//
// The `name` fields are the game's unit names. The values come from the unit files
// `ENTFILES/*.ENT` in the game archives, where DATA2.sdf overrides Data0.sdf;
// `tools/common/sdf.py` extracts them. A unit file without `TurnOffset` gets the game's default
// close range of 5 (NOTES.md, "Unit data").

#include "sim.h"
#include "simulator.h"


// Faction names that `--faction` accepts.
const char *FACTION_NAME[FACTION_COUNT] = {
    [FACTION_CRAYVEN] = "crayven",
    [FACTION_ORDER] = "order",
    [FACTION_PHOENIX] = "phoenix",
};

// Unit profile names that `--profile` accepts, and the factor each profile applies to the top
// speed of every unit. The factors are the `SPEEDMODIFIER` values of the four armor profiles
// in MANAGEMENTDATA/ARMOR.TXT, the same for every ground unit type. The game multiplies the
// top speed of a unit by its profile factor once, when the unit spawns (function at 0x4f9fd0;
// NOTES.md, "Profiles").
const char *PROFILE_NAME[PROFILE_COUNT] = {
    [PROFILE_BALANCED] = "balanced",
    [PROFILE_DEFENSIVE] = "defensive",
    [PROFILE_OFFENSIVE] = "offensive",
    [PROFILE_SPEED] = "speed",
};
const float PROFILE_SPEED_MODIFIER[PROFILE_COUNT] = {
    [PROFILE_BALANCED] = 1.0f,
    [PROFILE_DEFENSIVE] = 0.75f,
    [PROFILE_OFFENSIVE] = 0.75f,
    [PROFILE_SPEED] = 1.2f,
};

// Crayven types. They are public because scenarios refer to them. They leave out `faction`, and
// `faction` is then 0, `FACTION_CRAYVEN`.
const UnitType MEDIUM_TANK = {
    .name = "cc_mediumtank",
    .radius = 3.5f,
    .top_speed = 20,
    .acceleration = 70,
    .friction = 65,
    .turn_rate = 1.5f,
    .close_range = 5,
    .terrain_class = 1,
    .units_per_squad = 4,
};
const UnitType LIGHT_TANK = {
    .name = "cc_lighttank",
    .radius = 3.5f,
    .top_speed = 28,
    .acceleration = 87,
    .friction = 80,
    .turn_rate = 1.8f,
    .close_range = 10,
    .terrain_class = 1,
    .units_per_squad = 4,
};
const UnitType HEAVY_TANK = {
    .name = "cc_heavytank",
    .radius = 6.0f,
    .top_speed = 15,
    .acceleration = 87,
    .friction = 80,
    .turn_rate = 0.9f,
    .close_range = 12,
    .terrain_class = 1,
    .units_per_squad = 2,
};
const UnitType MARINE = {
    .name = "cc_marine",
    .radius = 1.0f,
    .top_speed = 8,
    .acceleration = 110,
    .friction = 100,
    .turn_rate = 3.2f,
    .close_range = 5,
    .terrain_class = 2,
    .units_per_squad = 8,
};
const UnitType COMMAND_APC = {
    .name = "cc_commandapc",
    .radius = 4.1f,
    .top_speed = 20,
    .acceleration = 70,
    .friction = 65,
    .turn_rate = 1.7f,
    .close_range = 5,
    .terrain_class = 1,
    .units_per_squad = 1,
};
const UnitType SCOUT_VEHICLE = {
    .name = "cc_scoutvehicle",
    .radius = 3.29f,
    .top_speed = 32,
    .acceleration = 75,
    .friction = 65,
    .turn_rate = 2.2f,
    .close_range = 15,
    .terrain_class = 1,
    .units_per_squad = 3,
};
const UnitType ARTILLERY_VEHICLE = {
    .name = "cc_artilleryvehicle",
    .radius = 5.9f,
    .top_speed = 15,
    .acceleration = 90,
    .friction = 85,
    .turn_rate = 1.5f,
    .close_range = 5,
    .terrain_class = 1,
    .units_per_squad = 1,
};
const UnitType JAEGER = {
    .name = "cc_jaeger",
    .radius = 1.3f,
    .top_speed = 13,
    .acceleration = 150,
    .friction = 100,
    .turn_rate = 2.2f,
    .close_range = 5,
    .terrain_class = 2,
    .units_per_squad = 4,
};

// Order of the New Dawn types, reached only through `unit_types_get_faction_type()`.
static const UnitType ORDER_MEDIUM_TANK = {
    .name = "wc_mediumtank",
    .faction = FACTION_ORDER,
    .radius = 5.0f,
    .top_speed = 28,
    .acceleration = 80,
    .friction = 70,
    .turn_rate = 2.2f,
    .close_range = 11,
    .terrain_class = 1,
    .units_per_squad = 4,
};
static const UnitType ORDER_LIGHT_TANK = {
    .name = "wc_lighttank",
    .faction = FACTION_ORDER,
    .radius = 6.5f,
    .top_speed = 30,
    .acceleration = 45,
    .friction = 30,
    .turn_rate = 2.2f,
    .close_range = 10,
    .terrain_class = 1,
    .units_per_squad = 4,
};
static const UnitType ORDER_HEAVY_TANK = {
    .name = "wc_heavytank",
    .faction = FACTION_ORDER,
    .radius = 5.8f,
    .top_speed = 25,
    .acceleration = 90,
    .friction = 75,
    .turn_rate = 2.2f,
    .close_range = 10,
    .terrain_class = 1,
    .units_per_squad = 2,
};
static const UnitType ORDER_CRUSADER = {
    .name = "wc_crusader",
    .faction = FACTION_ORDER,
    .radius = 1.3f,
    .top_speed = 8,
    .acceleration = 110,
    .friction = 100,
    .turn_rate = 2.5f,
    .close_range = 5,
    .terrain_class = 2,
    .units_per_squad = 8,
};
static const UnitType ORDER_COMMAND_APC = {
    .name = "wc_commandapc",
    .faction = FACTION_ORDER,
    .radius = 4.5f,
    .top_speed = 28,
    .acceleration = 90,
    .friction = 75,
    .turn_rate = 2.2f,
    .close_range = 10,
    .terrain_class = 1,
    .units_per_squad = 1,
};
static const UnitType ORDER_SCOUT_VEHICLE = {
    .name = "wc_scoutvehicle",
    .faction = FACTION_ORDER,
    .radius = 3.0f,
    .top_speed = 37,
    .acceleration = 125,
    .friction = 105,
    .turn_rate = 2.6f,
    .close_range = 100,
    .terrain_class = 1,
    .units_per_squad = 3,
};
static const UnitType ORDER_ARTILLERY_VEHICLE = {
    .name = "wc_artilleryvehicle",
    .faction = FACTION_ORDER,
    .radius = 4.5f,
    .top_speed = 21,
    .acceleration = 27,
    .friction = 15,
    .turn_rate = 2.2f,
    .close_range = 5,
    .terrain_class = 1,
    .units_per_squad = 1,
};
static const UnitType ORDER_TEMPLAR = {
    .name = "wc_templar",
    .faction = FACTION_ORDER,
    .radius = 1.3f,
    .top_speed = 13,
    .acceleration = 110,
    .friction = 100,
    .turn_rate = 4.0f,
    .close_range = 5,
    .terrain_class = 2,
    .units_per_squad = 4,
};

// The Faithful type is public, unlike the other Order types: no Crayven type has squads of 12
// members, and `unit_types_get_faction_type()` could not reach it. The `bigsquads` scenario uses
// it.
const UnitType FAITHFUL = {
    .name = "wc_faithful",
    .faction = FACTION_ORDER,
    .radius = 1.3f,
    .top_speed = 10,
    .acceleration = 110,
    .friction = 100,
    .turn_rate = 4.0f,
    .close_range = 5,
    .terrain_class = 2,
    .units_per_squad = 12,
};

// Phoenix types, reached only through `unit_types_get_faction_type()`.
static const UnitType PHOENIX_MEDIUM_TANK = {
    .name = "px_mediumtank",
    .faction = FACTION_PHOENIX,
    .radius = 5.6f,
    .top_speed = 23,
    .acceleration = 70,
    .friction = 68.5f,
    .turn_rate = 1.1f,
    .close_range = 5,
    .terrain_class = 1,
    .units_per_squad = 4,
};
static const UnitType PHOENIX_LIGHT_TANK = {
    .name = "px_lighttank",
    .faction = FACTION_PHOENIX,
    .radius = 5.1f,
    .top_speed = 29,
    .acceleration = 87,
    .friction = 84,
    .turn_rate = 1.1f,
    .close_range = 10,
    .terrain_class = 1,
    .units_per_squad = 4,
};
static const UnitType PHOENIX_HEAVY_TANK = {
    .name = "px_heavytank",
    .faction = FACTION_PHOENIX,
    .radius = 6.1f,
    .top_speed = 19,
    .acceleration = 87,
    .friction = 86,
    .turn_rate = 1.1f,
    .close_range = 12,
    .terrain_class = 1,
    .units_per_squad = 2,
};
static const UnitType PHOENIX_BASIC = {
    .name = "px_basic",
    .faction = FACTION_PHOENIX,
    .radius = 1.0f,
    .top_speed = 8,
    .acceleration = 110,
    .friction = 100,
    .turn_rate = 3.2f,
    .close_range = 5,
    .terrain_class = 2,
    .units_per_squad = 8,
};
static const UnitType PHOENIX_COMMAND_APC = {
    .name = "px_commandapc",
    .faction = FACTION_PHOENIX,
    .radius = 4.1f,
    .top_speed = 23,
    .acceleration = 70,
    .friction = 67,
    .turn_rate = 1.7f,
    .close_range = 5,
    .terrain_class = 1,
    .units_per_squad = 1,
};
static const UnitType PHOENIX_SCOUT_TANK = {
    .name = "px_scouttank",
    .faction = FACTION_PHOENIX,
    .radius = 3.29f,
    .top_speed = 34,
    .acceleration = 75,
    .friction = 70,
    .turn_rate = 1.7f,
    .close_range = 15,
    .terrain_class = 1,
    .units_per_squad = 3,
};
static const UnitType PHOENIX_ARTILLERY_VEHICLE = {
    .name = "px_artilleryvehicle",
    .faction = FACTION_PHOENIX,
    .radius = 6.5f,
    .top_speed = 18,
    .acceleration = 90,
    .friction = 88.5f,
    .turn_rate = 0.9f,
    .close_range = 5,
    .terrain_class = 1,
    .units_per_squad = 1,
};
static const UnitType PHOENIX_SNIPER = {
    .name = "px_sniper",
    .faction = FACTION_PHOENIX,
    .radius = 1.0f,
    .top_speed = 13,
    .acceleration = 110,
    .friction = 100,
    .turn_rate = 3.2f,
    .close_range = 5,
    .terrain_class = 2,
    .units_per_squad = 3,
};

// One row per role (medium tank, light tank, heavy tank, infantry, command APC, scout vehicle,
// artillery vehicle, and fast infantry: Jaeger, Templar, sniper), indexed by faction. The
// Crayven column is the lookup key.
static const UnitType *const ROLE_UNIT_TYPES[][FACTION_COUNT] = {
    {
        [FACTION_CRAYVEN] = &MEDIUM_TANK,
        [FACTION_ORDER] = &ORDER_MEDIUM_TANK,
        [FACTION_PHOENIX] = &PHOENIX_MEDIUM_TANK,
    },
    {
        [FACTION_CRAYVEN] = &LIGHT_TANK,
        [FACTION_ORDER] = &ORDER_LIGHT_TANK,
        [FACTION_PHOENIX] = &PHOENIX_LIGHT_TANK,
    },
    {
        [FACTION_CRAYVEN] = &HEAVY_TANK,
        [FACTION_ORDER] = &ORDER_HEAVY_TANK,
        [FACTION_PHOENIX] = &PHOENIX_HEAVY_TANK,
    },
    {
        [FACTION_CRAYVEN] = &MARINE,
        [FACTION_ORDER] = &ORDER_CRUSADER,
        [FACTION_PHOENIX] = &PHOENIX_BASIC,
    },
    {
        [FACTION_CRAYVEN] = &COMMAND_APC,
        [FACTION_ORDER] = &ORDER_COMMAND_APC,
        [FACTION_PHOENIX] = &PHOENIX_COMMAND_APC,
    },
    {
        [FACTION_CRAYVEN] = &SCOUT_VEHICLE,
        [FACTION_ORDER] = &ORDER_SCOUT_VEHICLE,
        [FACTION_PHOENIX] = &PHOENIX_SCOUT_TANK,
    },
    {
        [FACTION_CRAYVEN] = &ARTILLERY_VEHICLE,
        [FACTION_ORDER] = &ORDER_ARTILLERY_VEHICLE,
        [FACTION_PHOENIX] = &PHOENIX_ARTILLERY_VEHICLE,
    },
    {
        [FACTION_CRAYVEN] = &JAEGER,
        [FACTION_ORDER] = &ORDER_TEMPLAR,
        [FACTION_PHOENIX] = &PHOENIX_SNIPER,
    },
};

// `unit_types_get_faction_type` returns the type of `faction` that has the same role as the
// Crayven type `unit_type`. A type that is not a Crayven type is returned unchanged.
const UnitType *unit_types_get_faction_type(const UnitType *unit_type, int faction) {
    int role_count = sizeof ROLE_UNIT_TYPES / sizeof ROLE_UNIT_TYPES[0];
    for (int role_index = 0; role_index < role_count; role_index++) {
        if (ROLE_UNIT_TYPES[role_index][FACTION_CRAYVEN] == unit_type)
            return ROLE_UNIT_TYPES[role_index][faction];
    }
    return unit_type;
}
