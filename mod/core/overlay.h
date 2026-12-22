// This header exposes overlay.cpp to the rest of the mod: functions that draw text over the frame
// in the bitmap font of the game, and one that measures the frame rate. The queue functions store
// the text until the next 2D item draw of the game, which shows it in the next frame, on top of
// the game interface. Text that is not queued again in a frame disappears.
#pragma once

#include <span>

#include "core_api.h"

namespace overlay {

// `overlay::queueHudText` queues `lines` in gray at the top right, one per row, up to 8 rows of
// 159 characters. A later call in the same frame does not replace a row text with an empty line.
void queueHudText(std::span<const char *const> lines);

// Rectangle in interface pixels; not a Windows `RECT`, so that this header needs no windows.h.
struct InterfaceBox_ {
    int left;
    int top;
    int right;
    int bottom;
};

// `overlay::queueBadgeText` queues `text` in white with a black outline in the bottom right
// corner of `Box`. A later call in the same frame replaces it. The text is cut to 15 characters.
void queueBadgeText(const char *text, const InterfaceBox_ &Box);

// `overlay::installHook` hooks the 2D item draw of the game (0x434630), so that it also draws the
// queued text. A failed hook is logged, and no queued text is shown.
void installHook(api::InstallHookFunction installGameHook);

// `overlay::startFrame`, called once per frame before the text is queued, drops the text that the
// game did not draw, counts the frame, and returns the frame rate, updated every half second.
int startFrame();

}
