// This file adds a Mod tab, labeled "second drop", to the game options window. The General,
// Video and Controls pages get it as a fourth tab: a text widget that opens the Mod page on a
// click. The list on that page gets one game option widget (check box, choice row or slider)
// per mod setting. The `borderless` setting shows on the Video page instead, below the screen
// sizes (resolution.cpp). Accept writes the changed values to the settings file. Each value
// takes effect at once or at the next map load, by the `applyTime` of its setting. The game's
// list update leaves the mouse wheel to lists with selectable items; a hook of it scrolls the
// other menu lists, such as the Mod list, by the wheel while the cursor is over them.
//
// The General page also gets the mod sliders that other files register, between the voice
// and effects sliders or at the page end. The hooks of the game's options load and save fill
// and apply their values, and those of the Mod page. Each slider of the options menu also
// shows a number right of its bar.
// Game facts: docs/game/drawing.md, section "Menu dialogs and the options window".
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>

#include "mod.h"
#include "text.h"
#include "interface.h"
#include "settings.h"
#include "game_object.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_input.h"

using namespace std;

namespace {

// Mod page name: its page file in dialogs/, and the click command of the Mod tab.
constexpr char modPageName[] = "options_mod";
// Command that the Reset button of the Mod page file sends.
constexpr const char *resetCommand = "options_mod_reset";
constexpr const char *tabLabel = "second drop";
constexpr int valueTextBytes = 16;        // a setting value as text, as in the settings file
constexpr int rowHeight = 20;             // height of each Mod list row, as on the General page
// Menu list rows per mouse wheel step; the 3 lines per step of Windows scroll too fast.
constexpr int wheelStepRows = 2;
// Area of the Mod tab in page coordinates, beside the Controls tab in the row of game tabs.
constexpr int tabX = 419;
constexpr int tabY = 54;
constexpr int tabWidth = 109;
constexpr int tabHeight = 32;
// First choice entry value; resolution.cpp adds screen sizes after each entry of value 2.
constexpr int firstChoiceValue = 100;
constexpr int cellBytes = 4;                // size of a value cell: a byte, an int, or a float
constexpr int maxOptionsSliders = 4;        // mod sliders that the General page can hold
// Number drawn right of each slider bar: gap to the bar, and number at the slider end.
constexpr int numberGapPixels = 5;
constexpr int maxSliderNumber = 100;
constexpr int numberTextBytes = 16;        // fits a Mod page value with its unit, as "60 s"

// Font files of the Mod tab by faction, white while the Mod page is open.
const char *const tabFonts[gc::factionCount] = {
    "gfx/font/font_mui.tga",
    "gfx/font/font_mui_ond.tga",
    "gfx/font/font_mui_px.tga",
};

const char *const openTabFonts[gc::factionCount] = {
    "gfx/font/font_mui_white.tga",
    "gfx/font/font_mui_white_ond.tga",
    "gfx/font/font_mui_white_px.tga",
};

// Values of one setting as text: the saved one, and one that waits for the next map load.
struct SettingValues_ {
    // Value in the settings file, or its default, in the text form of `formatCell`. Accept
    // compares the cells with these texts to find the changed values.
    char saved[valueTextBytes] = {};
    char pending[valueTextBytes] = {};        // value accepted for the next map load
    bool isPending = false;                   // whether `pending` holds a value
};

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::ListUpdateFunction listUpdate = nullptr;
    gc::DrawWidgetFunction sliderDraw = nullptr;
    gc::BuildPageFunction buildGeneralPage = nullptr;
    gc::BindFloatSliderFunction bindSlider = nullptr;
    gc::LoadMenuOptionsFunction loadMenuOptions = nullptr;
    gc::SaveMenuOptionsFunction saveMenuOptions = nullptr;
};

constinit Originals_ Orig;
// Values of each setting, in the order of `settings::rows`.
constinit SettingValues_ RowValues[settings::maxRows];
// Copies of the registered sliders.
constinit options::ModSlider_ RegisteredSliders[maxOptionsSliders] = {};

constinit int SliderCount = 0;
constinit bool IsFrenchMenu = false;

constinit settings::ModConfig_ *Config = nullptr;
// Value cells of the widgets in the game heap, `cellBytes` per row of `settings::rows`.
constinit uint8_t *OptionCells = nullptr;
constinit void *GeneralPageInBuild = nullptr;
constinit const char *VoiceLabel = nullptr;


