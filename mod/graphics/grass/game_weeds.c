// Game weeds: while the `grass_hide_game_weeds` setting is on, the map load leaves out the weed
// props. Weed props are the grass models that the mission prop lists place on the ground.
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "mod.h"
#include "graphics.h"
#include "gc_application.h"
#include "gc_drawing.h"

// `CL_Session::CreateProps` (0x4a1b30) creates each prop of the `<mission>.PRP` list with
// `CL_Session::CreateProp` (0x4a4280, thiscall: session, name, position, angle; `ret 0xc`), and
// stops the map load at a NULL result. A call from that loop returns at
// `CREATE_PROPS_RETURN_ADDRESS`; the wreck props of dead entities come from other callers.
// The weed props of the base missions are `D_weeds_01` to `D_weeds_03`, `W_weeds_01`, and
// `W_weeds_02`, without collision: about 30600 of the 50600 props. The name match ignores case,
// and `WEED_NAME_PART` is lowercase for it.
#define WEED_NAME_PART "_weeds_"
// Result of a left-out prop: any value but NULL. A NULL result would stop the map load.
// TODO: confirm that `CL_Session::CreateProps` does not use the result otherwise.
#define SKIPPED_PROP_RESULT ((void *)1)

typedef void *(THISCALL *CreatePropFunction)(void *session, const GameString *name,
                                             const float *position, float angle);

static const ModConfig *weed_config;
static CreatePropFunction original_create_prop;
static int hidden_weed_count;        // weed props left out since the last map load


// `contains_text_ignoring_case` tells whether `text` contains `part`, ignoring the case of
// `text`. `part` must be lowercase.
static bool contains_text_ignoring_case(const char *text, const char *part) {
    size_t part_length = strlen(part);
    for (; *text; text++) {
        size_t matched_length = 0;
        while (matched_length < part_length && text[matched_length] &&
               tolower((unsigned char)text[matched_length]) == part[matched_length])
            matched_length++;
        if (matched_length == part_length)
            return true;
    }
    return false;
}


// `is_weed_name` tells whether the prop name `name` contains `WEED_NAME_PART`, in any case. A
// NULL name or text is no weed name.
static bool is_weed_name(const GameString *name) {
    return name && name->text && contains_text_ignoring_case(name->text, WEED_NAME_PART);
}


// `hook_create_prop` creates the prop `name` at `position` as the game does, except a weed prop
// of the mission prop list while the `grass_hide_game_weeds` setting is on: that one is counted
// and left out.
static void *THISCALL hook_create_prop(void *session, const GameString *name,
                                       const float *position, float angle) {
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    bool is_map_prop = caller == CREATE_PROPS_RETURN_ADDRESS;
    bool is_hiding = weed_config && weed_config->is_game_weeds_hidden;
    if (is_map_prop && is_hiding && is_weed_name(name)) {
        hidden_weed_count++;
        return SKIPPED_PROP_RESULT;
    }
    return original_create_prop(session, name, position, angle);
}


// `grass_note_game_weeds_map_loaded` logs the weed props left out since its last call, and resets
// the count.
void grass_note_game_weeds_map_loaded(void) {
    if (hidden_weed_count > 0)
        mod_write_log("grass: game weeds: %d weed props of the last map not created",
                      hidden_weed_count);
    hidden_weed_count = 0;
}


// `grass_install_game_weed_hook` hooks the prop creation, and keeps `config` for the
// `grass_hide_game_weeds` setting.
void grass_install_game_weed_hook(InstallHookFunction install_hook, const ModConfig *config) {
    weed_config = config;
    original_create_prop = install_hook(CREATE_PROP_ADDRESS, CREATE_PROP_STOLEN_BYTES,
                                        (const void *)hook_create_prop);
    if (!original_create_prop)
        mod_write_log("grass: hook of the prop creation failed: the game weeds stay");
}
