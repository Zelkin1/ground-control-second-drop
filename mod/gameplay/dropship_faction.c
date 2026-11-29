// Dropship model fix for mission scripts. Some `Dropship` actions in the base game mission
// scripts name the Crayven force for dropships that land Order units, and the game then shows
// them with the Crayven model. With the `dropship_faction_fix` switch on, the mod hooks the
// server dropship constructor and gives these known drops the Order faction instead.
//
// The script action `Dropship` reads a force name, a position (x, z) and a rotation (parser
// 0x519100, case 8). Its perform function (0x51a110, case 8) turns the name into a faction with
// `Types::ForceTypeForName` (0x427b90), then calls the server dropship constructor. The server
// dropship keeps the faction at offset 0x30, and its send function (0x50cc60) sends it to the
// clients. The client dropship visual (0x4da180) then loads `CC_`, `WC_` or
// `PX_Combatdropper.mdl` by this faction. Game faction numbers (0 Crayven, 1 Order, 2 Phoenix)
// match the `FACTION_*` values of sim.h.
//
// Only the listed drops change; custom missions with the same error keep the Crayven model.
// A `*_STOLEN_BYTES` value is the length of the whole instructions that a hook overwrites at
// the start of the hooked function.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "mod.h"
#include "sim.h"
#include "dropship.h"

// The constructor starts with `push -1` (2 bytes) and `push 0x600499` (5 bytes).
#define SERVER_DROPSHIP_CONSTRUCT_STOLEN_BYTES 7
// Largest distance between a dropship and a listed drop that still counts as that drop; 1 m is
// a chosen value. The script action passes its position to the constructor unchanged.
#define SAME_DROP_METERS 1.0f

// A script drop that names the wrong force. `x` and `y` are the map position, the (x, z) values
// of the script action, which the game passes to the constructor as the game position (x, 0, z).
typedef struct {
    const char *map_file_name;
    float x;
    float y;
} WrongFactionDrop;

// The `Dropship` actions in these mission scripts name the force CRAYVEN, while the script
// actions that they trigger land only Order (`wc_`) units. The list comes from a scan of every
// `<mission>.SCT` in Missions.sdf and in the Dark Conspiracy archive DARKCONS0.sdf. The
// W_MISSION15_.SCT file has such drops too, but the game never loads it: it loads the script
// named `<mission>.sct` (format string at 0x6817ec).
static const WrongFactionDrop WRONG_FACTION_DROPS[] = {
    {
        .map_file_name = "MISSION8.SLP",
        .x = 1144.320435f,
        .y = 1521.652954f,
    },
    {
        .map_file_name = "MISSION8.SLP",
        .x = 3199.545654f,
        .y = 1296.669434f,
    },
    {
        .map_file_name = "MISSION14.SLP",
        .x = 4167.258301f,
        .y = 2565.284424f,
    },
    {
        .map_file_name = "MISSION14.SLP",
        .x = 3778.993652f,
        .y = 2572.156494f,
    },
    {
        .map_file_name = "W_MISSION15.SLP",
        .x = 4187.827148f,
        .y = 839.576721f,
    },
    {
        .map_file_name = "W_MISSION15.SLP",
        .x = 3299.840088f,
        .y = 2798.719727f,
    },
    {
        .map_file_name = "M4.SLP",
        .x = 5183.356445f,
        .y = 3532.402588f,
    },
    {
        .map_file_name = "M4.SLP",
        .x = 5359.517090f,
        .y = 3532.402588f,
    },
    {
        .map_file_name = "M4.SLP",
        .x = 5281.477539f,
        .y = 3410.944092f,
    },
    {
        .map_file_name = "M9.SLP",
        .x = 3220.0f,
        .y = 3271.0f,
    },
};

static ServerDropshipConstructFunction original_server_dropship_construct;


// `get_map_file_name` returns the file name of the loaded map, the part of `map_name` after the
// last slash, such as "MISSION14.slp" for "missions/MISSION14/MISSION14.slp". The folders are
// skipped because the path prefix of the Dark Conspiracy maps is not known (TODO: confirm,
// assumed ".../M4/M4.slp").
static const char *get_map_file_name(void) {
    const char *file_name = map_name;
    for (const char *character = map_name; *character; character++) {
        if (*character == '/' || *character == '\\')
            file_name = character + 1;
    }
    return file_name;
}


// `is_wrong_faction_drop` tells whether a dropship at `position` (a game position) on the loaded
// map is one of `WRONG_FACTION_DROPS`.
static bool is_wrong_faction_drop(const float *position) {
    const char *file_name = get_map_file_name();
    int drop_count = sizeof WRONG_FACTION_DROPS / sizeof WRONG_FACTION_DROPS[0];
    for (int drop_index = 0; drop_index < drop_count; drop_index++) {
        const WrongFactionDrop *drop = &WRONG_FACTION_DROPS[drop_index];
        // The map path mixes cases ("MISSION14.slp"), while the listed names are upper case.
        if (_stricmp(drop->map_file_name, file_name))
            continue;
        V2 offset = v2(position[0] - drop->x, position[2] - drop->y);
        if (length_squared(offset) <= SAME_DROP_METERS * SAME_DROP_METERS)
            return true;
    }
    return false;
}


// `hook_server_dropship_construct` replaces the Crayven faction with the Order faction for the
// script dropships in `WRONG_FACTION_DROPS`, then runs the game constructor. The log line lets
// the player check the fix in game.
static void *THISCALL hook_server_dropship_construct(void *dropship, const float *position,
                                                     float direction, int faction, int team,
                                                     const GameString *name, int flag,
                                                     int spawn_flag) {
    // Of the three callers, only the script action (call at 0x51ab4f) passes a negative team, -1.
    // Player drops (`SV_Session::ParseDropship`) and dropships called through the mod pass the
    // player team. Only the low byte is read: `ParseDropship` leaves the upper bytes undefined.
    bool is_script_drop = (int8_t)team < 0;
    if (is_script_drop && faction == FACTION_CRAYVEN && is_wrong_faction_drop(position)) {
        faction = FACTION_ORDER;
        write_log("dropship faction fix: script dropship at (%.1f, %.1f) gets the Order model",
                  position[0], position[2]);
    }
    return original_server_dropship_construct(dropship, position, direction, faction, team, name,
                                              flag, spawn_flag);
}


// `install_dropship_faction_fix` hooks the server dropship constructor while the
// `dropship_faction_fix` switch is on. It works with or without the dropship call feature.
void install_dropship_faction_fix(InstallHookFunction install_hook, const ModConfig *config) {
    if (!config->is_dropship_faction_fix_on)
        return;
    original_server_dropship_construct =
        install_hook(SERVER_DROPSHIP_CONSTRUCT_ADDRESS, SERVER_DROPSHIP_CONSTRUCT_STOLEN_BYTES,
                     (const void *)hook_server_dropship_construct);
    if (!original_server_dropship_construct)
        write_log("hook of the server dropship constructor failed: no dropship faction fix");
}
