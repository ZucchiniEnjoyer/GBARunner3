#include "common.h"
#include <string.h>
#include "cp15.h"
#include "DspTlf.h"
#include "DspHardware.h"

static constexpr u32 kFifoTimeoutSpins = 16384u;
static u32 sFifoErrorCount = 0;

u32 dsp_getFifoErrorCount(void)
{
    return sFifoErrorCount;
}

void dsp_resetFifoErrorCount(void)
{
    sFifoErrorCount = 0;
}

static inline void compilerBarrier()
{
    asm volatile("" ::: "memory");
}

static void setNwramBMapping(u32 start, u32 length, u32 imageSize)
{
    compilerBarrier();
    if (length == 0)
    {
        DSP_REG_MBK7 = 0;
    }
    else
    {
        u32 s = (start - DSP_NWRAM_BASE) >> DSP_NWRAM_BC_SLOT_SHIFT;
        u32 e = s + (length >> DSP_NWRAM_BC_SLOT_SHIFT);
        DSP_REG_MBK7 = (s << 3) | (imageSize << 12) | (e << 19);
    }
    compilerBarrier();
}

static void setNwramCMapping(u32 start, u32 length, u32 imageSize)
{
    compilerBarrier();
    if (length == 0)
    {
        DSP_REG_MBK8 = 0;
    }
    else
    {
        u32 s = (start - DSP_NWRAM_BASE) >> DSP_NWRAM_BC_SLOT_SHIFT;
        u32 e = s + (length >> DSP_NWRAM_BC_SLOT_SHIFT);
        DSP_REG_MBK8 = (s << 3) | (imageSize << 12) | (e << 19);
    }
    compilerBarrier();
}

static bool isNwramAvailableForDsp()
{
    if ((DSP_REG_SCFG_EXT & DSP_SCFG_EXT_MBK_RAM) == 0)
        return false;

    if ((DSP_REG_SCFG_CLK & DSP_SCFG_CLK_NWRAM) == 0)
        return false;

    // Bits [15:8] = WRAM_B write lock, bits [23:16] = WRAM_C write lock; must be 0 (unlocked)
    if ((DSP_REG_MBK9 & 0x00FFFF00u) != 0)
        return false;

    return true;
}

static void dspResetInterface()
{
    dsp_spinWait();
    if ((DSP_REG_PCFG & DSP_PCFG_RESET) == 0)
        return;

    DSP_REG_PCFG &= ~(DSP_PCFG_IE_REP0 | DSP_PCFG_IE_REP1 | DSP_PCFG_IE_REP2);
    DSP_REG_PSEM = 0;
    DSP_REG_PCLEAR = 0xFFFFu;

    vu16 tmp = DSP_REG_REP0;
    tmp = DSP_REG_REP1;
    tmp = DSP_REG_REP2;
    (void)tmp;
}

static void dspSetCoreResetOn()
{
    dsp_spinWait();
    if (DSP_REG_PCFG & DSP_PCFG_RESET)
        return;

    DSP_REG_PCFG |= DSP_PCFG_RESET;
    dsp_spinWait();
    for (u32 i = 0; i < kFifoTimeoutSpins && (DSP_REG_PSTS & DSP_PSTS_PERI_RESET); ++i)
    {
        dsp_spinWait();
    }
}

static void dspSetCoreResetOff(u16 repIrqMask)
{
    dsp_spinWait();
    for (u32 i = 0; i < kFifoTimeoutSpins && (DSP_REG_PSTS & DSP_PSTS_PERI_RESET); ++i)
    {
        dsp_spinWait();
    }
    dspResetInterface();
    dsp_spinWait();
    DSP_REG_PCFG |= static_cast<u16>((repIrqMask & 7u) << DSP_PCFG_IE_REP_SHIFT);
    dsp_spinWait();
    DSP_REG_PCFG &= ~DSP_PCFG_RESET;
}

void dsp_powerOff(void)
{
    if ((DSP_REG_SCFG_EXT & DSP_SCFG_EXT_DSP) && (DSP_REG_SCFG_CLK & DSP_SCFG_CLK_DSP))
    {
        DSP_REG_PMASK = 0xFFFFu;
    }
    DSP_REG_SCFG_RST = DSP_SCFG_RST_APPLY;
    DSP_REG_SCFG_CLK &= ~DSP_SCFG_CLK_DSP;
}

