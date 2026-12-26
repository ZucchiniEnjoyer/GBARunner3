#include "common.h"
#include <string.h>
#include "Fat/ff.h"
#include "Fat/diskio.h"
#include "Fat/FsIpc.h"
#include "VirtualMachine/VMNestedIrq.h"
#include "cp15.h"
#include "Cpsr.h"
#include "SdCache.h"

#define SDC_PRELOAD_CHUNK_BLOCKS    16

typedef struct
{
    vu16 cacheBlock;
    vu32 romBlock;
} SdcFetch;

static SdcFetch sCurrentFetch;

[[gnu::section(".vramhi.bss")]]
void* sdc_romBlockToCacheBlock[SDC_ROM_BLOCK_COUNT];

/// @brief Base pointer to the active SD cache (1MB static buffer on DS, 10MB extended RAM on DSi).
static u8 (*sCacheBase)[SDC_BLOCK_SIZE];

/// @brief Total number of blocks in the active SD cache.
static u32 sTotalBlockCount;

/// @brief Random generator state for random cache replacement.
static u32 sRandomState;

/// @brief Maps sd cache blocks to rom blocks.
[[gnu::section(".ewram.bss")]]
static u16 sCacheBlockToRomBlock[SDC_MAX_BLOCK_COUNT];

/// @brief The number of usable blocks in the cache. This can be less than the
///        total number of cache blocks when some blocks are permanently loaded.
static u32 sBlockCount;

/// @brief Sequential free-slot watermark so empty slots are filled before any eviction.
static u32 sNextFreeBlock;

static bool sUsingExtendedRam;
static bool sClusterMapValid;

static u32 sTabuLevel;
static u32 sTabuBlocks[2];
vu32 gSdCacheIrqForbiddenRomBlockReplacementRange;

u32 gSdcMissCount;
u32 gSdcTotalBlockCount;
u32 gSdcUsedBlockCount;
u32 gSdcPreloadedBlockCount;
bool gSdcUsingExtendedRam;

[[gnu::section(".ewram.bss")]]
static DWORD sClusterTable[2048];

// temporarily
extern FIL gFile;

static bool isBlockTabu(u32 block)
{
    if (sTabuLevel >= 1 && block == sTabuBlocks[0])
    {
        return true;
    }
    if (sTabuLevel >= 2 && block == sTabuBlocks[1])
    {
        return true;
    }
    return false;
}

/// @brief Returns a cache block to replace.
/// @return The index of the cache block to replace.
static u32 getBlockToReplace(void)
{
    while (sNextFreeBlock < sBlockCount)
    {
        u32 block = sNextFreeBlock++;
        if (sCacheBlockToRomBlock[block] == SDC_ROM_BLOCK_INVALID && !isBlockTabu(block))
        {
            return block;
        }
    }

    while (true)
    {
        sRandomState = sRandomState * 1566083941u + 2531011u;
        u32 block = ((sRandomState >> 16) * sBlockCount) >> 16;
        if (!isBlockTabu(block))
        {
            return block;
        }
    }
}

static bool isCurrentlyFetching(void)
{
    return sCurrentFetch.cacheBlock != SDC_BLOCK_INVALID;
}

static void finishFetch(void)
{
    sCacheBlockToRomBlock[sCurrentFetch.cacheBlock] = sCurrentFetch.romBlock;
    sdc_romBlockToCacheBlock[sCurrentFetch.romBlock] = &sCacheBase[sCurrentFetch.cacheBlock][0];
    gSdcUsedBlockCount++;
    sCurrentFetch.romBlock = SDC_ROM_BLOCK_INVALID;
    sCurrentFetch.cacheBlock = SDC_BLOCK_INVALID;
    dc_drainWriteBuffer();
}

static u32 getSdSectorOfRomBlock(u32 romBlock)
{
    u32 romOffset = romBlock * SDC_BLOCK_SIZE;
    if (romOffset >= f_size(&gFile))
    {
        return 0;
    }

    FATFS* fs = gFile.obj.fs;
    u32* tbl = gFile.cltbl + 1;
    u32 csect = (UINT)(romOffset / 512 & (fs->csize - 1));
    u32 cshift = __builtin_ctz(fs->csize) + 9;
    u32 cl = (DWORD)(romOffset >> cshift);
    while (true)
    {
        u32 ncl = *tbl++;
        if (cl < ncl)
        {
            break;
        }
        cl -= ncl;
        tbl++;
    }
    u32 cluster = cl + *tbl - 2;
    u32 sector = fs->database + fs->csize * cluster;
    sector += csect;
    return sector;
}