// `writeCell` writes `valueText`, a value of `Setting`, into `cell` in the form of its widget:
// a byte for a check box, a choice value for a choice row, or a number in the slider range.
void writeCell(const settings::Setting_ &Setting, void *cell, const char *valueText) {
    if (Setting.kind == settings::SettingValueKind::ON_OFF) {
        gc::writeByte(cell, 0, strcmp(valueText, "true") == 0 ? 1 : 0);
        return;
    }
    if (Setting.kind == settings::SettingValueKind::CHOICE) {
        // The loop runs backward, so that the first match is set last; no match gives choice 0.
        int choiceIndex = 0;
        for (int i = Setting.choiceCount - 1; i >= 0; i--) {
            if (strcmp(Setting.choices[i].value, valueText) == 0)
                choiceIndex = i;
        }
        gc::writeInt(cell, 0, firstChoiceValue + choiceIndex);
        return;
    }
    // `fmax` turns a NaN, as from the text "nan", into the minimum, where `clamp` would keep it.
    float parsed = strtof(valueText, nullptr);
    float number = fmin(fmax(parsed, Setting.minValue), Setting.maxValue);
    if (Setting.kind == settings::SettingValueKind::WHOLE)
        gc::writeInt(cell, 0, lround(number));
    else
        gc::writeFloat(cell, 0, number);
}


// `formatCell` writes the value in `cell` into `text`, as the text of the settings file: the
// reverse of `writeCell`. Floats are written with one decimal, the precision of the slider number.
void formatCell(const settings::Setting_ &Setting, const void *cell, span<char> text) {
    if (Setting.kind == settings::SettingValueKind::ON_OFF) {
        snprintf(text.data(), text.size(), "%s", (gc::readByte(cell, 0) != 0) ? "true" : "false");
    } else if (Setting.kind == settings::SettingValueKind::CHOICE) {
        // A value outside the choices would index past them; it reads as the first choice.
        int index = gc::readInt(cell, 0) - firstChoiceValue;
        bool isKnown = index >= 0 && index < Setting.choiceCount;
        int choiceIndex = isKnown ? index : 0;
        snprintf(text.data(), text.size(), "%s", Setting.choices[choiceIndex].value);
    } else if (Setting.kind == settings::SettingValueKind::WHOLE) {
        snprintf(text.data(), text.size(), "%d", gc::readInt(cell, 0));
    } else {
        snprintf(text.data(), text.size(), "%.1f", gc::readFloat(cell, 0));
    }
}


// `storeNormalizedValue` writes `valueText` into the cell of settings table row `index` in
// `cells`, and its `formatCell` text into `Values`, so that Accept sees "0.50" and "0.5" alike.
void storeNormalizedValue(int index,
                          const char *valueText,
                          SettingValues_ &Values,
                          uint8_t *cells) {

    uint32_t cell = 0;
    writeCell(settings::rows[index], &cell, valueText);
    formatCell(settings::rows[index], &cell, Values.saved);

    // Accept reads these cells; unfilled after a core reload, they would save every setting off.
    if (cells) {
        int cellOffset = index * cellBytes;
        writeCell(settings::rows[index], &cells[cellOffset], valueText);
    }
}


// `constructOptionWidget` builds a widget of `widgetBytes` labeled `label` in the game heap,
// with `widgetConstructor`, a wrapper of a game constructor. Returns `nullptr` on a full heap.
void *constructOptionWidget(int widgetBytes,
                            void *(*widgetConstructor)(void *widget, int flag),
                            const char *label) {

    void *memory = gc::allocateMemory(widgetBytes);
    if (!memory)
        return nullptr;
    void *widget = widgetConstructor(memory, gc::labelOnLeft);
    gc::setLabel(gc::getFieldAddress(widget, gc::optionWidgetLabel), label);
    return widget;
}


