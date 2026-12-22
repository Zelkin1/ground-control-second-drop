// This header declares the install functions of the sound features, which the core start
// (core.cpp) calls: the loading music on repeat (music_loop.cpp) and the separate AI voice volume
// (ai_voice_volume.cpp). Each function logs its failures.
#pragma once

#include "core_api.h"
#include "settings.h"

namespace music {

// `music::installHook` hooks the fade-out of the loading music (0x4a4d00) and stores `Config`, so
// that the music repeats while `music_loop` is on. Without the hook, the game fades it out.
void installHook(api::InstallHookFunction installGameHook, const settings::ModConfig_ &Config);

}

namespace voice {

// `voice::installHook` hooks the announcement update (0x4c3070), so that announcements play
// at `ai_voice_volume`; only a working hook adds the AI voice slider to the General options page.
void installHook(api::InstallHookFunction installGameHook, const settings::ModConfig_ &Config);

}
