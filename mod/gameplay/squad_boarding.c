// Squad boarding (`squadboarding` in gcsd_settings.ini, set on the "second drop" tab of the game
// options): once one member of a squad rides in a carrier,
// the other members that drive to the same carrier board it at once, instead of each driving up
// to it first.

#include "mod.h"
#include "game_entity.h"
#include "sim.h"

// Byte offsets in game objects, and addresses of game data and functions in gc.exe.
#define ENTITY_ALIVE 0x3c
#define ENTITY_SQUAD_ID 0x3e
#define MOVER_TARGET 0x50
#define SERVER_POINTER_ADDRESS 0x82f504
#define SERVER_SESSION 0x3c
#define ADD_REFERENCE_ADDRESS 0x50de30
#define FIND_SERVER_SQUAD_ADDRESS 0x4ee960
#define SEND_APC_ENTRY_ADDRESS 0x4f1cf0

typedef void(THISCALL *AddReferenceFunction)(void *entity);
typedef void *(THISCALL *FindServerSquadFunction)(void *server, int squad_id);
typedef void(THISCALL *SendApcEntryFunction)(void *session, void *squad);


// `is_driving_to` tells whether a unit is alive, rides in no carrier, and has `carrier` as the
// target of its mover.
static bool is_driving_to(const void *entity, const void *carrier) {
    const void *mover = read_pointer(entity, ENTITY_MOVER);
    bool is_alive = read_byte(entity, ENTITY_ALIVE) != 0;
    bool is_on_ground = read_pointer(entity, ENTITY_CARRIER) == NULL;
    if (!mover || !is_alive || !is_on_ground)
        return false;
    return read_pointer(mover, MOVER_TARGET) == carrier;
}


// `board_member` puts a unit into `carrier` with the steps that the game's mover tick (0x50f61d
// to 0x50f64d) takes when a unit reaches its carrier: it sets the carrier, adds a reference to
// it, and calls the APC entry function (0x4f1cf0) for the server copy of the unit's squad.
static void board_member(void *entity, void *carrier, void *server) {
    write_pointer(entity, ENTITY_CARRIER, carrier);
    ((AddReferenceFunction)ADD_REFERENCE_ADDRESS)(carrier);
    void *session = read_pointer(server, SERVER_SESSION);
    int squad_id = read_u16(entity, ENTITY_SQUAD_ID);
    void *squad = ((FindServerSquadFunction)FIND_SERVER_SQUAD_ADDRESS)(server, squad_id);
    if (squad)
        ((SendApcEntryFunction)SEND_APC_ENTRY_ADDRESS)(session, squad);
}


// `board_whole_squad` boards each squad member that drives to a carrier in which another member
// already rides, and returns how many members it boarded.
static int board_whole_squad(const void *squad_object, void *server) {
    int member_count;
    void **members = get_members(squad_object, &member_count);
    int boarded_count = 0;
    for (int carried_index = 0; carried_index < member_count; carried_index++) {
        void *carrier = read_pointer(members[carried_index], ENTITY_CARRIER);
        if (!carrier)
            continue;
        for (int member_index = 0; member_index < member_count; member_index++) {
            void *entity = members[member_index];
            if (!is_driving_to(entity, carrier))
                continue;
            board_member(entity, carrier, server);
            boarded_count++;
        }
    }
    return boarded_count;
}


// `note_squad_boarding_frame` runs once per frame. While `is_active` (a mission runs and the mod
// is on) and `squadboarding` is on, it boards the rest of each squad that has a member in a
// carrier.
void note_squad_boarding_frame(bool is_active) {
    if (!is_active || !is_squad_boarding_on)
        return;
    void *server = read_pointer((const void *)SERVER_POINTER_ADDRESS, 0);
    if (!server || !read_pointer(server, SERVER_SESSION))
        return;
    for (int slot_index = 0; slot_index < MAX_SQUADS; slot_index++) {
        const void *squad_object = get_game_squad(slot_index);
        if (!squad_object)
            continue;
        int boarded_count = board_whole_squad(squad_object, server);
        if (boarded_count > 0)
            write_log("squad boarding: %d more units of squad %d boarded", boarded_count,
                      slot_index);
    }
}
