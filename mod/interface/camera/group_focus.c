// Group focus: a double press of a group key (1 to 0) selects the group as in the base game, and
// then centers the camera on one of its squads, no farther than the game's tracking camera at
// its largest zoom level. The camera keeps its turn and tilt, and then follows the squad until
// another camera move. During the follow, a turn or tilt input orbits the camera around the
// unit, and each mouse wheel step moves it to the game's tracking camera distance at the next
// zoom level. In a group of several squads, each further double press of the same key moves the
// camera to the next squad. Where this game runs the server, the camera centers on the APC that
// carries a squad instead of the squad. With `camera_zoom_range` on, the zoom steps have three
// close levels, at heights of 15, 50, and 130 m, in place of the five game levels.
//
// Addresses are code and data addresses in gc.exe, and the other numbers below are byte offsets
// in game objects. Each `*_STOLEN_BYTES` constant is the length of the whole instructions that a
// hook overwrites at its address.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "game_entity.h"
#include "game_object.h"
#include "sim.h"

// Selects a group. Its only caller is the key handler (0x4d04d0), for keys 1 to 0 without the
// group-assign modifier. `is_new_selection` is 1 when Shift is not held, and 0 adds the group to
// the selection. The stolen bytes are push ebx, push esi, and mov esi, [esp+0xc].
#define SELECT_GROUP_ADDRESS 0x4b8520
#define SELECT_GROUP_STOLEN_BYTES 6

// Squad member functions
#define HAS_MEMBERS_ADDRESS 0x4c6920          // nonzero when the member list is not empty
#define GET_FIRST_MEMBER_ADDRESS 0x4c6930     // 16-bit entity id, 600 for an empty list

// Game functions that move the camera without turning or zooming it. The game calls them with
// the same flags when the player clicks an object in a side panel list.
#define FREE_CAMERA_ADDRESS 0x4aee50
#define SET_CAMERA_TARGET_ADDRESS 0x4c0d00
#define INTERFACE_CAMERA 0x1c4                // camera object in the game interface
#define IS_TARGET_MOVE_SMOOTH 0
#define IS_CAMERA_HEIGHT_ADDED 1
#define MIN_FOCUS_DISTANCE_METERS 5.0f        // mod choice that keeps the orbit distance positive
// Easing rate of the follow distance, the rate of the game's camera point easing (float at
// 0x6120d4).
#define ZOOM_EASE_PER_SECOND 3.2f
// Game settings block, and its frame time in seconds, a double that the camera code reads. The
// timing function (0x428670) stores it.
#define GAME_SETTINGS_POINTER_ADDRESS 0x6a8094
#define SETTINGS_FRAME_SECONDS 0x1a8
#define GROUND_HEIGHT_ADDRESS 0x4e5e60        // ground height at (x, y), not a camera move

// Camera update: a thiscall on the camera, whose only caller (0x4afc00) passes the interface
// camera. The hook runs before it. The stolen bytes are mov eax, fs:[0].
#define CAMERA_UPDATE_ADDRESS 0x4c09d0
#define CAMERA_UPDATE_STOLEN_BYTES 6
// WHY: the key camera (0x4b0060) reads the wheel direction that the mouse update (0x418fc0)
// stored at mouse +0x30 (1 wheel up, 2 wheel down) and calls the zoom level step up (0x4b5e00)
// or down (0x4b5e50); the zoom keys call the same steps, so only that byte is swapped.
#define KEY_CAMERA_ADDRESS 0x4b0060
#define KEY_CAMERA_STOLEN_BYTES 6
#define MOUSE_POINTER_ADDRESS 0x69b694
#define MOUSE_WHEEL_DIRECTION 0x30
#define WHEEL_UP 1
#define WHEEL_DOWN 2
#define CAMERA_MODE 0x654
#define FREE_CAMERA_MODE 1                    // other modes include the game's squad tracking
#define CAMERA_TARGET_X 0x680
#define CAMERA_TARGET_Y 0x688
// Largest target shift since the mod set the target that still counts as no camera move.
#define FOLLOW_TARGET_TOLERANCE_METERS 0.01f

