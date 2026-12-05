// This header declares the install functions of the sound features: the loading music on repeat
// (music_loop.c) and the separate AI voice volume (ai_voice_volume.c).

#ifndef SOUND_H
#define SOUND_H

#include "core_api.h"
#include "settings.h"

// `music_loop_install_hook` hooks the end of the loading music, also while `music_loop` is off.
// If the hook fails, the loading music fades out as in the base game.
void music_loop_install_hook(InstallHookFunction install_hook, const ModConfig *config);

// `ai_voice_install_hooks` hooks the announcement queue update, and then adds the AI voice slider
// to the General options page. If the hook fails, the slider is not added, and the announcements
// keep the game's voice volume.
void ai_voice_install_hooks(InstallHookFunction install_hook, const ModConfig *config);

#endif