// `buildSettingWidget` builds the check box, slider, or choice row of settings table row `index`,
// labeled `label` and bound to the row's cell in `cells`. Returns `nullptr` on a full heap.
void *buildSettingWidget(int index, const char *label, uint8_t *cells) {
    int cellOffset = index * cellBytes;
    void *cell = &cells[cellOffset];
    if (settings::rows[index].kind == settings::SettingValueKind::ON_OFF) {
        void *checkbox = constructOptionWidget(gc::checkboxBytes, gc::constructCheckbox, label);
        if (checkbox)
            gc::writePointer(checkbox, gc::optionWidgetValue, cell);
        return checkbox;
    }
    if (settings::rows[index].kind == settings::SettingValueKind::WHOLE ||
        settings::rows[index].kind == settings::SettingValueKind::FLOAT) {
        void *slider = constructOptionWidget(gc::sliderBytes, gc::constructSlider, label);
        if (!slider)
            return nullptr;
        gc::writeFloat(slider, gc::sliderMinValue, settings::rows[index].minValue);
        gc::writeFloat(slider, gc::sliderMaxValue, settings::rows[index].maxValue);
        if (settings::rows[index].kind == settings::SettingValueKind::WHOLE)
            gc::bindWholeSlider(slider, cell);
        else
            gc::bindFloatSlider(slider, cell);
        return slider;
    }
    // The choice row draw (0x463050) shows only the label of a heading, which has no value.
    void *choiceRow = constructOptionWidget(gc::choiceRowBytes, gc::constructChoiceRow, label);
    if (choiceRow && settings::rows[index].kind != settings::SettingValueKind::HEADING)
        gc::writePointer(choiceRow, gc::optionWidgetValue, cell);
    return choiceRow;
}


// `fillModList` fills `list` of the Mod page with one widget per row of `settings::rows` on that
// page, headings included, bound to the row's cell in `cells`, with French labels for `isFrench`.
void fillModList(void *list, uint8_t *cells, bool isFrench) {
    // The list set-up of the General page builder (0x4748f0): clicks go to the item widgets.
    gc::clearList(list);
    gc::setItemHeight(list, rowHeight);
    gc::writeByte(list, gc::listIsSelectable, 0);
    gc::writeByte(list, gc::listPassesClicks, 1);

    for (int i = 0; i < settings::rowCount; i++) {
        if (settings::rows[i].page != settings::OptionsPage::MOD)
            continue;

        const char *label =
            isFrench ? settings::rows[i].frenchLabel : settings::rows[i].englishLabel;
        void *widget = buildSettingWidget(i, label, cells);
        if (!widget)
            continue;

        // As in the video page builder (0x47e380), the area is set first, so that entries widen
        // it.
        gc::setWidgetArea(widget, 0, 0, gc::areaFromContent, gc::areaFromContent);
        gc::addListItem(list, widget, 0);
        if (settings::rows[i].kind != settings::SettingValueKind::CHOICE)
            continue;

        // The choice values match those that `writeCell` writes.
        for (int j = 0; j < settings::rows[i].choiceCount; j++) {
            const char *choiceLabel = isFrench ? settings::rows[i].choices[j].frenchLabel
                                               : settings::rows[i].choices[j].englishLabel;
            gc::addChoice(widget, choiceLabel, firstChoiceValue + j);
        }
    }
}


// `findPageList` returns the first list widget in the widget list of `dialog`, or `nullptr`. The
// Mod page file has one LIST line.
void *findPageList(const void *dialog) {
    for (const void *node = gc::readPointer(dialog, gc::dialogFirstNode); node;
         node = gc::readPointer(node, gc::nodeNext)) {
        void *widget = gc::readPointer(node, gc::nodeObject);
        if (widget && gc::hasVtable(widget, gc::listVtableAddress))
            return widget;
    }
    return nullptr;
}


// `scrollListByWheel` moves the top item of `list` by `wheelStepRows` rows for a mouse wheel
// step in the current frame, and keeps the last item at or below the bottom of the list area.
void scrollListByWheel(void *list) {
    const void *mouse = gc::readMouse();
    int direction = gc::readByte(mouse, gc::mouseWheelDirection);
    int change;
    if (direction == gc::wheelUp)
        change = -wheelStepRows;
    else if (direction == gc::wheelDown)
        change = wheelStepRows;
    else
        return;

    // The lower limit comes last, so that a list shorter than its area starts at item 0.
    int maxFirstIndex =
        gc::readInt(list, gc::listItemCount) - gc::readInt(list, gc::listShownItemCount);
    int firstIndex = gc::readInt(list, gc::listFirstShownItem) + change;
    firstIndex = max(min(firstIndex, maxFirstIndex), 0);
    gc::writeInt(list, gc::listFirstShownItem, firstIndex);
}


