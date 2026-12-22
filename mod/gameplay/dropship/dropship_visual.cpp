// Client side of the dropship call: the visual of a called dropship lands and does not take off
// again. A hook on the visual update holds the visual time and model poses after touchdown,
// stops the dust effects, fades out the engine sound, and removes the visual once the dropship
// is destroyed. It also notes the downwash of each landing or departing dropship, from which the
// grass bends outward, and the ship models, which the fog of war draws at full light.
//
// Under each landed dropship stands a `building_cc_dropship` entity, which gives the dropship
// its hit points (see `dropship.h`). A second hook hides the model of that building. A third
// hook keeps a destroyed landed dropship from leaving a wreck: as no Order or Phoenix version of
// the building exists, every destroyed called dropship would otherwise leave the Crayven wreck.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <windows.h>
#include <dsound.h>

#include "mod.h"
#include "graphics.h"
#include "dropship.h"
#include "gc_drawing.h"
#include "gc_sound.h"
#include "gc_application.h"
#include "gc_dropships.h"
#include "gc_sessions.h"
#include "gc_entities.h"
#include "fast_math.h"

using namespace std;

namespace {

// Time into the ground animation `WALK` when the ship stands on its pads; estimated in game.
constexpr float landingPoseSec = 2.0f;
constexpr float groundHoldSec =
    gc::dropshipVisualTouchdownSec + landingPoseSec;        // held visual time
// Guessed time of low flight at touchdown and takeoff (TODO: confirm, docs/game/dropships.md).
constexpr float downwashRampSec = 2.0f;
// The engine fade starts `engineFadeDelaySec` after touchdown on the game clock.
constexpr float engineFadeDelaySec = 2.0f;
constexpr float engineFadeSec = 5.0f;
constexpr float volumePerDecade = 2000.0f;        // DirectSound volume is in 1/100 dB
constexpr int maxFadingDropships = 32;

// Dropship visual with a fading engine sound, and its touchdown time.
struct EngineFade_ {
    const void *visual;         // `nullptr` for an unused entry
    double touchdownSec;        // game clock time, because the visual time stops at the hold
};

// Original game functions that the hooks of this file replace.
struct Originals_ {
    gc::SpecialObjectUpdateFunction dropshipVisualUpdate = nullptr;
    gc::ClientModelCreateFunction clientModelCreate = nullptr;
    gc::ClientEntityDeathFunction clientEntityDeath = nullptr;
};

constinit Originals_ Orig;
constinit EngineFade_ EngineFades[maxFadingDropships] = {};

// Mod config, and the game vtable copies of `copyVtableWithSlot`, made at their first use.
constinit const settings::ModConfig_ *VisualConfig = nullptr;
constinit void **SilentEmitterVtable = nullptr;        // emitter vtable that plays no sound
constinit void **NoDrawModelVtable = nullptr;          // model vtable that draws nothing


// `holdModelAnimation` sets the animation times of a model and its parts past `landingPoseSec`
// back to it, so that the ground animation does not go on to its final pose in the air.
void holdModelAnimation(void *model) {
    if (gc::readFloat(model, gc::modelAnimationTime) > landingPoseSec)
        gc::writeFloat(model, gc::modelAnimationTime, landingPoseSec);
    int count = gc::readInt(model, gc::modelPartCount);
    void *const *parts = gc::readPointer(model, gc::modelParts);
    for (int i = 0; i < count; i++) {
        holdModelAnimation(parts[i]);
    }
}


// `detachModelEffects` detaches every particle effect of a model and its parts from its
// animation. While the animation time is held, an effect could otherwise emit in every frame.
void detachModelEffects(void *model) {
    void *node = gc::readPointer(model, gc::modelEffects);
    while (node) {
        gc::writeInt(node, gc::effectNodeAnimation, gc::noAnimation);
        node = gc::readPointer(node, gc::effectNodeNext);
    }
    int count = gc::readInt(model, gc::modelPartCount);
    void *const *parts = gc::readPointer(model, gc::modelParts);
    for (int i = 0; i < count; i++) {
        detachModelEffects(parts[i]);
    }
}


// `findEngineChannel` returns the sound channel that plays the engine sound for an emitter,
// or `nullptr` when there is none, or when the sound manager has no device.
void *findEngineChannel(const void *emitter) {
    const void *manager = gc::readSoundManager();
    if (!manager || !gc::readPointer(manager, gc::soundManagerDevice))
        return nullptr;
    if (gc::readU16(manager, gc::soundManagerSoundCount) <= gc::engineSoundNumber)
        return nullptr;
    void *const *sounds = gc::readPointer(manager, gc::soundManagerSounds);
    const void *sound = sounds[gc::engineSoundNumber];
    if (!sound)
        return nullptr;
    uint8_t *channels = gc::readPointer(sound, gc::soundChannels);
    int count = gc::readByte(sound, gc::soundChannelCount);
    for (int i = 0; i < count; i++) {
        void *channel = &channels[i * gc::channelSize];
        if (gc::readPointer(channel, gc::channelEmitter) == emitter)
            return channel;
    }
    return nullptr;
}


// `copyVtableWithSlot` copies a game vtable into the game heap and replaces one slot. The copy is
// never freed, and stays valid across module reloads, as its memory and slots belong to the game.
void **copyVtableWithSlot(uintptr_t vtableAddress,
                          int slotCount,
                          int slotIndex,
                          uintptr_t functionAddress) {

    int byteCount = slotCount * static_cast<int>(sizeof(void *));
    auto vtable = static_cast<void **>(gc::allocateMemory(byteCount));
    memcpy(static_cast<void *>(vtable), reinterpret_cast<const void *>(vtableAddress),
           static_cast<size_t>(byteCount));
    vtable[slotIndex] = reinterpret_cast<void *>(functionAddress);
    return vtable;
}


// `updateEngineFade` returns the entry in `Fades` of `visual`, else the unused entry with the
// highest index or the first, and sets the touchdown time of a new entry or at touchdown.
EngineFade_ *updateEngineFade(const void *visual,
                              float visualSec,
                              bool isTouchdown,
                              double clockSec,
                              span<EngineFade_, maxFadingDropships> Fades) {

    EngineFade_ *ChosenFade = &Fades[0];
    for (EngineFade_ &Fade : Fades) {
        if (Fade.visual == visual) {
            if (!isTouchdown)
                return &Fade;
            ChosenFade = &Fade;
            break;
        }
        if (!Fade.visual)
            ChosenFade = &Fade;
    }
    // The visual time gives the touchdown time also for a visual first seen after touchdown.
    ChosenFade->visual = visual;
    ChosenFade->touchdownSec = clockSec - (visualSec - gc::dropshipVisualTouchdownSec);
    return ChosenFade;
}


// `forgetEngineFade` marks the entry in `Fades` of a removed visual as unused, so that its
// touchdown time is not read for a later visual at the same address.
void forgetEngineFade(const void *visual, span<EngineFade_, maxFadingDropships> Fades) {
    for (EngineFade_ &Fade : Fades) {
        if (Fade.visual == visual)
            Fade.visual = nullptr;
    }
}


// `fadeEngineSound` lowers the engine sound of a landed dropship over `engineFadeSec`, from the
// game volume of each frame (TODO: confirm), then stops it with the soundless `silentVtable`.
void fadeEngineSound(void *visual,
                     float visualSec,
                     bool isTouchdown,
                     span<EngineFade_, maxFadingDropships> Fades,
                     void **&silentVtable) {

    // An emitter with another vtable is already silent, or of a class this fade does not know.
    void *emitter = gc::getFieldAddress(visual, gc::dropshipVisualEmitter);
    if (!gc::hasVtable(emitter, gc::emitterVtableAddress))
        return;
    double clockSec = gc::readGameClockSec();
    EngineFade_ *Fade = updateEngineFade(visual, visualSec, isTouchdown, clockSec, Fades);
    double elapsedSec = clockSec - Fade->touchdownSec - engineFadeDelaySec;
    float progress = static_cast<float>(elapsedSec) / engineFadeSec;
    if (progress <= 0.0f)
        return;

    // The silent vtable keeps the sound manager from playing the emitter in later frames.
    if (progress >= 1.0f) {
        gc::stopEmitter(emitter);
        if (!silentVtable)
            silentVtable = copyVtableWithSlot(gc::emitterVtableAddress, gc::emitterSlotCount,
                                              gc::emitterSoundSlot, gc::noSoundFunctionAddress);
        gc::writePointer(emitter, 0, static_cast<void *>(silentVtable));
        Fade->visual = nullptr;
        return;
    }
    void *channel = findEngineChannel(emitter);
    if (!channel)
        return;
    IDirectSoundBuffer *Buffer = gc::readPointer(channel, gc::channelBuffer);
    LONG volume;
    if (FAILED(Buffer->GetVolume(&volume)))
        return;

    // Amplitude factor `1 - progress` = 20 * log10(1 - progress) dB, in 1/100 dB.
    LONG attenuation = static_cast<LONG>(volumePerDecade * log10(1.0f - progress));
    LONG fadedVolume = volume + attenuation;
    Buffer->SetVolume(max<LONG>(fadedVolume, DSBVOLUME_MIN));
}


// `noteMovingVisual` notes, for a kept visual, the ship models that the fog of war draws at full
// light, and the downwash for the grass at visual time `visualSec`. Returns `isKept`.
bool noteMovingVisual(const void *visual,
                      bool isKept,
                      float visualSec,
                      const settings::ModConfig_ &Config) {

    if (!isKept)
        return false;
    const void *model = gc::readPointer(visual, gc::dropshipVisualModel);
    const void *shadowModel = gc::readPointer(visual, gc::dropshipVisualShadowModel);
    fog::noteMovingDropshipModels(model, shadowModel);

    // The downwash ramps up to `dropship_downwash` before touchdown, and down after takeoff.
    float landingSec = visualSec - gc::dropshipVisualTouchdownSec + downwashRampSec;
    float takeoffSec = gc::dropshipVisualTakeoffSec + downwashRampSec - visualSec;
    float landingFraction = landingSec / downwashRampSec;
    float takeoffFraction = takeoffSec / downwashRampSec;
    float rampFraction = clamp(min(landingFraction, takeoffFraction), 0.0f, 1.0f);
    float strength = rampFraction * Config.dropshipDownwashPercent / percentPerWhole;
    const float *position = gc::getFieldAddress(model, gc::modelPosition);
    grass::noteDownwash(visual, position[0], position[2], strength);
    return true;
}


// `hookDropshipVisualUpdate` runs the game update of a dropship visual, and holds a called
// dropship on the ground until it is destroyed. Returns false to make the game remove the visual.
bool __thiscall hookDropshipVisualUpdate(void *visual) {
    bool wasDescending = gc::readByte(visual, gc::dropshipVisualState) == 0;
    bool isKept = Orig.dropshipVisualUpdate(visual);
    float visualSec = gc::readFloat(visual, gc::dropshipVisualAgeSec);
    if (visualSec < gc::dropshipVisualTouchdownSec)
        return noteMovingVisual(visual, isKept, visualSec, *VisualConfig);
    void *dropship = drop::findCalledServerShip(gc::readU16(visual, gc::specialObjectId));
    if (!dropship)
        return noteMovingVisual(visual, isKept, visualSec, *VisualConfig);

    // The visual of a destroyed dropship is removed with its server object.
    float timer = gc::readFloat(dropship, gc::serverDropshipTimer);
    if (timer == drop::destroyedMark) {
        gc::writeFloat(dropship, gc::serverDropshipTimer, drop::removedMark);
        forgetEngineFade(visual, EngineFades);
        return false;
    }
    // Touchdown time: the final update that starts with the visual still descending.
    fadeEngineSound(visual, visualSec, wasDescending, EngineFades, SilentEmitterVtable);
    if (visualSec <= groundHoldSec)
        return noteMovingVisual(visual, isKept, visualSec, *VisualConfig);

    // Touchdown mark: the server hook creates the landed dropship; no lower mark is replaced.
    if (timer > drop::touchdownMark)
        gc::writeFloat(dropship, gc::serverDropshipTimer, drop::touchdownMark);

    // A held dropship is not noted as moving, so that the fog of war shades it.
    gc::writeFloat(visual, gc::dropshipVisualAgeSec, groundHoldSec);
    void *model = gc::readPointer(visual, gc::dropshipVisualModel);
    void *shadowModel = gc::readPointer(visual, gc::dropshipVisualShadowModel);
    holdModelAnimation(model);
    holdModelAnimation(shadowModel);
    detachModelEffects(model);
    detachModelEffects(shadowModel);
    return isKept;
}


// `hookClientModelCreate` hides the model of the building under each landed dropship. The
// building has the ship size, takes the hits, and shows the health bar; the visual shows the ship.
bool __thiscall hookClientModelCreate(void *entity) {
    bool hasModel = Orig.clientModelCreate(entity);
    if (!hasModel)
        return false;
    const void *type = gc::readPointer(entity, gc::clientEntityType);
    const float *position = gc::getFieldAddress(entity, gc::clientEntityShownPosition);
    if (!drop::isLanded(type, position))
        return true;

    // A model of another class would call the wrong functions through the copied vtable.
    void *model = gc::readPointer(entity, gc::clientEntityModel);
    if (!gc::hasVtable(model, gc::modelVtableAddress)) {
        mod::writeLog("dropship: call: building model of an unknown class is not hidden");
        return true;
    }
    // The visibility byte is left set, because the mouse pick reads it.
    if (!NoDrawModelVtable)
        NoDrawModelVtable = copyVtableWithSlot(gc::modelVtableAddress, gc::modelVtableSlotCount,
                                               gc::modelDrawSlot, gc::noDrawFunctionAddress);
    gc::writePointer(model, 0, static_cast<void *>(NoDrawModelVtable));
    mod::writeLog("dropship: call: building model under the dropship at (%.1f, %.1f) hidden",
                  position[0], position[2]);
    return true;
}


// `hookClientEntityDeath` runs `CL_Session::EntityDeath` (0x4a3ea0), and keeps a landed dropship
// from leaving a wreck by hiding the wreck names of its shared type during the call.
void __thiscall hookClientEntityDeath(void *session, void *entity, const float *position) {
    void *type = gc::readPointer(entity, gc::clientEntityType);
    const float *shownPosition = gc::getFieldAddress(entity, gc::clientEntityShownPosition);
    if (!drop::isLanded(type, shownPosition)) {
        Orig.clientEntityDeath(session, entity, position);
        return;
    }
    // At wreck count 0, the game death logs a missing wreck model and creates no wreck.
    int count = gc::readInt(type, gc::typeWreckModelCount);
    gc::writeInt(type, gc::typeWreckModelCount, 0);
    Orig.clientEntityDeath(session, entity, position);
    gc::writeInt(type, gc::typeWreckModelCount, count);
    mod::writeLog("dropship: call: dropship at (%.1f, %.1f) leaves no wreck", shownPosition[0],
                  shownPosition[2]);
}

}        // --------------------- END namespace ---------------------