// Free camera fields: the camera height above the ground, and the free tilt and yaw in radians,
// which the free camera update (0x4c1380) eases the shown angles toward. In free mode, the update
// keeps the camera `CAMERA_HEIGHT` above the ground at its target point. The camera height is
// also the game's zoom: it is the interface field at +0x808 that the zoom pick (0x4b5ea0) sets.
// The mouse wheel zoom steps (0x4b5e00 up, 0x4b5e50 down) set it to the next level above or
// below the present height, in the table at interface +0x9bc to +0x9cc (2.5, 10, 50, 100, 180 m).
//
// The shown tilt and yaw are the angles of the view on screen. The move is the pending scroll
// input: the key camera (0x4b0060) fills it through another function (0x4c0f40), and the free
// update adds it to the target and then clears it. The camera point is the camera position, with
// its altitude stored between x and y. The camera update (0x4c09d0) raises a camera height below
// `MIN_CAMERA_HEIGHT_METERS` to it.
//
// For a yaw, the view points along -(sin(yaw), cos(yaw)) in (x, y). The tracking update
// (0x4c0fd0) puts the camera at the tracked point plus (sin(yaw), cos(yaw)) times the tracking
// distance, and then looks back at that point. Both modes build the view matrix from the yaw plus
// pi (a double at 0x611fb0), and the free mode start (0x4c0c70) copies the tracking angles into
// the free ones, which gives both modes the same yaw convention.
//
//   Map view, north up:
//
//      N
//      ^    o camera, at the looked-at point plus (sin(yaw), cos(yaw)) times a distance
//      |   /
//      |  /   yaw, clockwise from north
//      | /
//      *  looked-at point; the view points from the camera back to it
//
#define CAMERA_HEIGHT 0x644
#define CAMERA_TILT 0x664
#define CAMERA_YAW 0x668
#define CAMERA_SHOWN_TILT 0x658
#define CAMERA_SHOWN_YAW 0x65c
#define CAMERA_MOVE_X 0x6a4
#define CAMERA_MOVE_Y 0x6a8
#define CAMERA_POINT_X 0x68c
#define CAMERA_POINT_ALTITUDE 0x690
#define CAMERA_POINT_Y 0x694
#define MIN_CAMERA_HEIGHT_METERS 3.0f

// Lowest tilt that `get_view_tilt` returns, about 6 degrees. It is a mod choice, not a game
// value. At this tilt and the largest distance from `get_max_view_distance`, about 216 m,
// `center_camera` puts the camera about 22 m above the unit and about 215 m from it along the
// ground. With `camera_zoom_range` on, the largest distance is about 169 m, and the camera is
// about 17 m above the unit and about 168 m from it along the ground.
#define MIN_VIEW_TILT_RADIANS 0.1f

// Tracking distance: the tracking update (0x4c0fd0) puts the camera point `CAMERA_HEIGHT` above
// the tracked unit, and the eye a further distance (camera +0x6e4) away from it along
// (sin(shown yaw), cos(shown yaw)). The camera update (0x4c09d0) eases that distance toward
// `CAMERA_TRACKING_DISTANCE`, which the zoom pick (0x4b5ea0) copies from interface +0x80c. A
// tracking distance below 5 m is raised to 5 m. The zoom level tables at interface +0x9bc and
// +0x9d0 hold five heights (2.5, 10, 50, 100, 180 m) and five tracking distances (5, 20, 50,
// 100, 120 m), with the largest level last. With `camera_zoom_range` on, `apply_zoom_levels`
// writes the close levels into both tables.
#define CAMERA_TRACKING_DISTANCE 0x648
#define INTERFACE_LARGEST_ZOOM_HEIGHT 0x9cc
#define INTERFACE_LARGEST_TRACKING_DISTANCE 0x9e0
#define INTERFACE_ZOOM_HEIGHTS 0x9bc
#define INTERFACE_TRACKING_DISTANCES 0x9d0
#define ZOOM_LEVEL_COUNT 5

static const float GAME_ZOOM_HEIGHTS[ZOOM_LEVEL_COUNT] = {2.5f, 10, 50, 100, 180};
static const float GAME_TRACKING_DISTANCES[ZOOM_LEVEL_COUNT] = {5, 20, 50, 100, 120};
// Close zoom levels of `camera_zoom_range`. The heights 15, 50, and 130 m are a mod choice. The
// game zoom steps always walk all 5 table entries, and a step never stops on a repeated level.
// The repeated end levels therefore leave three levels. The interface init (0x4a98b0) starts the
// zoom at level 2, which is 50 m in both tables. Each close tracking distance is the game value
// at that height, interpolated linearly between the two nearest game levels.
static const float CLOSE_ZOOM_HEIGHTS[ZOOM_LEVEL_COUNT] = {15, 15, 50, 130, 130};
static const float CLOSE_TRACKING_DISTANCES[ZOOM_LEVEL_COUNT] = {23.75f, 23.75f, 50, 107.5f,
                                                                 107.5f};

// Client entities: 600 pointers indexed by the 16-bit entity id. The shown position is the one
// that the tracking camera (0x4c20c0) reads for the tracked unit.
#define CLIENT_ENTITY_TABLE_ADDRESS 0x6e6320
#define ENTITY_SHOWN_X 0x44
#define ENTITY_SHOWN_HEIGHT 0x48
#define ENTITY_SHOWN_Y 0x4c

// Interface squad list: each node holds a squad pointer and the next node.
#define INTERFACE_SQUAD_LIST 0x1a4
#define SQUAD_NODE_SQUAD 0
#define SQUAD_NODE_NEXT 4
#define SQUAD_NUMBER 0x28                     // byte that the squad search (0x4aee70) matches