DspLoadError dsp_loadAndBootTlf(const void* tlfData, u32 tlfSize)
{
    if (!tlfData || tlfSize < sizeof(tlf_header_t))
        return DspLoadError::BadTlfHeader;

    const auto* hdr = static_cast<const tlf_header_t*>(tlfData);
    if (hdr->magic != TLF_MAGIC || hdr->version != 0 || hdr->numSections == 0 || hdr->numSections > 16)
        return DspLoadError::BadTlfHeader;

    u32 headersEnd = static_cast<u32>(sizeof(tlf_header_t) + hdr->numSections * sizeof(tlf_section_header_t));
    if (headersEnd > tlfSize)
        return DspLoadError::BadTlfHeader;

    const auto* sections = reinterpret_cast<const tlf_section_header_t*>(hdr + 1);

    // Validate all sections before touching hardware state
    for (u32 i = 0; i < hdr->numSections; ++i)
    {
        const auto& sec = sections[i];
        if (sec.type != TLF_SEGMENT_CODE && sec.type != TLF_SEGMENT_DATA)
            return DspLoadError::BadTlfHeader;
        if (sec.dataOffset + sec.size > tlfSize)
            return DspLoadError::BadTlfHeader;
        u32 byteAddr = static_cast<u32>(sec.address) << 1;
        if (byteAddr + sec.size > DSP_NWRAM_BC_BANK_SIZE)
            return DspLoadError::BadTlfHeader;
    }

    if (!isNwramAvailableForDsp())
        return DspLoadError::NwramUnavailable;

    // Enable DSP peripheral & extended interrupt routing before resetting DSP / mapping NWRAM
    DSP_REG_SCFG_EXT |= DSP_SCFG_EXT_DSP | DSP_SCFG_EXT_INTERRUPT;

    // Power off DSP before remapping WRAM B & C
    dsp_powerOff();

    // Unmap WRAM A so it cannot shadow our staging window, then map WRAM B & C (256 KB each)
    DSP_REG_MBK6 = 0;
    setNwramBMapping(DSP_NWRAM_B_STAGE_ADDR, DSP_NWRAM_BC_BANK_SIZE, 3u);
    setNwramCMapping(DSP_NWRAM_C_STAGE_ADDR, DSP_NWRAM_BC_BANK_SIZE, 3u);

    // Assign all 8 slots of WRAM B & C to ARM9
    for (u32 i = 0; i < DSP_NWRAM_BC_SLOT_COUNT; ++i)
    {
        DSP_REG_MBK2[i] = DSP_NWRAM_BC_SLOT_ENABLE | DSP_NWRAM_B_MASTER_ARM9 | DSP_NWRAM_BC_SLOT_OFFSET(i);
        DSP_REG_MBK4[i] = DSP_NWRAM_BC_SLOT_ENABLE | DSP_NWRAM_C_MASTER_ARM9 | DSP_NWRAM_BC_SLOT_OFFSET(i);
    }
    compilerBarrier();

    // Non-destructive canary verify: confirm WRAM B & C are backed by physical NWRAM
    // and do not alias GBA IWRAM at 0x03000000 (handles IWRAM D-cache enabled on Soft Reset)
    auto* iwramCanary = reinterpret_cast<vu32*>(DSP_NWRAM_BASE);
    auto* wramBCanary = reinterpret_cast<vu32*>(DSP_NWRAM_B_STAGE_ADDR);
    auto* wramCCanary = reinterpret_cast<vu32*>(DSP_NWRAM_C_STAGE_ADDR);
    dc_flushRange(reinterpret_cast<const void*>(DSP_NWRAM_BASE), 32u);
    dc_flushRange(reinterpret_cast<const void*>(DSP_NWRAM_B_STAGE_ADDR), 32u);
    dc_flushRange(reinterpret_cast<const void*>(DSP_NWRAM_C_STAGE_ADDR), 32u);
    dc_drainWriteBuffer();

    u32 savedIwram0 = *iwramCanary;
    *wramBCanary = 0x5A3C96E1u;
    *wramCCanary = 0xA5C3691Eu;
    dc_flushRange(reinterpret_cast<const void*>(DSP_NWRAM_B_STAGE_ADDR), 32u);
    dc_flushRange(reinterpret_cast<const void*>(DSP_NWRAM_C_STAGE_ADDR), 32u);
    dc_invalidateRange(reinterpret_cast<void*>(DSP_NWRAM_BASE), 32u);
    dc_drainWriteBuffer();

    u32 readB = *wramBCanary;
    u32 readC = *wramCCanary;
    u32 readIwram0 = *iwramCanary;
    if (readB != 0x5A3C96E1u || readC != 0xA5C3691Eu || readIwram0 != savedIwram0)
    {
        if (readIwram0 != savedIwram0)
        {
            *iwramCanary = savedIwram0;
            dc_flushRange(reinterpret_cast<const void*>(DSP_NWRAM_BASE), 32u);
            dc_drainWriteBuffer();
        }
        setNwramBMapping(DSP_NWRAM_BASE, 0, 0);
        setNwramCMapping(DSP_NWRAM_BASE, 0, 0);
        return DspLoadError::NwramVerifyFailed;
    }

    memset(reinterpret_cast<void*>(DSP_NWRAM_B_STAGE_ADDR), 0, DSP_NWRAM_BC_BANK_SIZE);
    memset(reinterpret_cast<void*>(DSP_NWRAM_C_STAGE_ADDR), 0, DSP_NWRAM_BC_BANK_SIZE);

    // Copy TLF code/data segments into WRAM B (code) and WRAM C (data)
    const auto* rawBytes = static_cast<const u8*>(tlfData);
    for (u32 i = 0; i < hdr->numSections; ++i)
    {
        const auto& sec = sections[i];
        u32 base = (sec.type == TLF_SEGMENT_CODE) ? DSP_NWRAM_B_STAGE_ADDR : DSP_NWRAM_C_STAGE_ADDR;
        u32 dstAddr = base + (static_cast<u32>(sec.address) << 1);
        memcpy(reinterpret_cast<void*>(dstAddr), rawBytes + sec.dataOffset, sec.size);
    }

    // Flush data cache (covers IWRAM data cache enabled or disabled) before handing slots to DSP
    dc_flushRange(reinterpret_cast<const void*>(DSP_NWRAM_B_STAGE_ADDR), DSP_NWRAM_BC_BANK_SIZE * 2u);
    dc_drainWriteBuffer();

    // Hand all 8 slots of WRAM B -> DSP Code and WRAM C -> DSP Data
    for (u32 i = 0; i < DSP_NWRAM_BC_SLOT_COUNT; ++i)
    {
        DSP_REG_MBK2[i] = DSP_NWRAM_BC_SLOT_ENABLE | DSP_NWRAM_B_MASTER_DSP_CODE | DSP_NWRAM_BC_SLOT_OFFSET(i);
        DSP_REG_MBK4[i] = DSP_NWRAM_BC_SLOT_ENABLE | DSP_NWRAM_C_MASTER_DSP_DATA | DSP_NWRAM_BC_SLOT_OFFSET(i);
    }
    compilerBarrier();

    // Unmap WRAM B & C from ARM9 address space
    setNwramBMapping(DSP_NWRAM_BASE, 0, 0);
    setNwramCMapping(DSP_NWRAM_BASE, 0, 0);

    // Power-on & release reset sequence (matching BlocksDS libnds & GBARunner2)
    DSP_REG_SCFG_RST = DSP_SCFG_RST_APPLY;
    DSP_REG_SCFG_CLK |= DSP_SCFG_CLK_DSP;
    dsp_spinWait();
    DSP_REG_SCFG_RST = DSP_SCFG_RST_RELEASE;
    dspResetInterface();
    dspSetCoreResetOn();

    // Mask all semaphore IRQs during boot handshake
    DSP_REG_PMASK = 0xFFFFu;
    dspSetCoreResetOff(0);

    return DspLoadError::Ok;
}

