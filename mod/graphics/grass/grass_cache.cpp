// Ground cache of the grass blocks: a fixed pool holds the caches, and a map-wide table gives the
// cache slot of each block. Once every slot is taken, a new block is given the slot that went
// unused the longest. When the current frame uses every slot, as at grass ranges longer than the
// default 880 m, the remaining blocks are built uncached.

#include <cstdint>
#include <cstring>
#include <span>

#include "grass_cache.h"
#include "gc_path_search.h"
#include "fast_math.h"

using namespace std;

namespace {

// Slots of the pool, more than the roughly 850 blocks in view at the default 880 m range.
constexpr int maxCachedBlocks = 1024;
constexpr int noSlot = -1;        // slot index returned when the current frame uses every slot
constexpr int cellsPerBlock = squared(grass::blockSideCells);
constexpr int mapSideBlocks = static_cast<int>(gc::mapSideM / grass::blockSideM);
// The block table covers the whole map only when its side is a whole number of blocks.
static_assert(mapSideBlocks * grass::blockSideM == gc::mapSideM, "blocks per map side");

// Block table and frame counters of the slot pool.
struct SlotPool_ {
    // Slot index + 1 of each block, by block y then block x; 0, as in the zeroed table, for none.
    int16_t blocksSlotNumber[mapSideBlocks][mapSideBlocks] = {};
    int usedCount = 0;               // slots taken since the most recent ground change
    unsigned frameNumber = 0;        // frames started by `grass::startCacheFrame`
    int groundVersion = 0;           // ground version of the cached values
};

constinit SlotPool_ SlotPool;
// The slots of the pool; a slot index is an index into `Caches`.
constinit grass::BlockCache_ Caches[maxCachedBlocks] = {};
// Ground data of the cells of each slot, which `Caches[i].grounds` points to.
constinit grass::CellGrounds CachedGrounds[maxCachedBlocks][cellsPerBlock] = {};


// `takeSlot` returns a slot of `Pool` for a new block: the next one untaken since the most recent
// ground change, else the longest unused of `Slots`, cleared from its block, else `noSlot`.
int takeSlot(SlotPool_ &Pool, span<const grass::BlockCache_, maxCachedBlocks> Slots) {
    if (Pool.usedCount < maxCachedBlocks) {
        int newIndex = Pool.usedCount;
        Pool.usedCount++;
        return newIndex;
    }
    // A slot given out in the current frame is skipped, so that no two blocks share a cache.
    int oldestIndex = noSlot;
    for (int i = 0; i < maxCachedBlocks; i++) {
        bool isInUse = Slots[i].usedFrameNumber == Pool.frameNumber;
        bool isOlder =
            oldestIndex == noSlot || Slots[i].usedFrameNumber < Slots[oldestIndex].usedFrameNumber;
        if (!isInUse && isOlder)
            oldestIndex = i;
    }
    if (oldestIndex != noSlot)
        Pool.blocksSlotNumber[Slots[oldestIndex].blockY][Slots[oldestIndex].blockX] = 0;
    return oldestIndex;
}

}        // --------------------- END namespace ---------------------


// `grass::startCacheFrame` counts the frame and, after a ground change, clears the block table
// and takes back every slot. The entries of a slot are cleared when a block takes it.
void grass::startCacheFrame(int version) {
    SlotPool.frameNumber++;
    if (version == SlotPool.groundVersion)
        return;

    memset(SlotPool.blocksSlotNumber, 0, sizeof SlotPool.blocksSlotNumber);
    SlotPool.usedCount = 0;
    SlotPool.groundVersion = version;
}


// `grass::findBlockCache` looks up the slot of the block in the block table, and gives the block
// a new slot with cleared entries when it has none.
grass::BlockCache_ *grass::findBlockCache(int blockX, int blockY) {
    bool isInsideX = blockX >= 0 && blockX < mapSideBlocks;
    bool isInsideY = blockY >= 0 && blockY < mapSideBlocks;
    if (!isInsideX || !isInsideY)
        return nullptr;

    int16_t *slotNumberField = &SlotPool.blocksSlotNumber[blockY][blockX];
    if (*slotNumberField != 0) {
        int slotIndex = *slotNumberField - 1;
        Caches[slotIndex].usedFrameNumber = SlotPool.frameNumber;
        return &Caches[slotIndex];
    }
    int slotIndex = takeSlot(SlotPool, Caches);
    if (slotIndex == noSlot)
        return nullptr;

    Caches[slotIndex].blockX = blockX;
    Caches[slotIndex].blockY = blockY;
    Caches[slotIndex].usedFrameNumber = SlotPool.frameNumber;
    Caches[slotIndex].grounds = CachedGrounds[slotIndex];

    // The slot can still hold the entries of another block, or of the ground before a change.
    for (grass::CellGrounds &Candidates : CachedGrounds[slotIndex]) {
        for (grass::CandidateGround_ &Candidate : Candidates) {
            Candidate.densityFraction = grass::unknownDensityFraction;
        }
    }
    *slotNumberField = static_cast<int16_t>(slotIndex + 1);
    return &Caches[slotIndex];
}