// `isCursorOverWidget` tells whether the mouse cursor lies in the area of `widget`, edges
// included.
bool isCursorOverWidget(const void *widget) {
    const void *mouse = gc::readMouse();
    int x = gc::readInt(mouse, gc::mouseCursorX);
    int y = gc::readInt(mouse, gc::mouseCursorY);
    int left = gc::readInt(widget, gc::menuWidgetX);
    int top = gc::readInt(widget, gc::menuWidgetY);
    bool isInsideX = x >= left && x <= left + gc::readInt(widget, gc::menuWidgetWidth);
    bool isInsideY = y >= top && y <= top + gc::readInt(widget, gc::menuWidgetHeight);
    bool isInside = isInsideX && isInsideY;
    return isInside;
}


// `hookListUpdate` scrolls `list` by the mouse wheel when it has no selectable items and the
// cursor is over it, then runs the game's list update, which moves a selectable list's selection.
void __thiscall hookListUpdate(void *list) {
    // Scrolling first lets the game's update move the scroll bar thumb in the same frame.
    // Without the cursor test, both lists of a two-list page would scroll.
    bool isSelectable = gc::readByte(list, gc::listIsSelectable) != 0;
    if (!isSelectable && isCursorOverWidget(list))
        scrollListByWheel(list);
    Orig.listUpdate(list);
}


// `getFactionIndex` returns the faction that the game menus show, or Crayven (0) when it is
// unknown or out of range.
int getFactionIndex() {
    const void *gameOptions = gc::readGameOptions();
    int index = 0;
    if (gameOptions)
        index = gc::readInt(gameOptions, gc::gameFaction);

    bool isKnown = index >= 0 && index < gc::factionCount;
    int factionIndex = isKnown ? index : 0;
    return factionIndex;
}


// `addModTab` adds to `dialog` the Mod tab text, whose click opens the Mod page. While that page
// is open (`isOpen`), the tab is white and takes no clicks, like the open tab of a game page.
void addModTab(void *dialog, bool isOpen) {
    void *memory = gc::allocateMemory(gc::textWidgetBytes);
    if (!memory)
        return;
    void *tab = gc::constructText(memory, gc::textLeftMiddle);

    // The area setter (slot 4, 0x46a4d0) divides the area height by the font height.
    int index = getFactionIndex();
    const char *fontPath = isOpen ? openTabFonts[index] : tabFonts[index];
    gc::setTextFont(tab, fontPath);
    int x = title::findMenuPosition(tabX, gc::settingsMenuOriginX);
    int y = title::findMenuPosition(tabY, gc::settingsMenuOriginY);
    gc::setWidgetArea(tab, x, y, tabWidth, tabHeight);
    gc::setText(tab, tabLabel);

    // The command is in the game heap, because the base widget destructor (0x462040) frees it.
    char *command = nullptr;
    if (!isOpen)
        command = static_cast<char *>(gc::allocateMemory(sizeof modPageName));
    if (command) {
        memcpy(command, modPageName, sizeof modPageName);
        gc::setClick(tab, gc::getChangeDialogHandler(), command);
        gc::writeInt(tab, gc::menuWidgetHoverSoundIndex, gc::hoverSoundIndex);
        gc::writeInt(tab, gc::menuWidgetClickSoundIndex, gc::clickSoundIndex);
    }
    gc::addDialogWidget(dialog, tab);
}


// `isGameOptionsTab` returns whether `pageName` is the page of a game options tab, in any letter
// case.
bool isGameOptionsTab(const char *pageName) {
    const char *const tabPages[] = {"options_general", "options_video", "options_control"};
    for (const char *tabPage : tabPages) {
        if (_stricmp(pageName, tabPage) == 0)
            return true;
    }
    return false;
}


// `fillCells` sets each value cell in `cells` to the default of its setting when `isDefault`, and
// to the saved value in `Values` otherwise.
void fillCells(bool isDefault, uint8_t *cells, span<const SettingValues_> Values) {
    if (!cells)
        return;
    for (int i = 0; i < settings::rowCount; i++) {
        if (settings::rows[i].kind == settings::SettingValueKind::HEADING ||
            settings::rows[i].page == settings::OptionsPage::OFF)
            continue;

        // Reset on the Mod page skips the Video page settings, which the Mod page does not show.
        if (isDefault && settings::rows[i].page == settings::OptionsPage::VIDEO)
            continue;
        const char *valueText = isDefault ? settings::rows[i].defaultValue : Values[i].saved;
        int cellOffset = i * cellBytes;
        writeCell(settings::rows[i], &cells[cellOffset], valueText);
    }
}


