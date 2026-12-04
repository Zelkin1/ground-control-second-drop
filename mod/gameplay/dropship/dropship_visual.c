// Client side of the dropship call: the dropship visual of a called dropship lands and stays
// on the ground instead of taking off again. A hook on the visual update holds the visual
// time and model poses after touchdown, stops the dust effects, fades out the engine sound,
// and removes the visual once the dropship is destroyed. A second hook hides the building model
// of each landed dropship, the entity that gives a called dropship its hit points (see
// `dropship.h`). A third hook keeps a destroyed landed dropship from leaving a wreck. The landed
// dropship is a `building_cc_dropship` entity for every faction, as no Order or Phoenix version
// exists; without the hook, every destroyed called dropship would leave the Crayven dropship
// wreck.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>
#include <dsound.h>

#include "mod.h"
#include "game_entity.h"
#include "dropship.h"

// Game update of a dropship visual (client special object), and its fields.
#define DROPSHIP_VISUAL_UPDATE_ADDRESS 0x4da510
#define DROPSHIP_VISUAL_UPDATE_STOLEN_BYTES 6
#define DROPSHIP_VISUAL_TIME 0x24                   // seconds since the visual started
#define DROPSHIP_VISUAL_MODEL 0x10
#define DROPSHIP_VISUAL_SHADOW_MODEL 0x14

// At touchdown, the game update starts the ground animation (WALK), which first lowers the
// ship onto its landing pads and ends in the air. `LANDING_POSE_SECONDS`, estimated in game,
// is the time into it where the ship stands on its pads; the visual time is held there.
#define LANDING_POSE_SECONDS 2.0f
#define GROUND_HOLD_SECONDS (GROUND_PHASE_START_SECONDS + LANDING_POSE_SECONDS)
#define GROUND_PHASE_START_SECONDS 6.5f

// Model fields: animation time, and parts (models with their own animations).
#define MODEL_ANIMATION_TIME 8
#define MODEL_PART_COUNT 0x28
#define MODEL_PARTS 0x30

// Linked list of particle effects of a model. `NO_ANIMATION` is an index that no animation
// has: a node with it emits no more, and what it emitted before plays to its end.
#define MODEL_EFFECTS 0x18
#define EFFECT_NODE_ANIMATION 0x14
#define EFFECT_NODE_NEXT 0x24
#define NO_ANIMATION (-1)

// Engine sound: the visual holds a sound emitter whose vtable slot `EMITTER_SOUND_SLOT`
// returns the sound number. `NO_SOUND_FUNCTION_ADDRESS` is the tail of a game function that
// returns -1; with it in that slot, the sound manager leaves the emitter alone.
#define DROPSHIP_VISUAL_EMITTER 0xc
#define EMITTER_VTABLE_ADDRESS 0x6128ec
#define EMITTER_VTABLE_SLOTS 6
#define EMITTER_SOUND_SLOT 5
#define NO_SOUND_FUNCTION_ADDRESS 0x53f4c0
#define EMITTER_STOP_ADDRESS 0x53d790

// Game sound manager: sounds by number, each with an array of channels of `CHANNEL_SIZE`
// bytes. A channel holds the DirectSound buffer that plays and the emitter it plays for.
#define SOUND_MANAGER_POINTER_ADDRESS 0xc09724
#define SOUND_MANAGER_DEVICE 0
#define SOUND_MANAGER_SOUNDS 4
#define SOUND_MANAGER_SOUND_COUNT 8                 // 16-bit
#define SOUND_CHANNELS 0xc
#define SOUND_CHANNEL_COUNT 0x10                    // 8-bit
#define CHANNEL_SIZE 0x18
#define CHANNEL_BUFFER 0
#define CHANNEL_EMITTER 0x14
#define ENGINE_SOUND 0x47                           // sound number of the dropship engine

// The engine fade starts `ENGINE_FADE_DELAY_SECONDS` after touchdown on the game clock.
#define ENGINE_FADE_DELAY_SECONDS 2.0f
#define ENGINE_FADE_SECONDS 5.0f
#define VOLUME_PER_DECADE 2000.0f                   // DirectSound volume is in 1/100 dB
#define MAX_FADING_DROPSHIPS 32