// `drop::installVisualHooks` hooks the game update of dropship visuals, the client model creation,
// and the client entity death, and logs each failed hook.
void drop::installVisualHooks(api::InstallHookFunction installGameHook,
                              const settings::ModConfig_ &Config) {

    VisualConfig = &Config;
    Orig.dropshipVisualUpdate = mod::installTypedHook<&hookDropshipVisualUpdate>(
        installGameHook, gc::dropshipVisualUpdateAddress, gc::dropshipVisualUpdateStolenBytes);
    if (!Orig.dropshipVisualUpdate)
        mod::writeLog(
            "dropship: hook of the dropship visual update failed: called dropships take off");
    Orig.clientModelCreate = mod::installTypedHook<&hookClientModelCreate>(
        installGameHook, gc::clientModelCreateAddress, gc::clientModelCreateStolenBytes);
    if (!Orig.clientModelCreate)
        mod::writeLog("dropship: hook of the client model creation failed: the building under a "
                      "called dropship shows its model");
    Orig.clientEntityDeath = mod::installTypedHook<&hookClientEntityDeath>(
        installGameHook, gc::clientEntityDeathAddress, gc::clientEntityDeathStolenBytes);
    if (!Orig.clientEntityDeath)
        mod::writeLog("dropship: hook of the client entity death failed: destroyed called "
                      "dropships leave the Crayven dropship wreck");
}
