#pragma once

#include <cstddef>
#include <cstdint>
#include <windows.h>
#include <d3d.h>

#include "fast_math.h"
#include "game_object.h"
#include "gc_application.h"

namespace gc {

constexpr uintptr_t loadMenuOptionsAddress = 0x4206f0;
constexpr int loadMenuOptionsStolenBytes = 6;
constexpr uintptr_t saveMenuOptionsAddress = 0x420610;
constexpr int saveMenuOptionsStolenBytes = 6;

using LoadMenuOptionsFunction = void(__thiscall *)(void *menuCopy, int isReset);
using SaveMenuOptionsFunction = void(__thiscall *)(void *menuCopy);

constexpr int menuVoiceVolume = 0x74;
constexpr int menuEffectsVolume = 0x78;
constexpr const char *frenchVoiceKeyword = "voix";
constexpr uintptr_t drawLitModelsAddress = 0x42a2e0;
constexpr int drawLitModelsStolenBytes = 7;
constexpr uintptr_t sceneModelDrawAddress = 0x42a750;
constexpr int sceneModelDrawStolenBytes = 7;

using DrawModelListFunction = void (*)(void *view);

constexpr uintptr_t loadTextureAddress = 0x42b8b0;
constexpr uintptr_t textureArrayAddress = 0x6a8068;
constexpr uintptr_t textureCountAddress = 0x6a8060;
constexpr uintptr_t destroyTextureAddress = 0x429e50;
constexpr int destroyTextureStolenBytes = 7;
constexpr uintptr_t deleteAllTexturesAddress = 0x429940;
constexpr int deleteAllTexturesStolenBytes = 5;

using LoadTextureFunction = void *(*)(const gc::GameString_ *FileName,
                                      uint32_t firstFlag,
                                      uint32_t secondFlag,
                                      uint32_t thirdFlag,
                                      uint32_t fourthFlag,
                                      uint32_t fifthFlag);
using DestroyTextureFunction = void(__thiscall *)(void *texture);
using DeleteAllTexturesFunction = void (*)();

inline void **readTextureArray() {
    void **textures = gc::readGlobal<void **>(textureArrayAddress);
    return textures;
}


inline int *getTextureCountSlot() {
    auto countSlot = reinterpret_cast<int *>(textureCountAddress);
    return countSlot;
}

constexpr uintptr_t drawTextAddress = 0x431550;
constexpr uintptr_t textWidthAddress = 0x431620;
constexpr uintptr_t setImageAlphaAddress = 0x431770;
constexpr uintptr_t queueImageAddress = 0x431830;
constexpr uintptr_t loadFontAddress = 0x431ac0;
constexpr int loadFontStolenBytes = 7;
constexpr uintptr_t draw2dItemsAddress = 0x434630;
constexpr int draw2dItemsStolenBytes = 5;
constexpr uintptr_t blitImageAddress = 0x434870;
constexpr int blitImageStolenBytes = 5;
constexpr uintptr_t polygonDrawAddress = 0x434910;
constexpr int polygonDrawStolenBytes = 7;
constexpr uintptr_t drawImageAddress = 0x434ab0;
constexpr int drawImageStolenBytes = 8;

struct Renderer_;

using DrawTextFunction =
    void(__thiscall *)(void *font, int *xSlot, int *ySlot, const char *text, float alpha);
using TextWidthFunction = int(__thiscall *)(void *font, const char *text);
using SetImageAlphaFunction = void(__thiscall *)(void *image, float alpha);
using QueueImageFunction = void(__thiscall *)(void *image,
                                              int x,
                                              int y,
                                              int width,
                                              int height,
                                              int sourceX,
                                              int sourceY,
                                              float alpha,
                                              int layer);
using LoadFontFunction = void *(*)(const char *fileName);
using Draw2dItemsFunction = void(__thiscall *)(void *renderer);
using BlitImageFunction = void(__thiscall *)(void *renderer, const void *item);
using DrawPolygonFunction = void(__thiscall *)(Renderer_ *GameRenderer);
using DrawImageFunction = void(__thiscall *)(void *renderer, void *item);

constexpr float alphaFromImage = -1.0f;
constexpr float opaqueAlpha = 1.0f;
constexpr int polygonVertexFormat = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2;

struct PolygonVertex_ {
    float screenPos[4];
    uint32_t diffuse;
    uint32_t specular;
    float textureCoordinates[4];
};

static_assert(polygonVertexFormat == 0x2c4);
static_assert(sizeof(PolygonVertex_) == 40);

constexpr uintptr_t terrainDrawAddress = 0x43b7a0;
constexpr int terrainDrawStolenBytes = 10;
constexpr uintptr_t terrainWalkAddress = 0x43bae0;
constexpr int terrainWalkStolenBytes = 7;
constexpr uintptr_t tileDrawAddress = 0x43c4c0;
constexpr int tileDrawStolenBytes = 10;

using DrawTerrainFunction = void(__thiscall *)(Terrain_ *MapTerrain, void *view, void *modelTree);
using TerrainWalkFunction = void(__thiscall *)(void *terrain,
                                               void *corner0,
                                               void *corner1,
                                               void *corner2,
                                               void *corner3,
                                               int level,
                                               float size,
                                               void *modelNode);
using TileDrawFunction = void(__thiscall *)(void *terrain,
                                            void *corner0,
                                            void *corner1,
                                            void *corner2,
                                            void *corner3,
                                            const float *uv0,
                                            const float *uv1,
                                            const float *uv2,
                                            const float *uv3,
                                            int level,
                                            int detailMode,
                                            int clipFlags);

constexpr uintptr_t freeImagePixelsAddress = 0x44c880;
constexpr uintptr_t loadRgbImageAddress = 0x44c890;
constexpr uintptr_t loadRgbaImageAddress = 0x44cac0;
constexpr uintptr_t textureSizeRoundingAddress = 0x44e092;

constexpr uint8_t textureSizeRoundingCode[] = {
    0x3d, 0x80, 0x00, 0x00, 0x00, 0x7e, 0x07, 0xbb, 0x00, 0x01, 0x00, 0x00, 0xeb, 0x33, 0x83, 0xf8,
    0x40, 0x7e, 0x07, 0xbb, 0x80, 0x00, 0x00, 0x00, 0xeb, 0x27, 0x83, 0xf8, 0x20, 0x7e, 0x07, 0xbb,
};

constexpr uintptr_t textureWidthLimitAddress = 0x44e13c;
constexpr uint8_t textureWidthLimitCode[] = {0x3d, 0x00, 0x01, 0x00, 0x00};
constexpr uintptr_t textureHeightLimitAddress = 0x44e143;
constexpr uint8_t textureHeightLimitCode[] = {0x81, 0xff, 0x00, 0x01, 0x00, 0x00};
constexpr uintptr_t reloadTextureAddress = 0x44eb90;
constexpr int rgbPixelBytes = 3;
constexpr int rgbaPixelBytes = 4;

struct GameImage_ {
    int width;
    int height;
    uint8_t *pixels;
};

static_assert(sizeof(GameImage_) == 12);

using LoadImageFunction = GameImage_ *(*)(const char *path);
using FreeImagePixelsFunction = void(__thiscall *)(GameImage_ *Image);
using ReloadTextureFunction = void(__thiscall *)(void *deviceTexture);

constexpr uintptr_t drawShadowPartAddress = 0x450550;
constexpr int drawShadowPartStolenBytes = 7;

using DrawShadowPartFunction = void(__thiscall *)(void *part,
                                                  void *view,
                                                  void *shadow,
                                                  float heightOffset);

constexpr uintptr_t managerUpdateAddress = 0x456150;
constexpr int managerUpdateStolenBytes = 6;
constexpr uintptr_t findMenuFontAddress = 0x4573d0;
constexpr uintptr_t dialogParseAddress = 0x4574a0;
constexpr int dialogParseStolenBytes = 7;
constexpr uintptr_t changeDialogAddress = 0x459bc0;
constexpr int changeDialogStolenBytes = 7;
constexpr uintptr_t addDialogWidgetAddress = 0x4616b0;

using ManagerUpdateFunction = void(__thiscall *)(void *manager);
using FindMenuFontFunction = void *(__thiscall *)(void *manager, const char *fileName);
using DialogParseFunction = void (*)(const char *pageName, void *dialog);
using ChangeDialogFunction = uint32_t(__cdecl *)(const char *command);
using AddDialogWidgetFunction = void(__thiscall *)(void *dialog, void *widget);

constexpr int managerOverlayDialog = 0x70;
constexpr int managerCurrentDialog = 0x74;
constexpr int managerBackgroundMovie = 0xc8;
constexpr int managerIsFadingOut = 0xcd;
constexpr const char *startPageName = "STARTUP";
constexpr const char *optionsCommandPrefix = "OPTIONS";
constexpr const char *backFromOptionsCommand = "BACKFROMOPTIONS";
constexpr int menuWidth = 640;
constexpr int menuHeight = 480;
constexpr uintptr_t setClickAddress = 0x462160;
constexpr uintptr_t setLabelAddress = 0x462400;
constexpr uintptr_t constructCheckboxAddress = 0x462470;
constexpr uintptr_t constructSliderAddress = 0x4629b0;
constexpr uintptr_t sliderDrawAddress = 0x462c10;
constexpr int sliderDrawStolenBytes = 6;
constexpr uintptr_t bindFloatSliderAddress = 0x462d40;
constexpr int bindFloatSliderStolenBytes = 11;
constexpr uintptr_t bindWholeSliderAddress = 0x462d60;
constexpr uintptr_t constructChoiceRowAddress = 0x462d80;
constexpr uintptr_t addChoiceAddress = 0x463200;
constexpr int addChoiceStolenBytes = 6;
constexpr uintptr_t listUpdateAddress = 0x467460;
constexpr int listUpdateStolenBytes = 6;
constexpr uintptr_t addListItemAddress = 0x467cc0;
constexpr int addListItemStolenBytes = 5;
constexpr uintptr_t clearListAddress = 0x467d50;
constexpr uintptr_t setItemHeightAddress = 0x467e40;
constexpr uintptr_t movieWidgetDrawAddress = 0x4697a0;
constexpr int movieWidgetDrawStolenBytes = 9;
constexpr uintptr_t constructTextAddress = 0x46a350;
constexpr uintptr_t setTextFontAddress = 0x46ab60;
constexpr uintptr_t setTextAddress = 0x46abe0;
constexpr int setTextStolenBytes = 7;
constexpr uintptr_t constructPictureAddress = 0x46bdc0;
constexpr uintptr_t pictureDrawAddress = 0x46c030;
constexpr int pictureDrawStolenBytes = 6;
constexpr uintptr_t setPictureImageAddress = 0x46c070;
constexpr uintptr_t buildGeneralPageAddress = 0x4748f0;
constexpr int buildGeneralPageStolenBytes = 6;
constexpr uintptr_t versionTextSetupAddress = 0x47f080;
constexpr int versionTextSetupStolenBytes = 7;

using SetClickFunction = void(__thiscall *)(void *widget, const void *handler, char *command);
using SetLabelFunction = void(__thiscall *)(void *label, const char *text);

using ConstructOptionWidgetFunction = void *(__thiscall *)(void *widget, int flag);

using DrawWidgetFunction = void(__thiscall *)(void *widget);

using BindFloatSliderFunction = void(__thiscall *)(void *slider, float *valueSlot);
using BindSliderFunction = void(__thiscall *)(void *slider, void *valueSlot);

using AddChoiceFunction = void(__thiscall *)(void *row, const char *text, int value);
using ListUpdateFunction = void(__thiscall *)(void *list);
using AddListItemFunction = void(__thiscall *)(void *list, void *widget, int value);
using ClearListFunction = void(__thiscall *)(void *list);
using SetItemHeightFunction = void(__thiscall *)(void *list, int itemHeight);
using ConstructTextFunction = void *(__thiscall *)(void *textWidget, int flags);
using SetTextFontFunction = void(__thiscall *)(void *textWidget, const char *fontFile);
using SetTextFunction = void(__thiscall *)(void *textWidget, const char *text);
using ConstructPictureFunction = void *(__thiscall *)(void *picture);
using SetPictureImageFunction = void(__thiscall *)(void *picture,
                                                   const char *fileName,
                                                   uint8_t isFullPath,
                                                   uint8_t isFactionColor);
using BuildPageFunction = void (*)(void *page);
using VersionTextSetupFunction = void (*)(void *textWidget);

constexpr uintptr_t movieUpdateAddress = 0x49d340;
constexpr int movieUpdateStolenBytes = 6;
constexpr uintptr_t movieDrawAddress = 0x49da70;
constexpr int movieDrawStolenBytes = 9;
constexpr uintptr_t movieLoadAddress = 0x49e230;
constexpr int movieLoadStolenBytes = 7;

using MovieUpdateFunction = void(__thiscall *)(void *movie);
using MovieDrawFunction = void(__thiscall *)(void *movie);
using MovieLoadFunction = uint8_t(__thiscall *)(void *movie,
                                                const char *fileName,
                                                uint32_t secondArgument,
                                                uint32_t thirdArgument);

constexpr gc::Field_<gc::GameString_> movieFileName{.offset = 0xa0};
constexpr const char *cameraFlightMovie = "mngm_main";
constexpr int planetCenterX = 326;
constexpr uintptr_t createPropsReturnAddress = 0x4a1b6d;
constexpr uintptr_t createPropAddress = 0x4a4280;
constexpr int createPropStolenBytes = 7;

using CreatePropFunction = void *(__thiscall *)(void *session,
                                                const gc::GameString_ *Name,
                                                const float *pos,
                                                float angle);

constexpr uintptr_t healBeamStartWidthAddress = 0x4d8c06;
constexpr uint8_t healBeamStartWidthCode[] = {0xc7, 0x46, 0x20, 0x00, 0x00, 0xc0, 0x3f};
constexpr uintptr_t healBeamEndWidthFactorAddress = 0x4d8eb9;
constexpr uint8_t healBeamEndWidthFactorCode[] = {0xd8, 0x0d, 0xc4, 0x16, 0x61, 0x00};
constexpr uintptr_t threeQuartersAddress = 0x611f30;
constexpr uintptr_t noDrawFunctionAddress = 0x50bb10;
constexpr uintptr_t cloudlessLevelAddress = 0x6116ec;
constexpr uintptr_t depthScaleAddress = 0x6116c8;
constexpr uintptr_t modelVtableAddress = 0x611744;
constexpr uintptr_t listVtableAddress = 0x611af0;
constexpr uintptr_t mapShiftAddress = 0x66eda0;
constexpr uintptr_t textureUScaleAddress = 0x66edcc;
constexpr uintptr_t textureVScaleAddress = 0x66edd0;
constexpr uintptr_t menuFontNameAddress = 0x66faa8;

inline const char *getMenuFontName() {
    auto name = reinterpret_cast<const char *>(menuFontNameAddress);
    return name;
}

constexpr uintptr_t gameOptionsPointerAddress = 0x69b69c;
constexpr uintptr_t menuCopyPointerAddress = 0x69c018;
constexpr uintptr_t cameraMatrixAddress = 0x6ad5a8;
constexpr uintptr_t gridShiftAddress = 0x6ad670;
constexpr uintptr_t gridMaskAddress = 0x6ad674;
constexpr uintptr_t mapMaskAddress = 0x6ad67c;
constexpr uintptr_t fogScaleAddress = 0x6ad9ec;
constexpr uintptr_t fogTableAddress = 0x6ad9f0;
constexpr int lastFogLevel = 255;
constexpr uintptr_t viewportAddress = 0x6addf0;

struct Viewport_ {
    float yOffset;
    float yScale;
    float xOffset;
    float xScale;
};

static_assert(sizeof(Viewport_) == 16);

constexpr uintptr_t colorTablePointerAddress = 0x6ade00;
constexpr uintptr_t boundTextureAddress = 0x6b08d8;
constexpr uintptr_t menuManagerPointerAddress = 0x6e5610;
constexpr uintptr_t tileNamesPointerAddress = 0x82f4a8;
constexpr int gameFaction = 0x44;
constexpr int factionCount = 3;
constexpr int menuWidgetX = 4;
constexpr int menuWidgetY = 8;
constexpr int menuWidgetWidth = 0xc;
constexpr int menuWidgetHeight = 0x10;
constexpr int menuWidgetAlpha = 0x14;
constexpr int menuWidgetClickSoundIndex = 0x20;
constexpr int menuWidgetHoverSoundIndex = 0x24;
constexpr int hoverSoundIndex = 1;
constexpr int clickSoundIndex = 5;
constexpr int setAreaSlot = 4;
constexpr int areaFromContent = -1;

using SetAreaFunction = void(__thiscall *)(void *widget, int x, int y, int width, int height);

constexpr int checkboxBytes = 0x50;
constexpr int sliderBytes = 0x5c;
constexpr int choiceRowBytes = 0x60;
constexpr int optionWidgetLabel = 0x34;
constexpr int optionWidgetValue = optionWidgetLabel;
constexpr gc::Field_<const char *> optionWidgetLabelText{.offset = 0x38};
constexpr int labelOnLeft = 0;
constexpr int sliderFont = 0x44;
constexpr int sliderBarImage = 0x48;
constexpr int sliderButtonImage = 0x4c;
constexpr int sliderMinValue = 0x50;
constexpr int sliderMaxValue = 0x54;
constexpr int sliderValueType = 0x58;
constexpr int floatValueType = 1;
constexpr int intValueType = 2;
constexpr int textWidgetBytes = 0x64;
constexpr int pictureWidgetBytes = 0x58;
constexpr int textLeftMiddle = 8;
constexpr int movieWidgetPlayer = 0x34;
constexpr int listItemCount = 0x48;
constexpr int listIsSelectable = 0x6c;
constexpr int listPassesClicks = 0x6d;
constexpr int listFirstShownItem = 0x70;
constexpr int listShownItemCount = 0x74;
constexpr int dialogFirstNode = 0;
constexpr int textureWidth = 0x10;
constexpr int textureHeight = 0x14;
constexpr int textureUScale = 0x18;
constexpr int textureVScale = 0x1c;
constexpr int textureIsOffscreenSurface = 0x20;
constexpr gc::Field_<const char *> textureName{.offset = 0x2c};
constexpr int textureNext = 0x34;
constexpr int textureDeviceTexture = 0x3c;
constexpr gc::Field_<IDirectDrawSurface7 *> deviceTextureSurface{.offset = 0x3c};
constexpr int terrainTileCount = 0;
constexpr gc::Field_<const uint8_t *> terrainTileGrid{.offset = 4};
constexpr gc::Field_<const uint8_t *> terrainCloudMap{.offset = 0xc};
constexpr gc::Field_<uint8_t *> terrainHeightmap{.offset = 0x10};
constexpr int terrainBumpTexture = 0x14;
constexpr gc::Field_<void *const *> terrainTileTextures{.offset = 0x18};
constexpr int terrainCloudOffset = 0x28;
constexpr int terrainIsLevel9Walk = 0x30;
constexpr gc::Field_<const uint8_t> terrainAddedLight{.offset = 0x34};
constexpr const char *bumpTextureSuffix = "BUMPMAP.TGA";
constexpr int mapSideCells = 512;
constexpr int mapCellBytes = 4;
constexpr int cellHeight = 0;
constexpr int cellRed = 1;
constexpr float mapCellM = 12.5f;
constexpr int mapCellCount = mapSideCells * mapSideCells;
constexpr int heightmapBytes = mapCellCount * mapCellBytes;
constexpr int cloudMapSideCells = 128;
constexpr int cloudMapMask = cloudMapSideCells - 1;
constexpr int cloudEntryCount = cloudMapSideCells * cloudMapSideCells;
constexpr int cloudStepShift = 8;
constexpr int cloudFractionMask = 0xff;
constexpr int cloudStepsPerCell = 1 << cloudStepShift;
constexpr int tileGridSideTiles = 128;
constexpr int tileSideCells = 4;
constexpr int tileLevel = 2;
constexpr float tileM = 50.0f;
constexpr int tileIndexMask = 0x3f;
constexpr int maxTileIndexes = tileIndexMask + 1;
constexpr int tileTurnShift = 6;
constexpr int addedLightSideCells = 128;
constexpr int addedLightMask = addedLightSideCells - 1;
constexpr int addedLightEntryBytes = 4;
constexpr int vertexCellX = 0x84;
constexpr int vertexCellY = 0x88;
constexpr int viewCamera = 0x458;
constexpr gc::Field_<const float> viewModelMatrix{.offset = 0x4b4};
constexpr gc::Field_<const float> viewWorldToClip{.offset = 0x4f4};
constexpr gc::Field_<const uint8_t *> shadowVertices{.offset = 0x24};
constexpr int shadowVertexBytes = 12;
constexpr int partPolygonCount = 0x10;
constexpr gc::Field_<const uint8_t *> partPolygons{.offset = 0x18};
constexpr int polygonBytes = 8;
constexpr gc::Field_<const uint8_t *> polygonCorners{.offset = 0};
constexpr int polygonCornerCount = 6;
constexpr int cornerBytes = 8;
constexpr int cornerVertexIndex = 0;
constexpr int textureBindSlot = 1;

struct Terrain_ {
    std::byte gap1[0xc];
    const uint8_t *cloudMap;
    uint8_t *heightmap;
    std::byte gap2[0x14];
    int cloudOffset;
};

static_assert(offsetof(Terrain_, cloudMap) == terrainCloudMap.offset);
static_assert(offsetof(Terrain_, heightmap) == terrainHeightmap.offset);
static_assert(offsetof(Terrain_, cloudOffset) == terrainCloudOffset);

using BindTextureFunction = void(__thiscall *)(void *texture);

inline int findCloudLevel(const uint8_t *cloudMap, int offset, int x, int y) {
    uint32_t pos = static_cast<uint32_t>(x) * cloudStepsPerCell + static_cast<uint32_t>(offset);
    int column = static_cast<int>((pos >> cloudStepShift) & cloudMapMask);
    int nextColumn = (column + 1) & cloudMapMask;
    int rowIndex = y & cloudMapMask;
    int rowStart = rowIndex * cloudMapSideCells;
    const uint8_t *row = &cloudMap[rowStart];
    int level = row[column];

    int fraction = static_cast<int>(pos & cloudFractionMask);
    int change = (row[nextColumn] - level) * fraction;
    int cloudLevel = level + floorDivide(change, cloudStepsPerCell);
    return cloudLevel;
}


inline const uint8_t *findAddedLight(const uint8_t *table, int x, int y) {
    int row = x & addedLightMask;
    int column = y & addedLightMask;
    int entryIndex = row * addedLightSideCells + column;
    int byteIndex = entryIndex * addedLightEntryBytes;
    const uint8_t *light = &table[byteIndex];
    return light;
}


inline void bindTexture(void *texture) {
    gc::readMethod<BindTextureFunction>(texture, textureBindSlot)(texture);
}

constexpr int fontImage = 0;
constexpr int fontGlyphHeight = 4;
constexpr int fontSpaceWidth = 8;
constexpr int fontGlyphIndexes = 0xa;
constexpr int fontSourceCorners = 0x20c;
constexpr int fontGlyphSizes = 0xa0c;
constexpr int fontLetterSpacing = 0x120c;
constexpr int glyphIndexBytes = 2;
constexpr int glyphPairBytes = 8;
constexpr int pairSecondInt = 4;
constexpr int imageRed = 0;
constexpr int imageGreen = 4;
constexpr int imageBlue = 8;
constexpr int imageTexture = 0x10;
constexpr int imageWidth = 0x14;
constexpr int imageHeight = 0x18;
constexpr int imageIsCopiedAtOnce = 0x1c;
constexpr int lastLayer = 1;
constexpr int itemTexture = 0;
constexpr int itemX = 4;
constexpr int itemY = 8;
constexpr int itemWidth = 0xc;
constexpr int itemHeight = 0x10;
constexpr int itemSourceX = 0x14;
constexpr int itemSourceY = 0x18;
constexpr int modelStartAnimationSlot = 2;

using StartAnimationFunction = void(__thiscall *)(void *model, const gc::GameString_ *Name);

constexpr int modelAnimationTime = 8;
constexpr int modelEffects = 0x18;
constexpr int modelPartCount = 0x28;
constexpr gc::Field_<void *const *> modelParts{.offset = 0x30};
constexpr gc::Field_<const float> modelPosition{.offset = 0x70};
constexpr int effectNodeAnimation = 0x14;
constexpr int effectNodeNext = 0x24;
constexpr int noAnimation = -1;
constexpr int modelVtableSlotCount = 12;
constexpr int modelDrawSlot = 1;

struct Image2d_ {
    std::byte gap1[0x10];
    const void *texture;
    std::byte gap2[8];
    uint8_t isCopiedAtOnce;
};

struct Model_ {
    std::byte gap1[0x70];
    float x;
    float height;
    float y;
};

static_assert(offsetof(Image2d_, texture) == imageTexture);
static_assert(offsetof(Image2d_, isCopiedAtOnce) == imageIsCopiedAtOnce);
static_assert(offsetof(Model_, x) == modelPosition.offset);

inline void setWidgetArea(void *widget, int x, int y, int width, int height) {
    gc::readMethod<SetAreaFunction>(widget, setAreaSlot)(widget, x, y, width, height);
}


inline void startAnimation(void *model, const gc::GameString_ *Name) {
    gc::readMethod<StartAnimationFunction>(model, modelStartAnimationSlot)(model, Name);
}


inline void addChoice(void *row, const char *text, int value) {
    reinterpret_cast<AddChoiceFunction>(addChoiceAddress)(row, text, value);
}


inline void addDialogWidget(void *dialog, void *widget) {
    reinterpret_cast<AddDialogWidgetFunction>(addDialogWidgetAddress)(dialog, widget);
}


inline void addListItem(void *list, void *widget, int value) {
    reinterpret_cast<AddListItemFunction>(addListItemAddress)(list, widget, value);
}


inline void bindFloatSlider(void *slider, void *valueSlot) {
    reinterpret_cast<BindSliderFunction>(bindFloatSliderAddress)(slider, valueSlot);
}


inline void bindWholeSlider(void *slider, void *valueSlot) {
    reinterpret_cast<BindSliderFunction>(bindWholeSliderAddress)(slider, valueSlot);
}


inline void clearList(void *list) {
    reinterpret_cast<ClearListFunction>(clearListAddress)(list);
}


inline void *constructCheckbox(void *widget, int flag) {
    void *checkbox =
        reinterpret_cast<ConstructOptionWidgetFunction>(constructCheckboxAddress)(widget, flag);
    return checkbox;
}


inline void *constructChoiceRow(void *widget, int flag) {
    void *choiceRow =
        reinterpret_cast<ConstructOptionWidgetFunction>(constructChoiceRowAddress)(widget, flag);
    return choiceRow;
}


inline void *constructPicture(void *picture) {
    void *pictureWidget =
        reinterpret_cast<ConstructPictureFunction>(constructPictureAddress)(picture);
    return pictureWidget;
}


inline void *constructSlider(void *widget, int flag) {
    void *slider =
        reinterpret_cast<ConstructOptionWidgetFunction>(constructSliderAddress)(widget, flag);
    return slider;
}


inline void *constructText(void *widget, int flags) {
    void *textWidget =
        reinterpret_cast<ConstructTextFunction>(constructTextAddress)(widget, flags);
    return textWidget;
}


inline void drawText(void *font, int *xSlot, int *ySlot, const char *text, float alpha) {
    reinterpret_cast<DrawTextFunction>(drawTextAddress)(font, xSlot, ySlot, text, alpha);
}


inline void *findMenuFont(void *manager, const char *name) {
    void *font = reinterpret_cast<FindMenuFontFunction>(findMenuFontAddress)(manager, name);
    return font;
}


inline void freeImagePixels(GameImage_ *Image) {
    reinterpret_cast<FreeImagePixelsFunction>(freeImagePixelsAddress)(Image);
}


inline GameImage_ *loadRgbaImage(const char *path) {
    GameImage_ *Image = reinterpret_cast<LoadImageFunction>(loadRgbaImageAddress)(path);
    return Image;
}


inline GameImage_ *loadRgbImage(const char *path) {
    GameImage_ *Image = reinterpret_cast<LoadImageFunction>(loadRgbImageAddress)(path);
    return Image;
}


inline void *loadTexture(const char *fileName,
                         uint32_t firstFlag,
                         uint32_t secondFlag,
                         uint32_t thirdFlag,
                         uint32_t fourthFlag,
                         uint32_t fifthFlag) {

    gc::GameString_ Name;
    gc::makeGameString(Name, fileName);
    void *texture = reinterpret_cast<LoadTextureFunction>(loadTextureAddress)(
        &Name, firstFlag, secondFlag, thirdFlag, fourthFlag, fifthFlag);
    gc::freeGameString(Name);
    return texture;
}


inline void drawMovie(void *movie) {
    reinterpret_cast<MovieDrawFunction>(movieDrawAddress)(movie);
}


inline void loadMovie(void *movie, const char *name) {
    reinterpret_cast<MovieLoadFunction>(movieLoadAddress)(movie, name, 0, 0);
}


inline void queueImage(void *image,
                       int x,
                       int y,
                       int width,
                       int height,
                       int sourceX,
                       int sourceY,
                       float alpha,
                       int layer) {

    reinterpret_cast<QueueImageFunction>(queueImageAddress)(image, x, y, width, height, sourceX,
                                                            sourceY, alpha, layer);
}


inline void reloadTexture(void *texture) {
    reinterpret_cast<ReloadTextureFunction>(reloadTextureAddress)(texture);
}


inline const void *getChangeDialogHandler() {
    auto handler = reinterpret_cast<const void *>(changeDialogAddress);
    return handler;
}


inline void setClick(void *widget, const void *handler, char *command) {
    reinterpret_cast<SetClickFunction>(setClickAddress)(widget, handler, command);
}


inline void setImageAlpha(void *image, float alpha) {
    reinterpret_cast<SetImageAlphaFunction>(setImageAlphaAddress)(image, alpha);
}


inline void setItemHeight(void *list, int height) {
    reinterpret_cast<SetItemHeightFunction>(setItemHeightAddress)(list, height);
}


inline void setLabel(void *label, const char *text) {
    reinterpret_cast<SetLabelFunction>(setLabelAddress)(label, text);
}


inline void setPictureImage(void *picture,
                            const char *name,
                            bool isFullPath,
                            bool isFactionColor) {

    auto setImage = reinterpret_cast<SetPictureImageFunction>(setPictureImageAddress);
    setImage(picture, name, static_cast<uint8_t>(isFullPath),
             static_cast<uint8_t>(isFactionColor));
}


inline void setText(void *widget, const char *text) {
    reinterpret_cast<SetTextFunction>(setTextAddress)(widget, text);
}


inline void setTextFont(void *widget, const char *fontFile) {
    reinterpret_cast<SetTextFontFunction>(setTextFontAddress)(widget, fontFile);
}


inline int getTextWidth(void *font, const char *text) {
    int width = reinterpret_cast<TextWidthFunction>(textWidthAddress)(font, text);
    return width;
}


inline void **getBoundTextureSlot() {
    auto textureSlot = reinterpret_cast<void **>(boundTextureAddress);
    return textureSlot;
}


inline const float *getCameraMatrix() {
    auto matrix = reinterpret_cast<const float *>(cameraMatrixAddress);
    return matrix;
}


inline float readCloudlessLevel() {
    float level = gc::readGlobal<float>(cloudlessLevelAddress);
    return level;
}


inline const uint8_t *readColorTable() {
    const uint8_t *table = gc::readGlobal<const uint8_t *>(colorTablePointerAddress);
    return table;
}


inline double readDepthScale() {
    double scale = gc::readGlobal<double>(depthScaleAddress);
    return scale;
}


inline float readFogScale() {
    float scale = gc::readGlobal<float>(fogScaleAddress);
    return scale;
}


inline const uint32_t *getFogTable() {
    auto fogColors = reinterpret_cast<const uint32_t *>(fogTableAddress);
    return fogColors;
}


inline void *readGameOptions() {
    void *options = gc::readGlobal<void *>(gameOptionsPointerAddress);
    return options;
}


inline int readGridMask() {
    int mask = gc::readGlobal<int>(gridMaskAddress);
    return mask;
}


inline int readGridShift() {
    int shift = gc::readGlobal<int>(gridShiftAddress);
    return shift;
}


inline int readMapMask() {
    int mask = gc::readGlobal<int>(mapMaskAddress);
    return mask;
}


inline int readMapShift() {
    int shift = gc::readGlobal<int>(mapShiftAddress);
    return shift;
}


inline void *readMenuCopy() {
    void *menuCopy = gc::readGlobal<void *>(menuCopyPointerAddress);
    return menuCopy;
}


inline void *readMenuManager() {
    void *manager = gc::readGlobal<void *>(menuManagerPointerAddress);
    return manager;
}


inline float readTextureUScale() {
    float scale = gc::readGlobal<float>(textureUScaleAddress);
    return scale;
}


inline float readTextureVScale() {
    float scale = gc::readGlobal<float>(textureVScaleAddress);
    return scale;
}


inline const gc::GameString_ *readTileNames() {
    auto TileNames = gc::readGlobal<const gc::GameString_ *>(tileNamesPointerAddress);
    return TileNames;
}


inline Viewport_ readViewport() {
    auto Viewport = gc::readGlobal<Viewport_>(viewportAddress);
    return Viewport;
}

}
