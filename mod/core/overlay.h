#ifndef OVERLAY_H
#define OVERLAY_H

// The functions of overlay.c draw text over the frame in the bitmap font of the game. The queue
// functions keep the text until the next 2D item draw of the game. That draw shows the text in the
// next frame, on top of the game interface. Text that is not queued again in a frame disappears.

#include "core_api.h"

// `overlay_queue_hud_text` queues `lines` in grey at the top right of the frame, one below the
// other. Several calls in one frame fill the same rows: an empty line keeps the row text that an
// earlier call queued. At most 8 rows are kept, each cut to 159 characters.
void overlay_queue_hud_text(const char *const *lines, int line_count);

// Rectangle in interface pixels, with the fields of a Windows `RECT`.
typedef struct {
    int left;
    int top;
    int right;
    int bottom;
} InterfaceBox;

// `overlay_queue_badge_text` queues `text` in white with a black outline in the bottom right
// corner of `box`. A later call in the same frame replaces it. The text is cut to 15 characters.
void overlay_queue_badge_text(const char *text, const InterfaceBox *box);
// `overlay_clear_text` drops the queued HUD text and badge.
void overlay_clear_text(void);
// `overlay_install_hook` hooks the 2D item draw of the game, and the hooked draw then draws the
// queued text. Without the hook, no queued text is shown.
void overlay_install_hook(InstallHookFunction install_hook);
// `overlay_count_frame` counts one frame and returns the frame rate, updated every half second.
int overlay_count_frame(void);

#endif