// Carrying APC: only the server entity of a member points to the APC that carries it
// (`ENTITY_CARRIER`, docs/game/entities.md, section "APC boarding"). The carrier is therefore
// found through the server squad (`find_server_squad`, game_entity.h), which exists only where
// this game runs the server, as in single player. The client squad holds the 16-bit id of its
// server squad at `+2`. Server and client entities share their ids, at `+0x4c` of the server
// entity.
#define CLIENT_SQUAD_ID 2
#define SERVER_ENTITY_ID 0x4c
#define NO_ENTITY 600                         // entity id of no entity, as for an empty list

// Group lists: one `GROUP_BYTES` entry per group index, starting with its first node. The entry
// also holds a game iterator at +4 and the squad count at +0xc. Each node holds a squad number
// and the next node.
#define INTERFACE_GROUPS 0x10d40
#define GROUP_BYTES 0x10
#define GROUP_NODE_SQUAD_NUMBER 0
#define GROUP_NODE_NEXT 4
#define MAX_GROUP_SQUADS 64                   // bound of the local array; game limit unknown

// Byte per squad number: the group selection (0x4b8520) and the click selection (0x4b6de0)
// select a squad only when its byte is set. TODO: confirm what the byte means.
#define SELECTABLE_SQUADS_ADDRESS 0x6eb09c

// Script flags: `EnableCameraMovement`, `EnableTrackSquad`, and `EnableSelect` set them, and
// only tutorial scripts are known to clear them.
#define CAMERA_MOVE_ALLOWED_ADDRESS 0x67d0c4
#define SQUAD_TRACKING_ALLOWED_ADDRESS 0x67d0c7
#define SELECT_ALLOWED_ADDRESS 0x67d0c8

#define NO_GROUP -1                           // no group key pressed yet
#define DOUBLE_PRESS_MILLISECONDS 300         // longest time between the presses of a double press

typedef void(THISCALL *SelectGroupFunction)(void *game_interface, unsigned group_index,
                                             int is_new_selection);
// `FreeCameraFunction` puts the camera in free mode 1 and clears the tracked entity id at
// interface +0x810 (600 means none). A tracking camera gets its tracking angles copied into the
// free angles; otherwise, the view would jump.
typedef void(THISCALL *FreeCameraFunction)(void *game_interface);
// `SetCameraTargetFunction` sets the camera target point and leaves the angles and the zoom
// unchanged. With `is_smooth` 0, it also moves the view to the target at once, and
// `is_camera_height_added` 1 adds the camera height at +0x644 to `height`, as the tracking start
// (0x4c0dc0) does. Both flags are bytes in the game, each passed in a 4-byte stack slot.
typedef void(THISCALL *SetCameraTargetFunction)(void *camera, float x, float height, float y,
                                                int is_smooth, int is_camera_height_added);
// `GroundHeightFunction` is a cdecl function that returns the ground height at (x, y) in st0.
typedef float (*GroundHeightFunction)(float x, float y);
typedef void(THISCALL *CameraUpdateFunction)(void *camera);
typedef void(THISCALL *KeyCameraFunction)(void *game_interface);

// Camera follow of a centered squad. The camera orbits the first squad member at `distance` along
// the line of sight, and `distance` eases toward `target_distance`, which zoom steps change. The
// `last_target_*` fields hold the target that the mod set last, and `zoom_height` holds the
// camera height that the game's zoom set.
typedef struct {
    bool is_on;
    void *game_interface;
    void *camera;
    uint8_t squad_number;
    uint16_t entity_id;
    float distance;
    float target_distance;
    float last_target_x;
    float last_target_y;
    float zoom_height;
} CameraFollow;
typedef uint8_t(THISCALL *HasMembersFunction)(const void *squad);
typedef uint16_t(THISCALL *GetFirstMemberFunction)(void *squad);

static SelectGroupFunction original_select_group;
static CameraUpdateFunction original_camera_update;
static KeyCameraFunction original_key_camera;
static CameraFollow follow;
static const ModConfig *zoom_config;          // read at each key camera call

// The last group key press, timed with `GetTickCount`.
static int last_group_index = NO_GROUP;
static DWORD last_press_milliseconds;

// The group whose squads the double presses cycle through, and the index of the squad that the
// next double press moves the camera to, in the list from `list_group_squads`.
static int focused_group_index = NO_GROUP;
static int next_squad_index;


// `is_game_flag_set` tells whether the game's flag byte at `address` is nonzero.
static bool is_game_flag_set(uintptr_t address) {
    return *(const uint8_t *)address != 0;
}


// `can_focus_squad` tells whether the scripts allow selection, camera movement, and squad
// tracking. The game's double click follows a squad only with the last two flags set, and the
// group selection (0x4b8520) selects a group only with the first one set.
static bool can_focus_squad(void) {
    bool can_select = is_game_flag_set(SELECT_ALLOWED_ADDRESS);
    bool can_move_camera = is_game_flag_set(CAMERA_MOVE_ALLOWED_ADDRESS);
    bool can_track_squad = is_game_flag_set(SQUAD_TRACKING_ALLOWED_ADDRESS);
    return can_select && can_move_camera && can_track_squad;
}


