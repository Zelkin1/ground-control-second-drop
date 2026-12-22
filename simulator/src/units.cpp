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

using namespace std;

namespace {

// Order of the New Dawn types, reached only through `units::getFactionType()`.
constexpr sim::UnitType_ orderMediumTank = {
    .name = "wc_mediumtank",
    .radius = 5.0f,
    .topSpeed = 28,
    .acceleration = 80,
    .friction = 70,
    .turnRate = 2.2f,
    .closeRange = 11,
    .terrainClass = 1,
    .unitsPerSquad = 4,
    .faction = sim::Faction::ORDER,
};

constexpr sim::UnitType_ orderLightTank = {
    .name = "wc_lighttank",
    .radius = 6.5f,
    .topSpeed = 30,
    .acceleration = 45,
    .friction = 30,
    .turnRate = 2.2f,
    .closeRange = 10,
    .terrainClass = 1,
    .unitsPerSquad = 4,
    .faction = sim::Faction::ORDER,
};

constexpr sim::UnitType_ orderHeavyTank = {
    .name = "wc_heavytank",
    .radius = 5.8f,
    .topSpeed = 25,
    .acceleration = 90,
    .friction = 75,
    .turnRate = 2.2f,
    .closeRange = 10,
    .terrainClass = 1,
    .unitsPerSquad = 2,
    .faction = sim::Faction::ORDER,
};

constexpr sim::UnitType_ orderCrusader = {
    .name = "wc_crusader",
    .radius = 1.3f,
    .topSpeed = 8,
    .acceleration = 110,
    .friction = 100,
    .turnRate = 2.5f,
    .closeRange = 5,
    .terrainClass = 2,
    .unitsPerSquad = 8,
    .faction = sim::Faction::ORDER,
};

constexpr sim::UnitType_ orderCommandApc = {
    .name = "wc_commandapc",
    .radius = 4.5f,
    .topSpeed = 28,
    .acceleration = 90,
    .friction = 75,
    .turnRate = 2.2f,
    .closeRange = 10,
    .terrainClass = 1,
    .unitsPerSquad = 1,
    .faction = sim::Faction::ORDER,
};

constexpr sim::UnitType_ orderScoutVehicle = {
    .name = "wc_scoutvehicle",
    .radius = 3.0f,
    .topSpeed = 37,
    .acceleration = 125,
    .friction = 105,
    .turnRate = 2.6f,
    .closeRange = 100,
    .terrainClass = 1,
    .unitsPerSquad = 3,
    .faction = sim::Faction::ORDER,
};

constexpr sim::UnitType_ orderArtilleryVehicle = {
    .name = "wc_artilleryvehicle",
    .radius = 4.5f,
    .topSpeed = 21,
    .acceleration = 27,
    .friction = 15,
    .turnRate = 2.2f,
    .closeRange = 5,
    .terrainClass = 1,
    .unitsPerSquad = 1,
    .faction = sim::Faction::ORDER,
};

constexpr sim::UnitType_ orderTemplar = {
    .name = "wc_templar",
    .radius = 1.3f,
    .topSpeed = 13,
    .acceleration = 110,
    .friction = 100,
    .turnRate = 4.0f,
    .closeRange = 5,
    .terrainClass = 2,
    .unitsPerSquad = 4,
    .faction = sim::Faction::ORDER,
};

// Phoenix types, reached only through `units::getFactionType()`.
constexpr sim::UnitType_ phoenixMediumTank = {
    .name = "px_mediumtank",
    .radius = 5.6f,
    .topSpeed = 23,
    .acceleration = 70,
    .friction = 68.5f,
    .turnRate = 1.1f,
    .closeRange = 5,
    .terrainClass = 1,
    .unitsPerSquad = 4,
    .faction = sim::Faction::PHOENIX,
};

constexpr sim::UnitType_ phoenixLightTank = {
    .name = "px_lighttank",
    .radius = 5.1f,
    .topSpeed = 29,
    .acceleration = 87,
    .friction = 84,
    .turnRate = 1.1f,
    .closeRange = 10,
    .terrainClass = 1,
    .unitsPerSquad = 4,
    .faction = sim::Faction::PHOENIX,
};

constexpr sim::UnitType_ phoenixHeavyTank = {
    .name = "px_heavytank",
    .radius = 6.1f,
    .topSpeed = 19,
    .acceleration = 87,
    .friction = 86,
    .turnRate = 1.1f,
    .closeRange = 12,
    .terrainClass = 1,
    .unitsPerSquad = 2,
    .faction = sim::Faction::PHOENIX,
};

constexpr sim::UnitType_ phoenixBasic = {
    .name = "px_basic",
    .radius = 1.0f,
    .topSpeed = 8,
    .acceleration = 110,
    .friction = 100,
    .turnRate = 3.2f,
    .closeRange = 5,
    .terrainClass = 2,
    .unitsPerSquad = 8,
    .faction = sim::Faction::PHOENIX,
};

constexpr sim::UnitType_ phoenixCommandApc = {
    .name = "px_commandapc",
    .radius = 4.1f,
    .topSpeed = 23,
    .acceleration = 70,
    .friction = 67,
    .turnRate = 1.7f,
    .closeRange = 5,
    .terrainClass = 1,
    .unitsPerSquad = 1,
    .faction = sim::Faction::PHOENIX,
};

constexpr sim::UnitType_ phoenixScoutTank = {
    .name = "px_scouttank",
    .radius = 3.29f,
    .topSpeed = 34,
    .acceleration = 75,
    .friction = 70,
    .turnRate = 1.7f,
    .closeRange = 15,
    .terrainClass = 1,
    .unitsPerSquad = 3,
    .faction = sim::Faction::PHOENIX,
};

constexpr sim::UnitType_ phoenixArtilleryVehicle = {
    .name = "px_artilleryvehicle",
    .radius = 6.5f,
    .topSpeed = 18,
    .acceleration = 90,
    .friction = 88.5f,
    .turnRate = 0.9f,
    .closeRange = 5,
    .terrainClass = 1,
    .unitsPerSquad = 1,
    .faction = sim::Faction::PHOENIX,
};

constexpr sim::UnitType_ phoenixSniper = {
    .name = "px_sniper",
    .radius = 1.0f,
    .topSpeed = 13,
    .acceleration = 110,
    .friction = 100,
    .turnRate = 3.2f,
    .closeRange = 5,
    .terrainClass = 2,
    .unitsPerSquad = 3,
    .faction = sim::Faction::PHOENIX,
};

// Unit type of each role (row) and `Faction` (column); the Crayven column is the lookup key.
constexpr const sim::UnitType_ *roleUnitTypes[][static_cast<int>(sim::Faction::COUNT)] = {
    {
        &mediumTank,
        &orderMediumTank,
        &phoenixMediumTank,
    },
    {
        &lightTank,
        &orderLightTank,
        &phoenixLightTank,
    },
    {
        &heavyTank,
        &orderHeavyTank,
        &phoenixHeavyTank,
    },
    {
        &marine,
        &orderCrusader,
        &phoenixBasic,
    },
    {
        &commandApc,
        &orderCommandApc,
        &phoenixCommandApc,
    },
    {
        &scoutVehicle,
        &orderScoutVehicle,
        &phoenixScoutTank,
    },
    {
        &artilleryVehicle,
        &orderArtilleryVehicle,
        &phoenixArtilleryVehicle,
    },
    {
        &jaeger,
        &orderTemplar,
        &phoenixSniper,
    },
};

}        // --------------------- END namespace ---------------------