#define DROPSHIP_VISUAL_STATE 0x4c                  // 0 while the visual descends

// Game function that creates the model of a client entity, and client entity fields.
#define CLIENT_MODEL_CREATE_ADDRESS 0x4bb730
#define CLIENT_MODEL_CREATE_STOLEN_BYTES 6
#define CLIENT_ENTITY_TYPE 4
#define CLIENT_ENTITY_MODEL 0xc
#define CLIENT_ENTITY_SHOWN_POSITION 0x44           // x, height, y

// Model class vtable. The draw passes reach a model only through `MODEL_DRAW_SLOT`, and
// ignore its result; `NO_DRAW_FUNCTION_ADDRESS` is a game function that only returns.
#define MODEL_VTABLE_ADDRESS 0x611744
#define MODEL_VTABLE_SLOTS 12
#define MODEL_DRAW_SLOT 1
#define NO_DRAW_FUNCTION_ADDRESS 0x50bb10

// Death of a client entity, `CL_Session::EntityDeath` (0x4a3ea0; thiscall: client session,
// client entity, position (x, height, y); `ret 8`), which starts with `push -1; push 0x5f7270`.
// It picks a wreck model name at random from a list in the entity type, skips "none", and
// creates the wreck prop with it. `TYPE_WRECK_LIST_COUNT` is the list's name count; with a count
// of 0, the death creates no wreck. See docs/game/dropships.md, section "Wrecks".
#define CLIENT_ENTITY_DEATH_ADDRESS 0x4a3ea0
#define CLIENT_ENTITY_DEATH_STOLEN_BYTES 7
#define TYPE_WRECK_LIST_COUNT 0x24

typedef void(THISCALL *EmitterStopFunction)(void *emitter);
typedef bool(THISCALL *ClientModelCreateFunction)(void *entity);
typedef void(THISCALL *ClientEntityDeathFunction)(void *session, void *entity,
                                                  const float *position);

// Touchdown time of a dropship visual whose engine sound is fading, on the game clock. The
// visual time cannot time the fade, as it stops at the hold.
typedef struct {
    const void *visual;                             // NULL for a free entry
    double touchdown_clock;
} EngineFade;

static EngineFade engine_fades[MAX_FADING_DROPSHIPS];
static SpecialObjectUpdateFunction original_dropship_visual_update;
static ClientModelCreateFunction original_client_model_create;
static ClientEntityDeathFunction original_client_entity_death;


// `hold_model_animation` keeps a model and all its parts at the landing pose: animation times
// past `LANDING_POSE_SECONDS` are set back to it. Otherwise, the ground animation would go
// on to its last pose, which is in the air.
static void hold_model_animation(void *model) {
    float hold_seconds = GROUND_HOLD_SECONDS - GROUND_PHASE_START_SECONDS;
    if (read_float(model, MODEL_ANIMATION_TIME) > hold_seconds)
        write_float(model, MODEL_ANIMATION_TIME, hold_seconds);
    int part_count = read_int(model, MODEL_PART_COUNT);
    void *const *parts = read_pointer(model, MODEL_PARTS);
    for (int part_index = 0; part_index < part_count; part_index++)
        hold_model_animation(parts[part_index]);
}


// `detach_model_effects` detaches every particle effect of a model and its parts from its
// animation. While the animation time is held, an effect could otherwise emit in every frame.
static void detach_model_effects(void *model) {
    void *node = read_pointer(model, MODEL_EFFECTS);
    while (node) {
        write_int(node, EFFECT_NODE_ANIMATION, NO_ANIMATION);
        node = read_pointer(node, EFFECT_NODE_NEXT);
    }
    int part_count = read_int(model, MODEL_PART_COUNT);
    void *const *parts = read_pointer(model, MODEL_PARTS);
    for (int part_index = 0; part_index < part_count; part_index++)
        detach_model_effects(parts[part_index]);
}