// `find_squad` returns the squad with the number `squad_number` in the interface squad list, or
// NULL when there is none.
static void *find_squad(const void *game_interface, uint8_t squad_number) {
    const void *node = read_pointer(game_interface, INTERFACE_SQUAD_LIST);
    while (node) {
        void *squad = read_pointer(node, SQUAD_NODE_SQUAD);
        if (read_byte(squad, SQUAD_NUMBER) == squad_number)
            return squad;
        node = read_pointer(node, SQUAD_NODE_NEXT);
    }
    return NULL;
}


// `list_group_squads` fills `squads` with the squads of group `group_index`, in the group list
// order, and returns their count. Like the game, it skips squads whose byte is not set at
// `SELECTABLE_SQUADS_ADDRESS`, as the group selection (0x4b8520) does, and squads without
// members, as the squad search (0x4aee70) does.
static int list_group_squads(const void *game_interface, int group_index, void **squads) {
    const uint8_t *selectable = (const uint8_t *)SELECTABLE_SQUADS_ADDRESS;
    HasMembersFunction has_members = (HasMembersFunction)HAS_MEMBERS_ADDRESS;
    int group_offset = INTERFACE_GROUPS + group_index * GROUP_BYTES;
    const void *node = read_pointer(game_interface, group_offset);
    int squad_count = 0;
    while (node && squad_count < MAX_GROUP_SQUADS) {
        uint8_t squad_number = read_byte(node, GROUP_NODE_SQUAD_NUMBER);
        void *squad = NULL;
        if (selectable[squad_number])
            squad = find_squad(game_interface, squad_number);
        if (squad && has_members(squad)) {
            squads[squad_count] = squad;
            squad_count++;
        }
        node = read_pointer(node, GROUP_NODE_NEXT);
    }
    return squad_count;
}


// `stop_camera_motion` freezes the view at the angles on screen and drops the pending scroll.
// Without it, the free camera update (0x4c1380) would keep easing the shown tilt and yaw toward
// the free ones and add the scroll input to the target, which would move the view off the unit.
static void stop_camera_motion(void *camera) {
    write_float(camera, CAMERA_TILT, read_float(camera, CAMERA_SHOWN_TILT));
    write_float(camera, CAMERA_YAW, read_float(camera, CAMERA_SHOWN_YAW));
    write_float(camera, CAMERA_MOVE_X, 0);
    write_float(camera, CAMERA_MOVE_Y, 0);
}


// `get_view_tilt` returns the camera tilt at `tilt_offset`, the free or the shown tilt, raised to
// `MIN_VIEW_TILT_RADIANS` when the tilt does not look down at the ground.
static float get_view_tilt(const void *camera, int tilt_offset) {
    float tilt = read_float(camera, tilt_offset);

    // The game's tilt limit (0x4c2330) keeps the tilt in [0, 2 pi) and moves tilts in
    // (pi/2, 3 pi/2) to pi/2 or 3 pi/2. Tilts from 0 to pi/2 look down, and tilts from 3 pi/2 up
    // look up. A tilt that looks up would put the camera below the unit, and a tilt near 0 would
    // put it at the unit height.
    bool is_tilt_usable = tilt > MIN_VIEW_TILT_RADIANS && tilt <= PI / 2;
    if (!is_tilt_usable)
        tilt = MIN_VIEW_TILT_RADIANS;
    return tilt;
}


// `measure_view_distance` returns the distance from the camera to the ground in the view center,
// along the line of sight given by `yaw` and `tilt`.
static float measure_view_distance(const void *camera, float yaw, float tilt) {
    // The camera height is over the ground under the camera, not under the view center. It gives
    // the view center as it would be on flat ground.
    GroundHeightFunction get_ground_height = (GroundHeightFunction)GROUND_HEIGHT_ADDRESS;
    float tilt_sine = sinf(tilt);
    float flat_distance = read_float(camera, CAMERA_HEIGHT) / tilt_sine;
    float ahead_distance = flat_distance * cosf(tilt);
    float center_x = read_float(camera, CAMERA_POINT_X) - sinf(yaw) * ahead_distance;
    float center_y = read_float(camera, CAMERA_POINT_Y) - cosf(yaw) * ahead_distance;

    // The drop from the camera point to the ground there gives the distance. Without the lower
    // limit, a view center on higher ground than the camera would give a negative distance.
    float center_ground_height = get_ground_height(center_x, center_y);
    float drop = read_float(camera, CAMERA_POINT_ALTITUDE) - center_ground_height;
    return fmaxf(drop, MIN_CAMERA_HEIGHT_METERS) / tilt_sine;
}


// `get_tracking_view_distance` returns the distance from the game's tracking camera eye to the
// tracked unit, with the eye `zoom_height` above the unit and `tracking_distance` from it along
// the ground. At the five game zoom levels, it is about 5.6, 22.4, 70.7, 141.4, and 216.3 m, and
// at the close levels of `camera_zoom_range`, about 28.1, 70.7, and 168.7 m.
static float get_tracking_view_distance(float zoom_height, float tracking_distance) {
    return sqrtf(zoom_height * zoom_height + tracking_distance * tracking_distance);
}