// Faction names that `--faction` accepts, in the order of `Faction`.
const char *const factionName[static_cast<int>(sim::Faction::COUNT)] = {
    "crayven",
    "order",
    "phoenix",
};

// `--profile` names in `Profile` order, and their top speed factors: the `SPEEDMODIFIER` values
// of MANAGEMENTDATA/ARMOR.TXT, applied at spawn (0x4f9fd0; NOTES.md, "Profiles").
const char *const profileName[static_cast<int>(Profile::COUNT)] = {
    "balanced",
    "defensive",
    "offensive",
    "speed",
};

const float profileSpeedModifier[static_cast<int>(Profile::COUNT)] = {
    1.0f,
    0.75f,
    0.75f,
    1.2f,
};

// Crayven types. They are public because scenarios refer to them.
const sim::UnitType_ mediumTank = {
    .name = "cc_mediumtank",
    .radius = 3.5f,
    .topSpeed = 20,
    .acceleration = 70,
    .friction = 65,
    .turnRate = 1.5f,
    .closeRange = 5,
    .terrainClass = 1,
    .unitsPerSquad = 4,
    .faction = sim::Faction::CRAYVEN,
};

const sim::UnitType_ lightTank = {
    .name = "cc_lighttank",
    .radius = 3.5f,
    .topSpeed = 28,
    .acceleration = 87,
    .friction = 80,
    .turnRate = 1.8f,
    .closeRange = 10,
    .terrainClass = 1,
    .unitsPerSquad = 4,
    .faction = sim::Faction::CRAYVEN,
};