static void fillOutOfBoundsCacheBlock(u32 romBlock, u32 cacheBlock)
{
    u32 romSize = f_size(&gFile);
    u32 powerOf2RomSize = romSize < 0x100000 ? 0x100000 : (1 << (32 - __builtin_clz(romSize - 1)));
    if (romBlock * SDC_BLOCK_SIZE < powerOf2RomSize)
    {
        memset(&sCacheBase[cacheBlock][0], 0xFF, SDC_BLOCK_SIZE);
    }
    else
    {
        for (u32 i = 0; i < SDC_BLOCK_SIZE; i += 4)
        {
            u32 address = romBlock * SDC_BLOCK_SIZE + i;
            u32 oobValue = (address >> 1) & 0xFFFF;
            *(u32 *)&sCacheBase[cacheBlock][i] = oobValue | ((oobValue + 1) << 16);
        }
    }

    sCacheBlockToRomBlock[cacheBlock] = romBlock;
    sdc_romBlockToCacheBlock[romBlock] = &sCacheBase[cacheBlock][0];
    gSdcUsedBlockCount++;
    dc_drainWriteBuffer();
}

/// @brief Loads a rom block to the given buffer.
/// @param romBlock Rom block index to load.
/// @param cacheBlock Target cache block index, or SDC_BLOCK_INVALID to pick one.
static void* loadRomBlock(u32 romBlock, u32 cacheBlock)
{
    u32 sector = getSdSectorOfRomBlock(romBlock);

    u32 irqs = fs_waitForCompletionOfCurrentTransaction(true);
    if (isCurrentlyFetching())
    {
        finishFetch();
    }

    void* currentCacheBlock = sdc_romBlockToCacheBlock[romBlock];
    if (currentCacheBlock)
    {
        arm_restoreIrqs(irqs);
        return currentCacheBlock;
    }

    if (cacheBlock == SDC_BLOCK_INVALID)
    {
        cacheBlock = getBlockToReplace();
        if ((arm_getCpsr() & 0x1F) == 0x12)
        {
            u32 forbiddenReplacementRange = gSdCacheIrqForbiddenRomBlockReplacementRange;
            if (forbiddenReplacementRange != 0)
            {
                u32 forbiddenReplacementRangeStart = forbiddenReplacementRange & 0xFFFF;
                u32 forbiddenReplacementRangeEnd = forbiddenReplacementRange >> 16;
                while (true)
                {
                    u32 oldRomBlock = sCacheBlockToRomBlock[cacheBlock];
                    if (oldRomBlock == SDC_ROM_BLOCK_INVALID ||
                        !(forbiddenReplacementRangeStart <= oldRomBlock && oldRomBlock < forbiddenReplacementRangeEnd))
                    {
                        break;
                    }
                    cacheBlock = getBlockToReplace();
                }
            }
        }
    }
    u32 oldRomBlock = sCacheBlockToRomBlock[cacheBlock];
    if (oldRomBlock != SDC_ROM_BLOCK_INVALID)
    {
        sdc_romBlockToCacheBlock[oldRomBlock] = NULL;
        sCacheBlockToRomBlock[cacheBlock] = SDC_ROM_BLOCK_INVALID;
        if (gSdcUsedBlockCount > 0)
        {
            gSdcUsedBlockCount--;
        }
    }

    FsWaitToken waitToken;
    if (sector != 0)
    {
        fs_readCacheAlignedSectorsAsync(
            gFile.obj.fs->pdrv == DEV_FAT ? FS_DEVICE_DLDI : FS_DEVICE_DSI_SD,
            &sCacheBase[cacheBlock][0], sector,
            SDC_BLOCK_SIZE / 512, &waitToken);
        sCurrentFetch.romBlock = romBlock;
        sCurrentFetch.cacheBlock = cacheBlock;
    }

    bool decreaseTabuLevel = false;
    if ((arm_getCpsr() & 0x1F) != 0x12 && sTabuLevel < 2)
    {
        sTabuBlocks[sTabuLevel++] = cacheBlock;
        decreaseTabuLevel = true;
    }

    arm_restoreIrqs(irqs);
    if (sector != 0)
    {
        irqs = fs_waitForCompletion(&waitToken, true);
        if (sCurrentFetch.romBlock == romBlock)
        {
            finishFetch();
        }
        arm_restoreIrqs(irqs);
    }
    else
    {
        fillOutOfBoundsCacheBlock(romBlock, cacheBlock);
    }

    if (decreaseTabuLevel)
    {
        sTabuLevel--;
        sTabuBlocks[sTabuLevel] = SDC_BLOCK_INVALID;
    }

    return &sCacheBase[cacheBlock][0];
}