bool dsp_waitWriteFifoDrained(u32 maxSpins)
{
    dsp_spinWait();
    for (u32 i = 0; i < maxSpins; ++i)
    {
        u16 sts = DSP_REG_PSTS;
        if ((sts & DSP_PSTS_RD_FIFO_READY) && !(DSP_REG_PCFG & DSP_PCFG_RSTART))
        {
            vu16 discard = DSP_REG_PDATA;
            (void)discard;
            continue;
        }
        if ((sts & DSP_PSTS_WR_FIFO_EMPTY) &&
            !(sts & (DSP_PSTS_WR_XFER_BUSY | DSP_PSTS_RD_XFER_BUSY)))
        {
            return true;
        }
    }
    ++sFifoErrorCount;
    return false;
}

bool dsp_fifoWriteData(const u16* src, u16 dstWordAddr, u32 wordCount)
{
    // Drain any in-flight FIFO transfer BEFORE touching DSP_REG_PADR (critical at 134 MHz)
    if (!dsp_waitWriteFifoDrained(kFifoTimeoutSpins))
        return false;

    DSP_REG_PCFG = static_cast<u16>((DSP_REG_PCFG & ~(DSP_PCFG_MEMSEL_MASK | DSP_PCFG_AUTOINC)) |
                                    DSP_PCFG_MEMSEL_DATA | DSP_PCFG_AUTOINC);
    DSP_REG_PADR = dstWordAddr;

    while (wordCount-- > 0)
    {
        dsp_spinWait();
        u32 spins = kFifoTimeoutSpins;
        while ((DSP_REG_PSTS & DSP_PSTS_WR_FIFO_FULL) && --spins);
        if (spins == 0)
        {
            DSP_REG_PCFG &= ~(DSP_PCFG_RLEN_MASK | DSP_PCFG_AUTOINC);
            ++sFifoErrorCount;
            return false;
        }
        DSP_REG_PDATA = *src++;
    }

    // Drain write FIFO so all words commit to DSP WRAM C before the next PADR write or CMD1 poke
    bool drained = dsp_waitWriteFifoDrained(kFifoTimeoutSpins);
    DSP_REG_PCFG &= ~(DSP_PCFG_RLEN_MASK | DSP_PCFG_AUTOINC);
    return drained;
}