const sim::UnitType_ heavyTank = {
    .name = "cc_heavytank",
    .radius = 6.0f,
    .topSpeed = 15,
    .acceleration = 87,
    .friction = 80,
    .turnRate = 0.9f,
    .closeRange = 12,
    .terrainClass = 1,
    .unitsPerSquad = 2,
    .faction = sim::Faction::CRAYVEN,
};

const sim::UnitType_ marine = {
    .name = "cc_marine",
    .radius = 1.0f,
    .topSpeed = 8,
    .acceleration = 110,
    .friction = 100,
    .turnRate = 3.2f,
    .closeRange = 5,
    .terrainClass = 2,
    .unitsPerSquad = 8,
    .faction = sim::Faction::CRAYVEN,
};

const sim::UnitType_ commandApc = {
    .name = "cc_commandapc",
    .radius = 4.1f,
    .topSpeed = 20,
    .acceleration = 70,
    .friction = 65,
    .turnRate = 1.7f,
    .closeRange = 5,
    .terrainClass = 1,
    .unitsPerSquad = 1,
    .faction = sim::Faction::CRAYVEN,
};

const sim::UnitType_ scoutVehicle = {
    .name = "cc_scoutvehicle",
    .radius = 3.29f,
    .topSpeed = 32,
    .acceleration = 75,
    .friction = 65,
    .turnRate = 2.2f,
    .closeRange = 15,
    .terrainClass = 1,
    .unitsPerSquad = 3,
    .faction = sim::Faction::CRAYVEN,
};

const sim::UnitType_ artilleryVehicle = {
    .name = "cc_artilleryvehicle",
    .radius = 5.9f,
    .topSpeed = 15,
    .acceleration = 90,
    .friction = 85,
    .turnRate = 1.5f,
    .closeRange = 5,
    .terrainClass = 1,
    .unitsPerSquad = 1,
    .faction = sim::Faction::CRAYVEN,
};

const sim::UnitType_ jaeger = {
    .name = "cc_jaeger",
    .radius = 1.3f,
    .topSpeed = 13,
    .acceleration = 150,
    .friction = 100,
    .turnRate = 2.2f,
    .closeRange = 5,
    .terrainClass = 2,
    .unitsPerSquad = 4,
    .faction = sim::Faction::CRAYVEN,
};

// The Faithful type is public, unlike the other Order types: no Crayven type has squads of 12
// members, and `units::getFactionType()` could not reach it. The `bigsquads` scenario uses
// it.
const sim::UnitType_ faithful = {
    .name = "wc_faithful",
    .radius = 1.3f,
    .topSpeed = 10,
    .acceleration = 110,
    .friction = 100,
    .turnRate = 4.0f,
    .closeRange = 5,
    .terrainClass = 2,
    .unitsPerSquad = 12,
    .faction = sim::Faction::ORDER,
};

// `units::getFactionType` returns the type of `faction` that has the same role as the
// Crayven type `type`. A type that is not a Crayven type is returned unchanged.
const sim::UnitType_ *units::getFactionType(const sim::UnitType_ &type, sim::Faction faction) {
    for (const auto &types : roleUnitTypes) {
        if (types[static_cast<int>(sim::Faction::CRAYVEN)] == &type)
            return types[static_cast<int>(faction)];
    }
    return &type;
}