extern void logAddress(u32 address);

const void* sdc_getCacheStart(void)
{
    return &sCacheBase[0][0];
}

const void* sdc_getCacheEnd(void)
{
    return &sCacheBase[sTotalBlockCount][0];
}

const void* sdc_loadRomBlockDirect(u32 romAddress)
{
    vm_enableNestedIrqs();
    // logAddress(romAddress);
    gSdcMissCount++;
    u32 romBlock = ((romAddress << 7) >> 7) / SDC_BLOCK_SIZE;
    void* cacheBlock = loadRomBlock(romBlock, SDC_BLOCK_INVALID);
    vm_disableNestedIrqs();
    return cacheBlock;
}

void* sdc_loadRomBlockForPatching(u32 romAddress)
{
    u32 romBlock = ((romAddress << 7) >> 7) / SDC_BLOCK_SIZE;
    void* data = sdc_romBlockToCacheBlock[romBlock];
    // if not loaded at all yet, or not permanent
    if (!data || (u32)data < (u32)&sCacheBase[sBlockCount][0])
    {
        if (data)
        {
            // if already loaded, but not permanent, invalidate block
            sdc_romBlockToCacheBlock[romBlock] = NULL;
            sCacheBlockToRomBlock[((u32)data - (u32)&sCacheBase[0][0]) / SDC_BLOCK_SIZE] = SDC_ROM_BLOCK_INVALID;
            if (gSdcUsedBlockCount > 0)
            {
                gSdcUsedBlockCount--;
            }
        }

        --sBlockCount;
        if (sNextFreeBlock > sBlockCount)
        {
            sNextFreeBlock = sBlockCount;
        }
        data = loadRomBlock(romBlock, sBlockCount);
    }
    return (void*)((u32)data + (romAddress & SDC_BLOCK_MASK));
}

void sdc_init(bool useDsiExtendedRam)
{
    sRandomState = 0xA512ED48; // initial random seed
    if (useDsiExtendedRam)
    {
        sCacheBase = (u8 (*)[SDC_BLOCK_SIZE])SDC_DSI_BASE_ADDRESS;
        sTotalBlockCount = SDC_DSI_BLOCK_COUNT;
        sUsingExtendedRam = true;
    }
    else
    {
        sCacheBase = sdc_cache;
        sTotalBlockCount = SDC_BLOCK_COUNT;
        sUsingExtendedRam = false;
    }

    sBlockCount = sTotalBlockCount;
    sNextFreeBlock = 0;
    gSdcMissCount = 0;
    gSdcTotalBlockCount = sTotalBlockCount;
    gSdcUsedBlockCount = 0;
    gSdcPreloadedBlockCount = 0;
    gSdcUsingExtendedRam = sUsingExtendedRam;

    for (u32 i = 0; i < SDC_ROM_BLOCK_COUNT; i++)
    {
        sdc_romBlockToCacheBlock[i] = NULL;
    }
    for (u32 i = 0; i < sTotalBlockCount; i++)
    {
        sCacheBlockToRomBlock[i] = SDC_ROM_BLOCK_INVALID;
    }

    sCurrentFetch.cacheBlock = SDC_BLOCK_INVALID;
    sCurrentFetch.romBlock = SDC_ROM_BLOCK_INVALID;
    gSdCacheIrqForbiddenRomBlockReplacementRange = 0;
    sTabuLevel = 0;
    sTabuBlocks[0] = SDC_BLOCK_INVALID;
    sTabuBlocks[1] = SDC_BLOCK_INVALID;
    gIrqYieldingEnabled = true;

    sClusterTable[0] = sizeof(sClusterTable) / sizeof(DWORD);
    gFile.cltbl = sClusterTable;
    u32 result = f_lseek(&gFile, CREATE_LINKMAP);
    if (result != FR_OK)
    {
        sClusterMapValid = false;
        logAddress(0xDEADBEEF);
        logAddress(result);
    }
    else
    {
        sClusterMapValid = true;
    }
}

