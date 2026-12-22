// This header declares the functions that the files of mod/interface/ call in each other. The
// other areas include interface.h instead, so that a change here touches only this folder.
#pragma once

// Screen sizes that the interface scale stretches (menu/resolution.cpp).
namespace res {

// `res::isModernScreenSize` returns whether `width` x `height` is one of the sizes that
// the mod adds to the video menu.
bool isModernScreenSize(int width, int height);

// `res::isBorderlessScreenSize` returns whether `width` x `height` is the desktop size
// while the `borderless` setting is on. It returns false before `res::installHook` runs.
bool isBorderlessScreenSize(int width, int height);

}

// In-game interface layout (ui/ingame_layout.cpp).
namespace layout {

// `layout::placeWidgets` places the in-game widgets of `gameInterface` for a `width` x
// `height` layout, as the game does when it creates the interface.
void placeWidgets(void *gameInterface, int width, int height);

}

// Title screen (menu/title_screen.cpp).
namespace title {

// `title::findMenuPosition` turns a coordinate on the 640x480 menu page into a layout one, with
// `originField` the menu origin field of that axis, such as `gc::settingsMenuOriginX`.
int findMenuPosition(int position, int originField);

}

// Options pages (menu/mod_options.cpp).
namespace options {

// `options::isFrenchMenu` returns whether the options menu is in French, as read from the
// label of the game's voice slider at the most recent General page build.
bool isFrenchMenu();

// `options::startPageParse` returns the page name to parse, and for the Mod page's Reset command,
// resets its values and returns the Mod page. `options::finishPageParse` adds the Mod tab.
const char *startPageParse(const char *pageName);
void finishPageParse(const char *pageName, void *dialog);

// `options::buildOptionWidget` builds in the game heap, for a page that deletes it, the widget of
// setting `name`, without choice entries, or returns null when it has none or the heap is full.
void *buildOptionWidget(const char *name);

}