// `find_engine_channel` returns the sound channel that plays the engine sound for an emitter,
// or NULL when there is none, or when the sound manager has no device.
static void *find_engine_channel(const void *emitter) {
    const void *manager = read_pointer((const void *)SOUND_MANAGER_POINTER_ADDRESS, 0);
    if (!manager || !read_pointer(manager, SOUND_MANAGER_DEVICE))
        return NULL;
    if (read_u16(manager, SOUND_MANAGER_SOUND_COUNT) <= ENGINE_SOUND)
        return NULL;
    void *const *sounds = read_pointer(manager, SOUND_MANAGER_SOUNDS);
    const void *sound = sounds[ENGINE_SOUND];
    if (!sound)
        return NULL;
    uint8_t *channels = read_pointer(sound, SOUND_CHANNELS);
    int channel_count = read_byte(sound, SOUND_CHANNEL_COUNT);
    for (int channel_index = 0; channel_index < channel_count; channel_index++) {
        void *channel = &channels[channel_index * CHANNEL_SIZE];
        if (read_pointer(channel, CHANNEL_EMITTER) == emitter)
            return channel;
    }
    return NULL;
}


// `copy_vtable_with_slot` copies a game vtable into the game heap and replaces one slot.
// The copy is never freed. It lives in the game heap and its slots point into the game, so it
// stays valid when this module is reloaded.
static void **copy_vtable_with_slot(uintptr_t vtable_address, int slot_count, int slot_index,
                                    uintptr_t function_address) {
    unsigned byte_count = (unsigned)slot_count * sizeof(void *);
    void **vtable = ((GameNewFunction)GAME_NEW_ADDRESS)(byte_count);
    memcpy(vtable, (const void *)vtable_address, byte_count);
    vtable[slot_index] = (void *)function_address;
    return vtable;
}


// `get_silent_emitter_vtable` returns the emitter vtable that plays no sound, made at the
// first call.
static void *get_silent_emitter_vtable(void) {
    static void **vtable;
    if (!vtable) {
        vtable = copy_vtable_with_slot(EMITTER_VTABLE_ADDRESS, EMITTER_VTABLE_SLOTS,
                                       EMITTER_SOUND_SLOT, NO_SOUND_FUNCTION_ADDRESS);
    }
    return vtable;
}


// `get_engine_fade` returns the fade entry of a visual, and sets its touchdown time at
// touchdown. A visual without an entry takes the last free entry, or the first entry when
// all are in use.
static EngineFade *get_engine_fade(const void *visual, float visual_seconds, bool is_touchdown) {
    EngineFade *free_fade = &engine_fades[0];
    for (int fade_index = 0; fade_index < MAX_FADING_DROPSHIPS; fade_index++) {
        EngineFade *fade = &engine_fades[fade_index];
        if (fade->visual == visual) {
            if (!is_touchdown)
                return fade;
            free_fade = fade;
            break;
        }
        if (!fade->visual)
            free_fade = fade;
    }

    // The touchdown time follows from the visual time. This also covers a visual found after
    // touchdown without an entry, such as after a reload of this module.
    free_fade->visual = visual;
    free_fade->touchdown_clock = get_game_clock() - (visual_seconds - GROUND_PHASE_START_SECONDS);
    return free_fade;
}


// `forget_engine_fade` frees the fade entry of a visual that is removed. Otherwise, the entry
// would stay in use, and a later visual at the same address could get its touchdown time.
static void forget_engine_fade(const void *visual) {
    for (int fade_index = 0; fade_index < MAX_FADING_DROPSHIPS; fade_index++) {
        if (engine_fades[fade_index].visual == visual)
            engine_fades[fade_index].visual = NULL;
    }
}