// `get_max_view_distance` returns the tracking camera distance at the largest zoom level, about
// 216 m (about 169 m with `camera_zoom_range` on), from the zoom level tables in the game
// interface.
static float get_max_view_distance(const void *game_interface) {
    float zoom_height = read_float(game_interface, INTERFACE_LARGEST_ZOOM_HEIGHT);
    float tracking_distance = read_float(game_interface, INTERFACE_LARGEST_TRACKING_DISTANCE);
    return get_tracking_view_distance(zoom_height, tracking_distance);
}


// `find_entity` returns the client entity with the id `entity_id`, or NULL for an empty entry.
static const void *find_entity(uint16_t entity_id) {
    const void *const *entities = (const void *const *)CLIENT_ENTITY_TABLE_ADDRESS;
    return entities[entity_id];
}


// `find_carrier_id` returns the id of the APC that carries the member `member_id` of
// `client_squad`, or `NO_ENTITY` when the member is not carried or this game runs no server.
static uint16_t find_carrier_id(const void *client_squad, uint16_t member_id) {
    const void *squad = find_server_squad(read_u16(client_squad, CLIENT_SQUAD_ID));
    if (!squad)
        return NO_ENTITY;

    // The server member with the same id holds the carrier.
    int member_count;
    void **members = get_members(squad, &member_count);
    for (int member_index = 0; member_index < member_count; member_index++) {
        const void *member = members[member_index];
        if (read_u16(member, SERVER_ENTITY_ID) != member_id)
            continue;
        const void *carrier = read_pointer(member, ENTITY_CARRIER);
        return carrier ? read_u16(carrier, SERVER_ENTITY_ID) : NO_ENTITY;
    }
    return NO_ENTITY;
}


// `find_focus_entity_id` returns the id of the entity that the camera centers on for
// `client_squad`: the APC that carries its first member, or else that member.
static uint16_t find_focus_entity_id(void *client_squad) {
    GetFirstMemberFunction get_first_member = (GetFirstMemberFunction)GET_FIRST_MEMBER_ADDRESS;
    uint16_t member_id = get_first_member(client_squad);
    uint16_t carrier_id = find_carrier_id(client_squad, member_id);
    return carrier_id != NO_ENTITY ? carrier_id : member_id;
}


// `start_follow` makes `hook_camera_update` orbit the camera around the entity `entity_id`, the
// first member of squad `squad_number` or its carrying APC, at `view_distance` along the line of
// sight.
static void start_follow(void *game_interface, void *camera, uint8_t squad_number,
                         uint16_t entity_id, float view_distance) {
    follow = (CameraFollow){
        .is_on = true,
        .game_interface = game_interface,
        .camera = camera,
        .squad_number = squad_number,
        .entity_id = entity_id,
        .distance = view_distance,
        .target_distance = view_distance,
        .last_target_x = read_float(camera, CAMERA_TARGET_X),
        .last_target_y = read_float(camera, CAMERA_TARGET_Y),
        .zoom_height = read_float(camera, CAMERA_HEIGHT),
    };
}


// `stop_follow` ends the camera follow and logs `reason`.
static void stop_follow(const char *reason) {
    follow.is_on = false;
    write_log("group camera follow stopped: %s", reason);
}


// `is_camera_moved_elsewhere` tells whether other code moved the camera since the mod set it. The
// key camera (0x4b0060) fills the scroll input. A minimap click, the map edge limit in the camera
// update (0x4c09d0), or other callers of the target setter (0x4c0d00) move the target.
static bool is_camera_moved_elsewhere(const void *camera) {
    bool is_scrolled_x = read_float(camera, CAMERA_MOVE_X) != 0;
    bool is_scrolled_y = read_float(camera, CAMERA_MOVE_Y) != 0;
    float target_shift_x = read_float(camera, CAMERA_TARGET_X) - follow.last_target_x;
    float target_shift_y = read_float(camera, CAMERA_TARGET_Y) - follow.last_target_y;
    bool is_target_x_moved = fabsf(target_shift_x) > FOLLOW_TARGET_TOLERANCE_METERS;
    bool is_target_y_moved = fabsf(target_shift_y) > FOLLOW_TARGET_TOLERANCE_METERS;
    bool is_scrolled = is_scrolled_x || is_scrolled_y;
    bool is_target_moved = is_target_x_moved || is_target_y_moved;
    return is_scrolled || is_target_moved;
}


// `read_frame_seconds` returns the frame time from the game settings block, the value that the
// camera code uses.
static float read_frame_seconds(void) {
    const void *settings = *(void *const *)GAME_SETTINGS_POINTER_ADDRESS;
    return (float)read_double(settings, SETTINGS_FRAME_SECONDS);
}


// `compute_camera_height` returns the camera height above the ground at the target that puts the
// camera at `camera_altitude`. It raises a lower height to `MIN_CAMERA_HEIGHT_METERS`, as the
// camera update (0x4c09d0) does.
static float compute_camera_height(float camera_altitude, float target_ground_height) {
    return fmaxf(camera_altitude - target_ground_height, MIN_CAMERA_HEIGHT_METERS);
}