// `saveChangedValues` writes each value in `cells` that differs from `Values` to the settings file
// at Accept, and applies it at once or stores it for `options::applyPendingValues`, by
// `applyTime`.
void saveChangedValues(const uint8_t *cells,
                       span<SettingValues_> Values,
                       settings::ModConfig_ &ModConfig) {

    if (!cells)
        return;
    for (int i = 0; i < settings::rowCount; i++) {
        if (settings::rows[i].kind == settings::SettingValueKind::HEADING ||
            settings::rows[i].page == settings::OptionsPage::OFF)
            continue;
        char valueText[valueTextBytes];
        int cellOffset = i * cellBytes;
        formatCell(settings::rows[i], &cells[cellOffset], valueText);
        if (strcmp(valueText, Values[i].saved) == 0)
            continue;

        // `settings::saveLine` and `settings::applyValue` log their failures.
        static_cast<void>(settings::saveLine(settings::rows[i].name, valueText));
        snprintf(Values[i].saved, valueTextBytes, "%s", valueText);
        if (settings::rows[i].applyTime == settings::ApplyTime::MISSION_START) {
            snprintf(Values[i].pending, valueTextBytes, "%s", valueText);
            Values[i].isPending = true;
        }
        if (settings::rows[i].applyTime == settings::ApplyTime::ACCEPT)
            static_cast<void>(settings::applyValue(settings::rows[i], valueText, ModConfig));
    }
}


// `formatOptionNumber` writes into `text` the number and unit that a Mod page slider shows, when
// `cell` is the value cell of such a slider in `cells`. Returns false for any other slider value.
bool formatOptionNumber(const void *cell, const uint8_t *cells, span<char> text) {
    if (!cells || !cell)
        return false;
    for (int i = 0; i < settings::rowCount; i++) {
        bool isOnPage = settings::rows[i].page != settings::OptionsPage::OFF;
        bool isNumber = settings::rows[i].kind == settings::SettingValueKind::WHOLE ||
                        settings::rows[i].kind == settings::SettingValueKind::FLOAT;
        int cellOffset = i * cellBytes;
        if (!isOnPage || !isNumber || cell != &cells[cellOffset])
            continue;
        if (settings::rows[i].kind == settings::SettingValueKind::WHOLE)
            snprintf(text.data(), text.size(), "%d%s", gc::readInt(cell, 0),
                     settings::rows[i].unitText);
        else
            snprintf(text.data(), text.size(), "%.1f%s", gc::readFloat(cell, 0),
                     settings::rows[i].unitText);
        return true;
    }
    return false;
}


// `addSliders` adds to `generalPage` a game slider for each of `Sliders` placed at `place`,
// bound to its menu value; `prepare` sets its label from the game's voice label `voiceLabel`.
void addSliders(void *generalPage,
                options::SliderPlace place,
                span<options::ModSlider_> Sliders,
                const char *voiceLabel,
                const Originals_ &GameFunctions) {

    for (int i = 0; i < ssize(Sliders); i++) {
        if (Sliders[i].place != place)
            continue;
        Sliders[i].prepare(Sliders[i], voiceLabel);
        void *widget =
            constructOptionWidget(gc::sliderBytes, gc::constructSlider, Sliders[i].label);
        if (!widget)
            continue;

        gc::writeFloat(widget, gc::sliderMinValue, Sliders[i].minValue);
        gc::writeFloat(widget, gc::sliderMaxValue, Sliders[i].maxValue);
        GameFunctions.bindSlider(widget, Sliders[i].menuValueSlot);

        gc::setWidgetArea(widget, 0, 0, gc::areaFromContent, gc::areaFromContent);
        gc::addListItem(generalPage, widget, 0);
    }
}