// `fade_engine_sound` lowers the engine sound of a landed dropship visual over
// `ENGINE_FADE_SECONDS`, then stops it for good. The amplitude falls linearly from the channel
// volume that the game sets in each frame (TODO: confirm; otherwise, the changes would add up).
static void fade_engine_sound(void *visual, float visual_seconds, bool is_touchdown) {
    // An emitter with another vtable is already silent, or of a class this fade does not know.
    void *emitter = get_field_address(visual, DROPSHIP_VISUAL_EMITTER);
    if (read_pointer(emitter, 0) != (const void *)EMITTER_VTABLE_ADDRESS)
        return;
    EngineFade *fade = get_engine_fade(visual, visual_seconds, is_touchdown);
    double fade_elapsed_seconds =
        get_game_clock() - fade->touchdown_clock - ENGINE_FADE_DELAY_SECONDS;
    float progress = (float)fade_elapsed_seconds / ENGINE_FADE_SECONDS;
    if (progress <= 0)
        return;

    // At the fade end, the emitter is stopped and gets the silent vtable, which makes the
    // sound manager leave it alone from then on.
    if (progress >= 1) {
        ((EmitterStopFunction)EMITTER_STOP_ADDRESS)(emitter);
        write_pointer(emitter, 0, get_silent_emitter_vtable());
        fade->visual = NULL;
        return;
    }

    // Amplitude factor `1 - progress` = 20 * log10(1 - progress) dB, in 1/100 dB.
    void *channel = find_engine_channel(emitter);
    if (!channel)
        return;
    IDirectSoundBuffer *buffer = read_pointer(channel, CHANNEL_BUFFER);
    LONG volume;
    if (FAILED(buffer->lpVtbl->GetVolume(buffer, &volume)))
        return;
    LONG attenuation = (LONG)(VOLUME_PER_DECADE * log10f(1 - progress));
    LONG faded_volume = volume + attenuation;
    buffer->lpVtbl->SetVolume(buffer, faded_volume < DSBVOLUME_MIN ? DSBVOLUME_MIN : faded_volume);
}


// `note_moving_visual` notes the ship and shadow models of a kept dropship visual, and returns
// `is_kept`. The fog of war draws the noted models at full light on any ground, while the ship
// lands, stands, or takes off. A called dropship held on the ground follows the fog instead.
static bool note_moving_visual(void *visual, bool is_kept) {
    if (!is_kept)
        return false;
    void *model = read_pointer(visual, DROPSHIP_VISUAL_MODEL);
    void *shadow_model = read_pointer(visual, DROPSHIP_VISUAL_SHADOW_MODEL);
    note_moving_dropship_models(model, shadow_model);
    return true;
}


// `hook_dropship_visual_update` runs the game update of a dropship visual and, for a called
// dropship on the ground, holds it there. It returns whether the game keeps the visual.
// The server timer of the called dropship carries the touchdown and removal marks.
static bool THISCALL hook_dropship_visual_update(void *visual) {
    bool was_descending = read_byte(visual, DROPSHIP_VISUAL_STATE) == 0;
    bool is_kept = original_dropship_visual_update(visual);
    float visual_seconds = read_float(visual, DROPSHIP_VISUAL_TIME);
    if (visual_seconds < GROUND_PHASE_START_SECONDS)
        return note_moving_visual(visual, is_kept);
    void *dropship = find_called_server_dropship(read_u16(visual, SPECIAL_OBJECT_ID));
    if (!dropship)
        return note_moving_visual(visual, is_kept);

    // Dropship destroyed: the server object is marked for removal, and the visual is removed
    // with it.
    if (read_float(dropship, SERVER_DROPSHIP_TIMER) == DESTROYED_MARK) {
        write_float(dropship, SERVER_DROPSHIP_TIMER, REMOVED_MARK);
        forget_engine_fade(visual);
        return false;
    }

    // Touchdown time: the last update that starts with the visual still descending.
    fade_engine_sound(visual, visual_seconds, was_descending);
    if (visual_seconds <= GROUND_HOLD_SECONDS)
        return note_moving_visual(visual, is_kept);

    // Hold: the touchdown mark makes the server hook create the landed dropship; the negative
    // marks that come after it are kept. The visual time, model poses, and effects stay held.
    if (read_float(dropship, SERVER_DROPSHIP_TIMER) > TOUCHDOWN_MARK)
        write_float(dropship, SERVER_DROPSHIP_TIMER, TOUCHDOWN_MARK);
    write_float(visual, DROPSHIP_VISUAL_TIME, GROUND_HOLD_SECONDS);
    void *model = read_pointer(visual, DROPSHIP_VISUAL_MODEL);
    void *shadow_model = read_pointer(visual, DROPSHIP_VISUAL_SHADOW_MODEL);
    hold_model_animation(model);
    hold_model_animation(shadow_model);
    detach_model_effects(model);
    detach_model_effects(shadow_model);
    return is_kept;
}