// `move_follow_camera` puts the camera `follow.distance` from `entity` along the line of sight
// given by `yaw` and `tilt`, with the unit in the view center. The camera point moves at once.
static void move_follow_camera(void *camera, const void *entity, float yaw, float tilt) {
    GroundHeightFunction get_ground_height = (GroundHeightFunction)GROUND_HEIGHT_ADDRESS;
    SetCameraTargetFunction set_camera_target =
        (SetCameraTargetFunction)SET_CAMERA_TARGET_ADDRESS;
    float ground_distance = follow.distance * cosf(tilt);
    float target_x = read_float(entity, ENTITY_SHOWN_X) + sinf(yaw) * ground_distance;
    float target_y = read_float(entity, ENTITY_SHOWN_Y) + cosf(yaw) * ground_distance;
    float target_ground_height = get_ground_height(target_x, target_y);
    float camera_altitude = read_float(entity, ENTITY_SHOWN_HEIGHT) + follow.distance * sinf(tilt);

    // The target setter adds the camera height to the target ground height, which puts the
    // camera at `camera_altitude`.
    float camera_height = compute_camera_height(camera_altitude, target_ground_height);
    write_float(camera, CAMERA_HEIGHT, camera_height);
    set_camera_target(camera, target_x, target_ground_height, target_y, IS_TARGET_MOVE_SMOOTH,
                      IS_CAMERA_HEIGHT_ADDED);

    // `follow_squad` compares these values with the camera in the next frame.
    follow.last_target_x = target_x;
    follow.last_target_y = target_y;
}


// `follow_squad` moves the camera with the first member of the followed squad, or with the APC
// that carries it, and stops the follow at a camera move that the mod did not make, or when the
// squad has no units left.
static void follow_squad(void *camera) {
    // A mode other than free mode means, for example, that a double click on a squad started the
    // game's tracking.
    if (read_int(camera, CAMERA_MODE) != FREE_CAMERA_MODE) {
        stop_follow("the game camera mode changed");
        return;
    }
    if (is_camera_moved_elsewhere(camera)) {
        stop_follow("the camera was moved");
        return;
    }

    // The squad is found again by number in each frame. A stored squad pointer could point to
    // freed memory after the game destroyed the squad.
    HasMembersFunction has_members = (HasMembersFunction)HAS_MEMBERS_ADDRESS;
    void *squad = find_squad(follow.game_interface, follow.squad_number);
    if (!squad || !has_members(squad)) {
        stop_follow("the squad has no units");
        return;
    }
    uint16_t entity_id = find_focus_entity_id(squad);
    const void *entity = find_entity(entity_id);
    if (!entity) {
        stop_follow("the squad leader is gone");
        return;
    }

    // A new first member, after the old one died, is orbited at the same distance and angles,
    // and so is the APC when the squad boards it or the squad when it leaves the APC.
    follow.entity_id = entity_id;

    // The shown angles are those of the view on screen. With them, the unit stays in the view
    // center while the view turns.
    float yaw = read_float(camera, CAMERA_SHOWN_YAW);
    float tilt = get_view_tilt(camera, CAMERA_SHOWN_TILT);

    // A camera height change since the last frame is a zoom input: a wheel step to the next zoom
    // level, or the zoom keys, which change only the height.
    float zoom_height = read_float(camera, CAMERA_HEIGHT);
    if (zoom_height != follow.zoom_height) {
        // The target is the game's tracking camera distance at the new height, and the tilt and
        // turn stay as the player set them. A step added to the present distance would depend on
        // the start distance, and at a low tilt it could go far past the largest zoom level.
        float tracking_distance = read_float(camera, CAMERA_TRACKING_DISTANCE);
        float level_distance = get_tracking_view_distance(zoom_height, tracking_distance);
        follow.target_distance = fmaxf(level_distance, MIN_FOCUS_DISTANCE_METERS);
    }
    follow.zoom_height = zoom_height;

    // An ease factor above 1, after a long frame, would overshoot `target_distance`.
    float ease = fminf(ZOOM_EASE_PER_SECOND * read_frame_seconds(), 1);
    follow.distance += (follow.target_distance - follow.distance) * ease;
    move_follow_camera(camera, entity, yaw, tilt);
}


// `hook_camera_update` replaces the camera update (0x4c09d0). During the follow, it moves the
// camera with the followed squad before the game's update, and puts the game's camera height
// back after it.
static void THISCALL hook_camera_update(void *camera) {
    if (follow.is_on && camera == follow.camera)
        follow_squad(camera);
    original_camera_update(camera);

    // The zoom steps go to the next level above or below the present height. The follow height
    // sits a little off a level, and a step from it could go only to the nearest level, a change
    // too small to see.
    if (follow.is_on && camera == follow.camera)
        write_float(camera, CAMERA_HEIGHT, follow.zoom_height);
}