// `hookBindSlider` binds each slider of a page build, and uses the voice and effects slider
// bindings of the General page to place the mod sliders and to read the voice label.
void __thiscall hookBindSlider(void *widget, float *valueSlot) {
    const void *menuCopy = gc::readMenuCopy();
    bool isGeneralPage = (GeneralPageInBuild != nullptr) && (menuCopy != nullptr);

    // The builder adds each slider after binding it, so that these precede the effects slider.
    if (isGeneralPage && valueSlot == gc::getFieldAddress(menuCopy, gc::menuEffectsVolume))
        addSliders(GeneralPageInBuild, options::SliderPlace::BEFORE_EFFECTS,
                   span(RegisteredSliders, SliderCount), VoiceLabel, Orig);
    Orig.bindSlider(widget, valueSlot);

    // The builder sets each label before the binding, so that the voice label text is already set.
    if (isGeneralPage && valueSlot == gc::getFieldAddress(menuCopy, gc::menuVoiceVolume)) {
        VoiceLabel = gc::readPointer(widget, gc::optionWidgetLabelText);
        IsFrenchMenu =
            (VoiceLabel != nullptr) && containsIgnoringCase(VoiceLabel, gc::frenchVoiceKeyword);
    }
}


// `hookBuildGeneralPage` runs the game's General page build, then adds the mod sliders placed at
// the page end. `GeneralPageInBuild` tells `hookBindSlider` that the build runs.
void hookBuildGeneralPage(void *generalPage) {
    GeneralPageInBuild = generalPage;
    VoiceLabel = nullptr;
    Orig.buildGeneralPage(generalPage);
    addSliders(generalPage, options::SliderPlace::PAGE_END, span(RegisteredSliders, SliderCount),
               VoiceLabel, Orig);
    GeneralPageInBuild = nullptr;
}


// `hookLoadMenuOptions` runs the game's options load, then fills the mod sliders and the Mod
// page values, either from the current settings or, at Reset, with the slider defaults.
void __thiscall hookLoadMenuOptions(void *menuCopy, int resetFlag) {
    Orig.loadMenuOptions(menuCopy, resetFlag);

    // The game pushes a byte flag and leaves the upper bytes of `resetFlag` unset.
    bool isReset = static_cast<uint8_t>(resetFlag) != 0;
    for (int i = 0; i < SliderCount; i++) {
        if (isReset)
            *RegisteredSliders[i].menuValueSlot = RegisteredSliders[i].defaultValue;
        else
            *RegisteredSliders[i].menuValueSlot = RegisteredSliders[i].getValue();
    }
    // The Mod page has its own Reset button (`options::startPageParse`).
    if (!isReset)
        fillCells(false, OptionCells, RowValues);
}


// `hookSaveMenuOptions` runs the game's options save at Accept, then applies the changed mod
// sliders and saves the changed Mod page values.
void __thiscall hookSaveMenuOptions(void *menuCopy) {
    Orig.saveMenuOptions(menuCopy);
    for (int i = 0; i < SliderCount; i++) {
        if (*RegisteredSliders[i].menuValueSlot != RegisteredSliders[i].getValue())
            RegisteredSliders[i].apply(*RegisteredSliders[i].menuValueSlot);
    }
    saveChangedValues(OptionCells, RowValues, *Config);
}


// `drawSliderNumber` draws `text` right of the slider bar, centered on the button height, in the
// font and alpha of the slider label.
void drawSliderNumber(void *slider, const char *text) {
    void *font = gc::readPointer(slider, gc::sliderFont);
    const void *barImage = gc::readPointer(slider, gc::sliderBarImage);
    const void *buttonImage = gc::readPointer(slider, gc::sliderButtonImage);
    if (!font || !barImage || !buttonImage)
        return;

    int x = gc::readInt(slider, gc::menuWidgetX) + gc::readInt(barImage, gc::imageWidth) +
            numberGapPixels;
    int offset =
        (gc::readInt(buttonImage, gc::imageHeight) - gc::readInt(font, gc::fontGlyphHeight)) / 2;
    int y = gc::readInt(slider, gc::menuWidgetY) + offset;

    gc::setImageAlpha(gc::readPointer(font, gc::fontImage),
                      gc::readFloat(slider, gc::menuWidgetAlpha));
    gc::drawText(font, &x, &y, text, gc::alphaFromImage);
}