void sdc_preloadRom(void)
{
    if (!sUsingExtendedRam || !sClusterMapValid)
    {
        return;
    }

    u32 romSize = f_size(&gFile);
    u32 fullRomBlocks = romSize >> SDC_BLOCK_SHIFT;
    if (fullRomBlocks == 0)
    {
        return;
    }
    if (fullRomBlocks > SDC_ROM_BLOCK_COUNT)
    {
        fullRomBlocks = SDC_ROM_BLOCK_COUNT;
    }

    u32 availableSlots = sBlockCount > sNextFreeBlock ? (sBlockCount - sNextFreeBlock) : 0;
    if (availableSlots == 0)
    {
        return;
    }

    // If the entire ROM fits in the DSi SD cache (e.g. <= 10MB), preload 100% of it.
    // For larger ROMs (16MB/32MB), preload up to 8MB and leave ~2MB free for immediate
    // zero-eviction loads of high-ROM data.
    u32 targetBlocks;
    if (fullRomBlocks <= availableSlots)
    {
        targetBlocks = fullRomBlocks;
    }
    else
    {
        u32 capBlocks = SDC_DSI_PRELOAD_CAP >> SDC_BLOCK_SHIFT;
        targetBlocks = availableSlots < capBlocks ? availableSlots : capBlocks;
    }

    u32 romBlock = 0;
    while (romBlock < targetBlocks && sNextFreeBlock < sBlockCount)
    {
        u32 remainingRom = targetBlocks - romBlock;
        u32 remainingSlots = sBlockCount - sNextFreeBlock;
        u32 chunkBlocks = remainingRom < remainingSlots ? remainingRom : remainingSlots;
        if (chunkBlocks > SDC_PRELOAD_CHUNK_BLOCKS)
        {
            chunkBlocks = SDC_PRELOAD_CHUNK_BLOCKS;
        }

        bool canReadContiguous = true;
        for (u32 i = 0; i < chunkBlocks; i++)
        {
            if (sdc_romBlockToCacheBlock[romBlock + i] != NULL ||
                sCacheBlockToRomBlock[sNextFreeBlock + i] != SDC_ROM_BLOCK_INVALID)
            {
                canReadContiguous = false;
                break;
            }
        }

        if (canReadContiguous)
        {
            u32 startSlot = sNextFreeBlock;
            u32 readBytes = chunkBlocks << SDC_BLOCK_SHIFT;
            UINT bytesRead = 0;
            if (f_lseek(&gFile, romBlock << SDC_BLOCK_SHIFT) != FR_OK ||
                f_read(&gFile, &sCacheBase[startSlot][0], readBytes, &bytesRead) != FR_OK ||
                bytesRead != readBytes)
            {
                break;
            }

            for (u32 i = 0; i < chunkBlocks; i++)
            {
                u32 cb = startSlot + i;
                u32 rb = romBlock + i;
                sCacheBlockToRomBlock[cb] = rb;
                sdc_romBlockToCacheBlock[rb] = &sCacheBase[cb][0];
            }

            sNextFreeBlock += chunkBlocks;
            gSdcUsedBlockCount += chunkBlocks;
            gSdcPreloadedBlockCount += chunkBlocks;
            romBlock += chunkBlocks;
        }
        else
        {
            bool readFailed = false;
            for (u32 i = 0; i < chunkBlocks; i++)
            {
                u32 rb = romBlock + i;
                if (sdc_romBlockToCacheBlock[rb] != NULL)
                {
                    continue;
                }

                while (sNextFreeBlock < sBlockCount &&
                       sCacheBlockToRomBlock[sNextFreeBlock] != SDC_ROM_BLOCK_INVALID)
                {
                    sNextFreeBlock++;
                }
                if (sNextFreeBlock >= sBlockCount)
                {
                    break;
                }

                u32 cb = sNextFreeBlock;
                UINT bytesRead = 0;
                if (f_lseek(&gFile, rb << SDC_BLOCK_SHIFT) != FR_OK ||
                    f_read(&gFile, &sCacheBase[cb][0], SDC_BLOCK_SIZE, &bytesRead) != FR_OK ||
                    bytesRead != SDC_BLOCK_SIZE)
                {
                    readFailed = true;
                    break;
                }

                sNextFreeBlock++;
                sCacheBlockToRomBlock[cb] = rb;
                sdc_romBlockToCacheBlock[rb] = &sCacheBase[cb][0];
                gSdcUsedBlockCount++;
                gSdcPreloadedBlockCount++;
            }

            if (readFailed)
            {
                break;
            }
            romBlock += chunkBlocks;
        }
    }

    dc_drainWriteBuffer();
}
