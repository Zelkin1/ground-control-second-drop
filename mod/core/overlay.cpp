// overlay.cpp draws mod text over the game picture, and measures the frame rate. The text is drawn
// with the bitmap font of the game, as 2D items that the game draws at the end of the frame. GDI
// text on the render buffer would cost about 1 ms for each pair of `GetDC` and `ReleaseDC` calls.

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

#include "mod.h"
#include "overlay.h"
#include "game_object.h"
#include "gc_drawing.h"
#include "gc_screen.h"
#include "gc_sessions.h"
#include "gc_interface.h"
#include "timer.h"

using namespace std;

namespace {

constexpr int maxHudRows = 8;
constexpr int hudRowBytes = 160;                  // bytes per HUD row, with the final null
constexpr int badgeTextBytes = 16;                // badge text bytes, with the final null
constexpr int hudMarginPixels = 4;                // gap to the top and right frame edges
constexpr double hudWidthFraction = 0.6;          // widest HUD row, as a fraction of frame width
constexpr double frameRateWindowSec = 0.5;        // shortest window in which frames are counted
constexpr double badgeMarginFraction =
    0.06;                                      // badge text inset, as a fraction of box height
constexpr const char *ellipsis = "...";        // end of HUD rows too wide for the text area

// Text color, as the red, green, and blue factors of a 2D image, from 0 to 1.
struct TextColor_ {
    float red;
    float green;
    float blue;
};

constexpr TextColor_ hudColor = {
    .red = 150 / 255.0f,
    .green = 150 / 255.0f,
    .blue = 150 / 255.0f,
};

constexpr TextColor_ badgeColor = {
    .red = 1,
    .green = 1,
    .blue = 1,
};

constexpr TextColor_ outlineColor = {
    .red = 0,
    .green = 0,
    .blue = 0,
};

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::Draw2dItemsFunction draw2dItems = nullptr;
};

// Queued text of the overlay, and the window in which frames are counted.
struct Overlay_ {
    // Text queued for the next 2D item draw: `rowCount` rows, and the badge while queued.
    int rowCount = 0;
    bool isBadgeQueued = false;
    char badgeText[badgeTextBytes] = {};
    char rows[maxHudRows][hudRowBytes] = {};
    // Frame counting window: start time (0 before the first frame), frames, and the latest rate.
    double windowStartSec = 0;
    int windowFrameCount = 0;
    int frameRate = 0;
};

constinit Originals_ Orig;
constinit Overlay_ Overlay;
constinit overlay::InterfaceBox_ BadgeBox = {};        // box of the queued badge


// `findTextFont` returns the font of the in-game interface during a mission, and the menu font
// otherwise. It returns `nullptr` while neither exists. The game owns both fonts.
void *findTextFont() {
    const void *gameInterface = gc::findIngameInterface();
    if (gameInterface) {
        void *interfaceFont = gc::readPointer(gameInterface, gc::interfaceFont);
        return interfaceFont;
    }
    // A font from the menu font cache is loaded only once, not again at each core load.
    void *manager = gc::readMenuManager();
    if (!manager)
        return nullptr;
    void *menuFont = gc::findMenuFont(manager, gc::getMenuFontName());
    return menuFont;
}


// `fitTextWidth` returns a copy of `text`. When the text is wider than `maxWidth`, it drops the
// last characters one at a time, and ends the shorter text with an ellipsis, until it fits.
array<char, hudRowBytes> fitTextWidth(void *font, const char *text, int maxWidth) {
    array<char, hudRowBytes> shownText;
    snprintf(shownText.data(), shownText.size(), "%s", text);

    // A cut text leaves room for the whole ellipsis, which `snprintf` would cut too.
    int maxCutLength = hudRowBytes - 1 - static_cast<int>(strlen(ellipsis));
    int length = static_cast<int>(strlen(shownText.data()));
    while (length > 0 && gc::getTextWidth(font, shownText.data()) > maxWidth) {
        length = min(length - 1, maxCutLength);
        snprintf(shownText.data(), shownText.size(), "%.*s%s", length, text, ellipsis);
    }
    return shownText;
}


// `setImageColor` sets the color factors of a 2D image.
void setImageColor(void *image, const TextColor_ &Color) {
    gc::writeFloat(image, gc::imageRed, Color.red);
    gc::writeFloat(image, gc::imageGreen, Color.green);
    gc::writeFloat(image, gc::imageBlue, Color.blue);
}


// `queueText` queues `text` in `font`, one 2D image item per glyph from the top left corner (`x`,
// `y`), as the game text draw (0x431550) does, but in the last layer, above the game interface.
void queueText(void *font, const char *text, int x, int y, const TextColor_ &Color) {
    // The image queue copies the color factors of the image into each item as it queues the item.
    void *image = gc::readPointer(font, gc::fontImage);

    TextColor_ GameColor = {
        .red = gc::readFloat(image, gc::imageRed),
        .green = gc::readFloat(image, gc::imageGreen),
        .blue = gc::readFloat(image, gc::imageBlue),
    };

    setImageColor(image, Color);

    int spacing = gc::readByte(font, gc::fontLetterSpacing);
    for (char letter : string_view(text)) {
        int code = static_cast<uint8_t>(letter);
        if (code == ' ') {
            x += gc::readByte(font, gc::fontSpaceWidth) + spacing;
            continue;
        }
        // A glyph index of -1 marks a character code without a glyph.
        if (gc::readI16(font, gc::fontGlyphIndexes + gc::glyphIndexBytes * code) < 0)
            continue;

        // Two font tables hold the size of each glyph, and its top left corner in the font image.
        int sizeOffset = gc::fontGlyphSizes + gc::glyphPairBytes * code;
        int cornerOffset = gc::fontSourceCorners + gc::glyphPairBytes * code;
        int width = gc::readInt(font, sizeOffset);
        int height = gc::readInt(font, sizeOffset + gc::pairSecondInt);
        int sourceX = gc::readInt(font, cornerOffset);
        int sourceY = gc::readInt(font, cornerOffset + gc::pairSecondInt);

        gc::queueImage(image, x, y, width, height, sourceX, sourceY, gc::opaqueAlpha,
                       gc::lastLayer);
        x += width + spacing;
    }
    // The game texts in this font are drawn with the same image, in the game color.
    setImageColor(image, GameColor);
}