// `hookSliderDraw` draws each slider, then its number: a Mod page slider shows its value with
// its unit, and any other slider shows its position from 0 to `maxSliderNumber`.
void __thiscall hookSliderDraw(void *slider) {
    Orig.sliderDraw(slider);
    const void *valueSlot = gc::readPointer(slider, gc::optionWidgetValue);
    char text[numberTextBytes];
    if (formatOptionNumber(valueSlot, OptionCells, text)) {
        drawSliderNumber(slider, text);
        return;
    }
    // Only a float or int value has a position on the bar.
    int type = gc::readInt(slider, gc::sliderValueType);
    bool isNumber = type == gc::floatValueType || type == gc::intValueType;
    float minValue = gc::readFloat(slider, gc::sliderMinValue);
    float maxValue = gc::readFloat(slider, gc::sliderMaxValue);
    if (!valueSlot || !isNumber || maxValue <= minValue)
        return;

    float value = 0;
    if (type == gc::floatValueType)
        value = gc::readFloat(valueSlot, 0);
    else
        value = gc::readInt(valueSlot, 0);

    float fraction = clamp((value - minValue) / (maxValue - minValue), 0.0f, 1.0f);
    snprintf(text, sizeof text, "%ld", lround(fraction * maxSliderNumber));
    drawSliderNumber(slider, text);
}


// `installMenuHooks` installs the hooks of the options load and save, the slider binding, and the
// General page build, with their originals in `GameFunctions`. It returns false at a failed hook.
bool installMenuHooks(api::InstallHookFunction installGameHook, Originals_ &GameFunctions) {
    // These come first, so that a failed install shows no mod slider whose value is never saved.
    GameFunctions.loadMenuOptions = mod::installTypedHook<&hookLoadMenuOptions>(
        installGameHook, gc::loadMenuOptionsAddress, gc::loadMenuOptionsStolenBytes);
    GameFunctions.saveMenuOptions = mod::installTypedHook<&hookSaveMenuOptions>(
        installGameHook, gc::saveMenuOptionsAddress, gc::saveMenuOptionsStolenBytes);
    if (!GameFunctions.loadMenuOptions || !GameFunctions.saveMenuOptions) {
        mod::writeLog("mod_options: hook of the options load or save failed: Accept does not save "
                      "the Mod page values");
        return false;
    }

    GameFunctions.bindSlider = mod::installTypedHook<&hookBindSlider>(
        installGameHook, gc::bindFloatSliderAddress, gc::bindFloatSliderStolenBytes);
    if (!GameFunctions.bindSlider)
        return false;

    GameFunctions.buildGeneralPage = mod::installTypedHook<&hookBuildGeneralPage>(
        installGameHook, gc::buildGeneralPageAddress, gc::buildGeneralPageStolenBytes);
    bool isInstalled = GameFunctions.buildGeneralPage != nullptr;
    return isInstalled;
}

}        // --------------------- END namespace ---------------------


// `options::start` makes the value cells in the game heap, leaked at each core load, and stores
// each page default as its saved value. Called at core load, before `settings::load`.
void options::start(settings::ModConfig_ &ModConfig) {
    Config = &ModConfig;

    // Open widgets still point to the cells after a core reload, which frees the core heap.
    int cellsBytes = settings::rowCount * cellBytes;
    OptionCells = static_cast<uint8_t *>(gc::allocateMemory(cellsBytes));
    if (OptionCells)
        memset(OptionCells, 0, cellsBytes);

    // `settings::load` applies the values of the settings file at once, so that none is pending.
    for (int i = 0; i < settings::rowCount; i++) {
        RowValues[i].isPending = false;
        if (settings::rows[i].kind == settings::SettingValueKind::HEADING ||
            settings::rows[i].page == settings::OptionsPage::OFF)
            continue;
        storeNormalizedValue(i, settings::rows[i].defaultValue, RowValues[i], OptionCells);
    }
}


// `options::noteOptionValue` stores `valueText`, read from the settings file, as the saved value
// of settings table row `index`. Rows without a widget on the Mod or the Video page are ignored.
void options::noteOptionValue(int index, const char *valueText) {
    if (settings::rows[index].page != settings::OptionsPage::OFF)
        storeNormalizedValue(index, valueText, RowValues[index], OptionCells);
}


// `options::applyPendingValues` applies the values that Accept stored for the next map load. The
// core runs it at each map load, before `bridge::noteMapLoaded`.
void options::applyPendingValues() {
    for (int i = 0; i < settings::rowCount; i++) {
        if (!RowValues[i].isPending)
            continue;
        RowValues[i].isPending = false;

        // `settings::applyValue` logs a rejected value.
        static_cast<void>(settings::applyValue(settings::rows[i], RowValues[i].pending, *Config));
    }
}