// `reset_group_focus` ends the follow. The stored interface and squad number belong to the
// mission before the map load.
void reset_group_focus(void) {
    follow.is_on = false;
}


// `center_camera` puts the entity `entity_id` in the view center, keeps the camera turn and tilt,
// and starts the follow of squad `squad_number`. It avoids the game's squad tracking: its update
// (0x4c0fd0) would turn the camera toward the unit heading and a fixed tilt.
static void center_camera(void *game_interface, uint8_t squad_number, uint16_t entity_id) {
    // The game also checks a table entry for NULL before it reads the entity.
    const void *entity = find_entity(entity_id);
    if (!entity)
        return;

    // Free mode ends any squad tracking; otherwise, the camera would keep moving with the
    // tracked unit.
    FreeCameraFunction free_camera = (FreeCameraFunction)FREE_CAMERA_ADDRESS;
    SetCameraTargetFunction set_camera_target =
        (SetCameraTargetFunction)SET_CAMERA_TARGET_ADDRESS;
    free_camera(game_interface);

    // `stop_camera_motion` sets the free angles to the angles on screen, and the angles are read
    // after it. It runs after `free_camera`, whose free mode start (0x4c0c70) would otherwise
    // overwrite the free angles of a tracking camera with its tracking angles.
    void *camera = get_field_address(game_interface, INTERFACE_CAMERA);
    stop_camera_motion(camera);
    float yaw = read_float(camera, CAMERA_YAW);
    float tilt = get_view_tilt(camera, CAMERA_TILT);

    // The free camera looks along -(sin(yaw), cos(yaw)) and down by the tilt. A camera
    // `view_distance` * sin(tilt) above the unit, with the target `view_distance` * cos(tilt) from
    // the unit along (sin(yaw), cos(yaw)), puts the unit in the view center at that distance, for
    // any ground under the camera. A camera that is already closer keeps its distance.
    //
    //   Side view, in the vertical plane through the unit and the camera:
    //
    //                         camera o
    //                              . |
    //         view_distance     .    |  view_distance * sin(tilt)
    //                        .       |
    //                     .  tilt    |
    //               unit *-----------+ target, under the camera
    //                    |<--------->|
    //                    view_distance * cos(tilt), along (sin(yaw), cos(yaw))
    //
    float tilt_sine = sinf(tilt);
    float current_distance = measure_view_distance(camera, yaw, tilt);
    float view_distance = fminf(current_distance, get_max_view_distance(game_interface));
    float ground_distance = view_distance * cosf(tilt);
    float target_x = read_float(entity, ENTITY_SHOWN_X) + sinf(yaw) * ground_distance;
    float unit_height = read_float(entity, ENTITY_SHOWN_HEIGHT);
    float target_y = read_float(entity, ENTITY_SHOWN_Y) + cosf(yaw) * ground_distance;

    // The free camera update (0x4c1380) keeps the camera altitude at the ground height at the
    // target plus the camera height. With the old camera height, the camera would not stay at
    // `camera_altitude`.
    GroundHeightFunction get_ground_height = (GroundHeightFunction)GROUND_HEIGHT_ADDRESS;
    float target_ground_height = get_ground_height(target_x, target_y);
    float camera_altitude = unit_height + view_distance * tilt_sine;
    float camera_height = compute_camera_height(camera_altitude, target_ground_height);
    write_float(camera, CAMERA_HEIGHT, camera_height);

    // A new camera height changes the zoom. TODO: confirm whether the game later snaps the height
    // back to a zoom level, for example at the next zoom input. Near a map edge, the camera
    // update (0x4c09d0) keeps the camera inside the map limits at camera +0x6e8 to +0x6f4, which
    // could put it closer to the unit or off the line of sight. That target shift would also stop
    // the follow. TODO: confirm.
    set_camera_target(camera, target_x, target_ground_height, target_y, IS_TARGET_MOVE_SMOOTH,
                      IS_CAMERA_HEIGHT_ADDED);
    start_follow(game_interface, camera, squad_number, entity_id, view_distance);
}


// `focus_group_squad` centers the camera on the first unit of the next squad in group
// `group_index`, or on the APC that carries that unit, and follows that squad.
static void focus_group_squad(void *game_interface, int group_index) {
    void *squads[MAX_GROUP_SQUADS];
    int squad_count = list_group_squads(game_interface, group_index, squads);
    if (squad_count == 0)
        return;

    // The modulo wraps after the last squad. It also keeps the index inside the list when the
    // group has lost squads since the last double press.
    if (group_index != focused_group_index)
        next_squad_index = 0;
    int squad_index = next_squad_index % squad_count;
    focused_group_index = group_index;
    next_squad_index = squad_index + 1;

    // `list_group_squads` keeps only squads with members, which rules out the empty-list id 600.
    uint16_t entity_id = find_focus_entity_id(squads[squad_index]);
    uint8_t squad_number = read_byte(squads[squad_index], SQUAD_NUMBER);
    center_camera(game_interface, squad_number, entity_id);
    write_log("group %d double press: camera on squad %d of %d", group_index, squad_index + 1,
              squad_count);
}