// `queueHudRows` queues the HUD rows in gray, right-aligned in the top right corner of the frame,
// one below the other. Rows too wide for the text area end with an ellipsis.
//
//   frame, as seen on screen:
//   +-----------------------------------------------+
//   |                   [            first row text]|   <- `hudMarginPixels` below the top
//   |                   [           second row text]|      and left of the right edge
//   |                   |<---- 0.6 frame width ---->|
//   |                                               |
//
void queueHudRows(void *renderer, void *font, int glyphHeight, const Overlay_ &Overlay) {
    int layoutWidth = gc::readInt(renderer, gc::rendererWidth);
    int maxWidth = static_cast<int>(hudWidthFraction * layoutWidth);
    int y = hudMarginPixels;
    for (int i = 0; i < Overlay.rowCount; i++) {
        array<char, hudRowBytes> shownText = fitTextWidth(font, Overlay.rows[i], maxWidth);
        int x = layoutWidth - hudMarginPixels - gc::getTextWidth(font, shownText.data());
        queueText(font, shownText.data(), x, y, hudColor);
        y += glyphHeight;
    }
}


// `queueBadge` queues `text` in the bottom right corner of `Box`, inset by a margin in proportion
// to the box height, in white letters with a black outline.
void queueBadge(void *font, int glyphHeight, const char *text, const overlay::InterfaceBox_ &Box) {
    int height = Box.bottom - Box.top;
    int margin = lround(badgeMarginFraction * height);
    int x = Box.right - margin - gc::getTextWidth(font, text);
    int y = Box.bottom - margin - glyphHeight;

    // Shifted black copies queued before the white text are drawn below it, as its outline.
    const int offsets[][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    for (const int (&offset)[2] : offsets) {
        queueText(font, text, x + offset[0], y + offset[1], outlineColor);
    }
    queueText(font, text, x, y, badgeColor);
}


// `hookDraw2dItems` adds the queued mod text to the 2D item lists before the game draw empties
// them, and clears the queue. Text queued after the current draw is shown in the next frame.
void __thiscall hookDraw2dItems(void *renderer) {
    void *font = findTextFont();
    if (font) {
        int glyphHeight = gc::readInt(font, gc::fontGlyphHeight);
        queueHudRows(renderer, font, glyphHeight, Overlay);
        if (Overlay.isBadgeQueued)
            queueBadge(font, glyphHeight, Overlay.badgeText, BadgeBox);
    }
    Overlay.rowCount = 0;
    Overlay.isBadgeQueued = false;
    Orig.draw2dItems(renderer);
}

}        // --------------------- END namespace ---------------------


// `overlay::startFrame` drops the queued text, counts one shown frame, and returns the frame rate
// over the most recent complete window of `frameRateWindowSec` or more; 0 before the first one.
int overlay::startFrame() {
    // The hooked 2D item draw clears the queue too, but may not have run since the previous call.
    Overlay.rowCount = 0;
    Overlay.isBadgeQueued = false;

    double nowSec = timer::readClockSec();
    if (Overlay.windowStartSec == 0)
        Overlay.windowStartSec = nowSec;
    Overlay.windowFrameCount++;

    double elapsedSec = nowSec - Overlay.windowStartSec;
    if (elapsedSec >= frameRateWindowSec) {
        Overlay.frameRate = lround(Overlay.windowFrameCount / elapsedSec);
        Overlay.windowFrameCount = 0;
        Overlay.windowStartSec = nowSec;
    }
    return Overlay.frameRate;
}


// `overlay::queueHudText` copies the lines that are not empty into the HUD rows. It first empties
// a row not queued since the most recent clear, so that it shows no text of an older frame.
void overlay::queueHudText(span<const char *const> lines) {
    int count = ssize(lines);
    for (int i = 0; i < count && i < maxHudRows; i++) {
        if (i >= Overlay.rowCount)
            Overlay.rows[i][0] = '\0';
        if (lines[i][0] != '\0')
            snprintf(Overlay.rows[i], hudRowBytes, "%s", lines[i]);
    }
    if (count > Overlay.rowCount)
        Overlay.rowCount = min(count, maxHudRows);
}


// `overlay::queueBadgeText` copies `text` and `Box` for the next 2D item draw.
void overlay::queueBadgeText(const char *text, const overlay::InterfaceBox_ &Box) {
    snprintf(Overlay.badgeText, sizeof Overlay.badgeText, "%s", text);
    BadgeBox = Box;
    Overlay.isBadgeQueued = true;
}


// `overlay::installHook` hooks the 2D item draw (slot 35 of the D3DX renderer), and logs a failed
// hook.
void overlay::installHook(api::InstallHookFunction installGameHook) {
    Orig.draw2dItems = mod::installTypedHook<&hookDraw2dItems>(
        installGameHook, gc::draw2dItemsAddress, gc::draw2dItemsStolenBytes);
    if (!Orig.draw2dItems)
        mod::writeLog("overlay: hook of the 2D item draw failed: no mod HUD text and no dropship "
                      "call badge");
}
