// Squad boarding (`squadboarding` in gcsd_settings.ini, set on the "second drop" tab of the game
// options): once one member of a squad rides in a carrier,
// the other members that drive to the same carrier board it at once, instead of each driving up
// to it first.

#include "mod.h"
#include "gameplay.h"
#include "gc_entities.h"
#include "gc_sessions.h"
#include "gc_squads.h"
#include "pathfinding.h"


// `is_driving_to` tells whether a unit is alive, rides in no carrier, and has `carrier` as the
// target of its mover.
static bool is_driving_to(const void *entity, const void *carrier) {
    const void *mover = gc_read_pointer(entity, ENTITY_MOVER);
    bool is_alive = gc_read_byte(entity, ENTITY_ALIVE) != 0;
    bool is_on_ground = gc_read_pointer(entity, ENTITY_CARRIER) == NULL;
    if (!mover || !is_alive || !is_on_ground)
        return false;
    return gc_read_pointer(mover, MOVER_TARGET) == carrier;
}


// `board_whole_squad` boards each squad member that drives to a carrier in which another member
// already rides, and returns how many members it boarded.
static int board_whole_squad(const void *squad_object, void *session) {
    int member_count;
    void **members = gc_get_members(squad_object, &member_count);
    int boarded_count = 0;
    for (int carried_index = 0; carried_index < member_count; carried_index++) {
        void *carrier = gc_read_pointer(members[carried_index], ENTITY_CARRIER);
        if (!carrier)
            continue;
        for (int member_index = 0; member_index < member_count; member_index++) {
            void *entity = members[member_index];
            if (!is_driving_to(entity, carrier))
                continue;
            gc_board_member(entity, carrier, session);
            boarded_count++;
        }
    }
    return boarded_count;
}


// `squad_boarding_note_frame` runs once per frame. While `is_active` (a mission runs and the mod
// is on) and `squadboarding` is on, it boards the rest of each squad that has a member in a
// carrier.
void squad_boarding_note_frame(bool is_active) {
    if (!is_active || !switches_is_squad_boarding_on)
        return;
    void *session = gc_find_server_session();
    if (!session)
        return;
    for (int slot_index = 0; slot_index < MAX_SQUADS; slot_index++) {
        const void *squad_object = bridge_get_game_squad(slot_index);
        if (!squad_object)
            continue;
        int boarded_count = board_whole_squad(squad_object, session);
        if (boarded_count > 0)
            mod_write_log("squad_boarding: %d more units of squad %d boarded", boarded_count,
                          slot_index);
    }
}