bool dsp_fifoReadData(u16 srcWordAddr, u16* dst, u32 wordCount)
{
    if (!dsp_waitWriteFifoDrained(kFifoTimeoutSpins))
        return false;

    // Ensure any previous read transfer is stopped cleanly before setting PADR
    DSP_REG_PCFG &= ~(DSP_PCFG_RSTART | DSP_PCFG_RLEN_MASK | DSP_PCFG_AUTOINC);
    dsp_spinWait();

    DSP_REG_PADR = srcWordAddr;
    dsp_spinWait();
    u16 rlen = (wordCount == 1u) ? DSP_PCFG_RLEN_1 : DSP_PCFG_RLEN_FREE;
    DSP_REG_PCFG = static_cast<u16>((DSP_REG_PCFG & ~(DSP_PCFG_MEMSEL_MASK | DSP_PCFG_RLEN_MASK | DSP_PCFG_AUTOINC)) |
                                    DSP_PCFG_MEMSEL_DATA | DSP_PCFG_RSTART | rlen | DSP_PCFG_AUTOINC);

    while (wordCount-- > 0)
    {
        dsp_spinWait();
        u32 spins = kFifoTimeoutSpins;
        while (!(DSP_REG_PSTS & DSP_PSTS_RD_FIFO_READY) && --spins);
        if (spins == 0)
        {
            DSP_REG_PCFG &= ~(DSP_PCFG_RSTART | DSP_PCFG_RLEN_MASK | DSP_PCFG_AUTOINC);
            ++sFifoErrorCount;
            return false;
        }
        *dst++ = DSP_REG_PDATA;
    }

    dsp_spinWait();
    DSP_REG_PCFG &= ~(DSP_PCFG_RSTART | DSP_PCFG_RLEN_MASK | DSP_PCFG_AUTOINC);
    dsp_spinWait();
    for (u32 i = 0; i < kFifoTimeoutSpins && (DSP_REG_PSTS & DSP_PSTS_RD_XFER_BUSY); ++i)
    {
        if (DSP_REG_PSTS & DSP_PSTS_RD_FIFO_READY)
        {
            vu16 discard = DSP_REG_PDATA;
            (void)discard;
        }
    }
    return true;
}

u16 dsp_read16(u16 wordAddr)
{
    u16 val = 0;
    dsp_fifoReadData(wordAddr, &val, 1u);
    return val;
}

void dsp_write16(u16 wordAddr, u16 val)
{
    dsp_fifoWriteData(&val, wordAddr, 1u);
}

bool dsp_sendDataTimeout(int id, u16 data, u32 maxSpins)
{
    u16 unreadBit = static_cast<u16>(1u << (DSP_PSTS_CMD_UNREAD_SHIFT + id));
    dsp_spinWait();
    for (u32 i = 0; i < maxSpins; ++i)
    {
        if ((DSP_REG_PSTS & unreadBit) == 0)
        {
            (&DSP_REG_CMD0)[4 * id] = data;
            return true;
        }
    }
    return false;
}

bool dsp_receiveDataTimeout(int id, u16* outData, u32 maxSpins)
{
    u16 readyBit = static_cast<u16>(1u << (DSP_PSTS_REP_NEW_SHIFT + id));
    dsp_spinWait();
    for (u32 i = 0; i < maxSpins; ++i)
    {
        if (DSP_REG_PSTS & readyBit)
        {
            u16 val = (&DSP_REG_REP0)[4 * id];
            if (outData)
                *outData = val;
            return true;
        }
    }
    return false;
}