// `hook_select_group` replaces the game's group selection (0x4b8520). It runs that selection
// first, which keeps the selection as in the base game, and then moves the camera to a squad on a
// double press.
static void THISCALL hook_select_group(void *game_interface, unsigned group_index,
                                       int is_new_selection) {
    original_select_group(game_interface, group_index, is_new_selection);

    // A double press is two presses of the same key within `DOUBLE_PRESS_MILLISECONDS`, and a
    // third quick press counts as another double press. The time is shorter than the 500 ms
    // Windows double-click time that the game's double click uses, which could move the camera
    // on two presses meant as separate selections.
    DWORD now_milliseconds = GetTickCount();
    bool is_same_group = (int)group_index == last_group_index;
    bool is_quick = now_milliseconds - last_press_milliseconds <= DOUBLE_PRESS_MILLISECONDS;
    last_group_index = (int)group_index;
    last_press_milliseconds = now_milliseconds;
    if (is_same_group && is_quick && can_focus_squad())
        focus_group_squad(game_interface, (int)group_index);
}


// `apply_zoom_levels` writes the zoom level tables that `camera_zoom_range` picks into the game
// interface, and with the setting on, keeps the camera height within the close levels.
static void apply_zoom_levels(void *game_interface) {
    // The game levels are written back with the setting off. Otherwise, the close levels would
    // stay in the tables when the setting is turned off.
    bool is_close_range = zoom_config && zoom_config->is_camera_zoom_range_on;
    const float *heights = is_close_range ? CLOSE_ZOOM_HEIGHTS : GAME_ZOOM_HEIGHTS;
    const float *distances = is_close_range ? CLOSE_TRACKING_DISTANCES : GAME_TRACKING_DISTANCES;
    memcpy(get_field_address(game_interface, INTERFACE_ZOOM_HEIGHTS), heights,
           sizeof GAME_ZOOM_HEIGHTS);
    memcpy(get_field_address(game_interface, INTERFACE_TRACKING_DISTANCES), distances,
           sizeof GAME_TRACKING_DISTANCES);
    if (!is_close_range)
        return;

    // The key camera keeps the height that the continuous zoom keys set only between 0 and the
    // largest level, and a mission can start at a height outside the close levels. Without this
    // limit, the camera could stay closer or farther than the close levels.
    void *camera = get_field_address(game_interface, INTERFACE_CAMERA);
    float height = read_float(camera, CAMERA_HEIGHT);
    float lowest_height = heights[0];
    float highest_height = heights[ZOOM_LEVEL_COUNT - 1];
    float limited_height = fminf(fmaxf(height, lowest_height), highest_height);
    if (limited_height != height)
        write_float(camera, CAMERA_HEIGHT, limited_height);
}


// `hook_key_camera` replaces the game's key camera (0x4b0060). It applies the zoom levels of
// `camera_zoom_range`, and swaps the stored wheel direction around the game call, which inverts
// the mouse wheel zoom.
static void THISCALL hook_key_camera(void *game_interface) {
    apply_zoom_levels(game_interface);
    uint8_t *mouse = *(uint8_t **)MOUSE_POINTER_ADDRESS;
    if (!mouse) {
        original_key_camera(game_interface);
        return;
    }
    uint8_t *wheel_direction = &mouse[MOUSE_WHEEL_DIRECTION];
    uint8_t game_direction = *wheel_direction;
    bool is_wheel_step = game_direction == WHEEL_UP || game_direction == WHEEL_DOWN;
    if (is_wheel_step)
        *wheel_direction = WHEEL_UP + WHEEL_DOWN - game_direction;
    original_key_camera(game_interface);
    *wheel_direction = game_direction;
}


// `install_group_focus_hook` hooks the key camera, which inverts the mouse wheel zoom in every
// camera mode and applies the zoom levels that `config` picks, then the group selection, and the
// camera update for the squad follow. The camera update hook is skipped when the group selection
// hook fails.
void install_group_focus_hook(InstallHookFunction install_hook, const ModConfig *config) {
    zoom_config = config;
    original_key_camera = install_hook(KEY_CAMERA_ADDRESS, KEY_CAMERA_STOLEN_BYTES,
                                       (const void *)hook_key_camera);
    if (!original_key_camera)
        write_log("hook of the key camera failed: the mouse wheel keeps the game's zoom direction");
    original_select_group = install_hook(SELECT_GROUP_ADDRESS, SELECT_GROUP_STOLEN_BYTES,
                                         (const void *)hook_select_group);
    if (!original_select_group) {
        write_log("hook of the group selection failed: group keys keep the game behavior");
        return;
    }
    original_camera_update = install_hook(CAMERA_UPDATE_ADDRESS, CAMERA_UPDATE_STOLEN_BYTES,
                                          (const void *)hook_camera_update);
    if (!original_camera_update)
        write_log("hook of the camera update failed: the camera does not follow the squad");
}
