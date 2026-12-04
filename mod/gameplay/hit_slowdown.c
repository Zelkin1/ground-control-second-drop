// Hit slowdown setting (`disablehitslow`): units that take damage keep their speed. For each
// projectile that ends within a 4 m box around a unit, the game adds 1 s, up to 4 s, to the
// unit's slow timer. While the timer runs, the game speed effects function lowers the top speed
// (x0.5 Crayven, x0.9 Order, x0.75 Phoenix); a hook hides the timer.

#include "mod.h"
#include "game_entity.h"

// Game function that applies the speed effects of an entity, once per entity update.
#define SPEED_EFFECTS_ADDRESS 0x4fb940
#define SPEED_EFFECTS_STOLEN_BYTES 6
#define ENTITY_SLOW_SECONDS 0x84                    // slow timer, counted down by the game
#define GAME_FRAME_SECONDS_ADDRESS 0x82f5cc         // duration of the current game frame
#define RUN_OUT_SLOW_SECONDS -1.0f                  // timer value that applies no slowdown

typedef void(THISCALL *SpeedEffectsFunction)(void *entity);

static SpeedEffectsFunction original_speed_effects;
// The hook reads `disablehitslow` from the mod config at each call.
static const ModConfig *slowdown_config;


// `hook_speed_effects` runs the game speed effects with the slow timer run out while
// `disablehitslow` is on, which leaves out the slowdown. The timer then gets the value that the
// game countdown would have left.
static void THISCALL hook_speed_effects(void *entity) {
    if (!slowdown_config->is_hit_slowdown_disabled) {
        original_speed_effects(entity);
        return;
    }
    float slow_seconds = read_float(entity, ENTITY_SLOW_SECONDS);
    write_float(entity, ENTITY_SLOW_SECONDS, RUN_OUT_SLOW_SECONDS);
    original_speed_effects(entity);

    // Any other reader of the timer still sees it count down (TODO: confirm which game code
    // reads it).
    float frame_seconds = *(const float *)GAME_FRAME_SECONDS_ADDRESS;
    float remaining_seconds = slow_seconds - frame_seconds;
    write_float(entity, ENTITY_SLOW_SECONDS, remaining_seconds < 0 ? 0 : remaining_seconds);
}


// `install_hit_slowdown_hook` hooks the game speed effects, also while `disablehitslow` is off. A
// change in the options then needs no game restart.
void install_hit_slowdown_hook(InstallHookFunction install_hook, const ModConfig *config) {
    slowdown_config = config;
    original_speed_effects = install_hook(SPEED_EFFECTS_ADDRESS, SPEED_EFFECTS_STOLEN_BYTES,
                                          (const void *)hook_speed_effects);
    if (!original_speed_effects)
        write_log("hook of the speed effects failed: hit units still slow down");
}