// `options::buildOptionWidget` builds the widget of setting `name` for another options page, so
// that Accept saves it with the Mod page values. Returns `nullptr` when no widget is built.
void *options::buildOptionWidget(const char *name) {
    int index = settings::findIndex(name);
    if (index < 0 || !OptionCells)
        return nullptr;
    if (settings::rows[index].kind == settings::SettingValueKind::HEADING ||
        settings::rows[index].page == settings::OptionsPage::OFF)
        return nullptr;
    const char *label =
        IsFrenchMenu ? settings::rows[index].frenchLabel : settings::rows[index].englishLabel;
    void *widget = buildSettingWidget(index, label, OptionCells);
    if (widget)
        gc::setWidgetArea(widget, 0, 0, gc::areaFromContent, gc::areaFromContent);
    return widget;
}


// `options::startPageParse` returns the page name to parse. For `resetCommand` (the Mod page's
// Reset button), it sets the cells to the defaults, which Accept saves, and returns the Mod page.
const char *options::startPageParse(const char *pageName) {
    if (!pageName || _stricmp(pageName, resetCommand) != 0)
        return pageName;
    fillCells(true, OptionCells, RowValues);
    return modPageName;
}


// `options::finishPageParse` adds the Mod tab to the page `pageName` that the dialog parser built
// into `dialog`, if it is a game options page, and the setting widgets if it is the Mod page.
void options::finishPageParse(const char *pageName, void *dialog) {
    if (isGameOptionsTab(pageName)) {
        addModTab(dialog, false);
        return;
    }
    if (_stricmp(pageName, modPageName) != 0)
        return;

    addModTab(dialog, true);

    // The page file gives the list its place, size and scroll bar; the mod fills it.
    // The General page, whose build sets `IsFrenchMenu`, opens before the other tabs.
    void *list = findPageList(dialog);
    if (list && OptionCells)
        fillModList(list, OptionCells, IsFrenchMenu);
    else if (!list)
        mod::writeLog("mod_options: Mod options page: no list in dialogs/%s.txt", modPageName);
    else
        mod::writeLog("mod_options: Mod options page: no value cells, since the game heap was "
                      "full at the core load");
}


// `options::isFrenchMenu` returns whether the most recent General page build showed the French
// label of the game's voice slider.
bool options::isFrenchMenu() {
    return IsFrenchMenu;
}


// `options::registerSlider` copies `NewSlider` into the table that the General page build reads,
// and gives the copy a menu value that starts at the current setting.
bool options::registerSlider(const options::ModSlider_ &NewSlider) {
    if (SliderCount == maxOptionsSliders)
        return false;

    // The game heap holds the value, which the slider reads after a core reload; leaked per load.
    auto menuValueSlot = static_cast<float *>(gc::allocateMemory(sizeof(float)));
    if (!menuValueSlot)
        return false;
    *menuValueSlot = NewSlider.getValue();
    RegisteredSliders[SliderCount] = NewSlider;
    RegisteredSliders[SliderCount].menuValueSlot = menuValueSlot;
    SliderCount++;
    return true;
}


// `options::installHooks` installs the list update and slider draw hooks and the hooks of
// `installMenuHooks`, and logs each failure with the change that it loses.
void options::installHooks(api::InstallHookFunction installGameHook) {
    Orig.listUpdate = mod::installTypedHook<&hookListUpdate>(
        installGameHook, gc::listUpdateAddress, gc::listUpdateStolenBytes);
    if (!Orig.listUpdate) {
        mod::writeLog("mod_options: hook of the list update failed: the mouse wheel does not "
                      "scroll the menu lists");
    }
    Orig.sliderDraw = mod::installTypedHook<&hookSliderDraw>(
        installGameHook, gc::sliderDrawAddress, gc::sliderDrawStolenBytes);
    if (!Orig.sliderDraw) {
        mod::writeLog("mod_options: hook of the slider draw failed: the option sliders show no "
                      "number");
    }
    if (!installMenuHooks(installGameHook, Orig)) {
        mod::writeLog("mod_options: hook of the options menu failed: no mod sliders in the "
                      "options");
    }
}