// `get_no_draw_model_vtable` returns the model vtable that draws nothing, made at the first
// call.
static void *get_no_draw_model_vtable(void) {
    static void **vtable;
    if (!vtable) {
        vtable = copy_vtable_with_slot(MODEL_VTABLE_ADDRESS, MODEL_VTABLE_SLOTS, MODEL_DRAW_SLOT,
                                       NO_DRAW_FUNCTION_ADDRESS);
    }
    return vtable;
}


// `hook_client_model_create` runs the game model creation of a client entity and hides the
// building model of each landed dropship. The landed dropship, of the ship's size, takes the
// hits and shows the health bar, while the dropship visual shows the ship.
static bool THISCALL hook_client_model_create(void *entity) {
    bool has_model = original_client_model_create(entity);
    if (!has_model)
        return false;
    const void *type = read_pointer(entity, CLIENT_ENTITY_TYPE);
    const float *position = get_field_address(entity, CLIENT_ENTITY_SHOWN_POSITION);
    if (!is_landed_dropship(type, position))
        return true;

    // Only models of the known class get the vtable copy; a copy of the wrong vtable would
    // call wrong functions.
    void *model = read_pointer(entity, CLIENT_ENTITY_MODEL);
    if (read_pointer(model, 0) != (const void *)MODEL_VTABLE_ADDRESS) {
        write_log("dropship call: building model of an unknown class, left as it is");
        return true;
    }

    // The visibility byte stays set: the mouse pick reads it, so a model hidden through that
    // byte would make the called dropship impossible to pick.
    write_pointer(model, 0, get_no_draw_model_vtable());
    write_log("dropship call: building model under the dropship at (%.1f, %.1f) hidden",
              position[0], position[2]);
    return true;
}


// `hook_client_entity_death` runs the game death of a client entity, and keeps a landed
// dropship from leaving a wreck by hiding the wreck names of its type during the call.
static void THISCALL hook_client_entity_death(void *session, void *entity,
                                              const float *position) {
    void *type = read_pointer(entity, CLIENT_ENTITY_TYPE);
    const float *shown_position = get_field_address(entity, CLIENT_ENTITY_SHOWN_POSITION);
    if (!is_landed_dropship(type, shown_position)) {
        original_client_entity_death(session, entity, position);
        return;
    }

    // Every landed dropship shares this entity type, and the wreck count is 0 only during this
    // call. With no name to pick, the game death creates no wreck, and writes "Entity '%s' (%s)
    // didn't have a wreck model" to the game log.
    int wreck_count = read_int(type, TYPE_WRECK_LIST_COUNT);
    write_int(type, TYPE_WRECK_LIST_COUNT, 0);
    original_client_entity_death(session, entity, position);
    write_int(type, TYPE_WRECK_LIST_COUNT, wreck_count);
    write_log("dropship call: dropship at (%.1f, %.1f) leaves no wreck", shown_position[0],
              shown_position[2]);
}


bool install_dropship_wreck_hook(InstallHookFunction install_hook) {
    original_client_entity_death = install_hook(CLIENT_ENTITY_DEATH_ADDRESS,
                                                CLIENT_ENTITY_DEATH_STOLEN_BYTES,
                                                (const void *)hook_client_entity_death);
    return original_client_entity_death != NULL;
}


// `install_dropship_visual_hook` hooks the game update of dropship visuals and returns
// whether the hook is in place.
bool install_dropship_visual_hook(InstallHookFunction install_hook) {
    original_dropship_visual_update = install_hook(DROPSHIP_VISUAL_UPDATE_ADDRESS,
                                                   DROPSHIP_VISUAL_UPDATE_STOLEN_BYTES,
                                                   (const void *)hook_dropship_visual_update);
    return original_dropship_visual_update != NULL;
}


// `install_building_model_hook` hooks the game model creation of client entities and returns
// whether the hook is in place.
bool install_building_model_hook(InstallHookFunction install_hook) {
    original_client_model_create = install_hook(CLIENT_MODEL_CREATE_ADDRESS,
                                                CLIENT_MODEL_CREATE_STOLEN_BYTES,
                                                (const void *)hook_client_model_create);
    return original_client_model_create != NULL;
}
