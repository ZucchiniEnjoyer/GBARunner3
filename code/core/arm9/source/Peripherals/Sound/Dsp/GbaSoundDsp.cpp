#include "common.h"
#include <stdint.h>
#include <mini-printf.h>
#include <libtwl/ipc/ipcFifo.h>
#include <libtwl/ipc/ipcFifoSystem.h>
#include "Core/Environment.h"
#include "IpcChannels.h"
#include "GbaIoRegOffsets.h"
#include "GbaSoundIpcCommand.h"
#include "GbaSoundDspProtocol.h"
#include "Peripherals/Sound/GbaSound9.h"
#include "DspHardware.h"
#include "GbaSoundDsp.h"

#ifdef GBAR3_HAS_DSP_FIRMWARE
extern "C"
{
    extern const u8 gba_audio_dsp_tlf[];
    extern const u8 gba_audio_dsp_tlf_end[];
}
#endif

extern "C"
{
    void dma_dmaSoundDsp(u32 channel);

    extern u16 memu_load16IoTable[];
    extern u16 memu_load32IoTable[];
    extern u16 memu_store32IoTable[];

    void emu_gbaSoundLoadSoundCntX(void);
    void emu_gbaSoundLoadSoundCntX_dsp(void);
    void gbas_writeFifoA32(void);
    void gbas_writeFifoA32_dsp(void);
    void gbas_writeFifoB32(void);
    void gbas_writeFifoB32_dsp(void);
}

static void updateSoundIoTablePointers(bool useDsp)
{
    u16 soundCntXHandler = static_cast<u16>(reinterpret_cast<uintptr_t>(
        useDsp ? &emu_gbaSoundLoadSoundCntX_dsp : &emu_gbaSoundLoadSoundCntX));
    u16 fifoAHandler = static_cast<u16>(reinterpret_cast<uintptr_t>(
        useDsp ? &gbas_writeFifoA32_dsp : &gbas_writeFifoA32));
    u16 fifoBHandler = static_cast<u16>(reinterpret_cast<uintptr_t>(
        useDsp ? &gbas_writeFifoB32_dsp : &gbas_writeFifoB32));

    memu_load16IoTable[GBA_REG_OFFS_SOUNDCNT_X >> 1] = soundCntXHandler;
    memu_load32IoTable[GBA_REG_OFFS_SOUNDCNT_X >> 2] = soundCntXHandler;
    memu_store32IoTable[GBA_REG_OFFS_FIFO_A >> 2] = fifoAHandler;
    memu_store32IoTable[GBA_REG_OFFS_FIFO_B >> 2] = fifoBHandler;
}

volatile u32 gGbaSoundUseDsp = 0;

static bool sDspBooted = false;
static bool sDspPaused = true;
static bool sDspIs47kHz = false;
static u16 sDspIpcAddr = 0x0500u;
static u16 sCmdWritePtr = 0;
static u16 sCachedReadPtr = 0;
static u16 sFifoWriteIdx[2] = { 0, 0 };
static u32 sDmaIrqCount = 0;
static DspLoadError sLastLoadError = DspLoadError::DisabledBySettings;

static inline u32 dspLockIrqs(void)
{
    u32 cpsr;
    u32 tmp;
    asm volatile(
        "mrs %0, cpsr\n"
        "orr %1, %0, #0x80\n"
        "msr cpsr_c, %1\n"
        : "=&r"(cpsr), "=&r"(tmp)
        :
        : "memory");
    return cpsr;
}

static inline void dspUnlockIrqs(u32 cpsr)
{
    asm volatile(
        "msr cpsr_c, %0\n"
        :
        : "r"(cpsr)
        : "memory");
}

static u32 sendArm7DspModeIpc(bool enableDsp)
{
    while (ipc_isSendFifoFull());
    ipc_sendWordDirect(
        ((enableDsp ? 1u : 0u) << (IPC_FIFO_MSG_CHANNEL_BITS + 3)) |
        (GBA_SOUND_IPC_CMD_SET_DSP_MODE << IPC_FIFO_MSG_CHANNEL_BITS) |
        IPC_CHANNEL_GBA_SOUND);
    while (ipc_isRecvFifoEmpty());
    return ipc_recvWordDirect() >> IPC_FIFO_MSG_CHANNEL_BITS;
}

static constexpr u32 kCmdQueueWaitMaxTries = 256u;
static constexpr u32 kBootSyncTimeoutSpins = 200000u;
static constexpr u32 kRuntimeSyncTimeoutSpins = 65536u;

// Caller MUST hold dspLockIrqs()!
static bool sendCommandLocked(u16 cmdLo, u16 cmdHi, u16 argLo, u16 argHi, bool sync,
                              u32 syncTimeoutSpins = kRuntimeSyncTimeoutSpins)
{
    u16 nextWrite = static_cast<u16>((sCmdWritePtr + 1u) & DSP_IPC_CMD_QUEUE_MASK);
    if (nextWrite == sCachedReadPtr)
    {
        u16 rptr = 0;
        if (!dsp_fifoReadData(static_cast<u16>(sDspIpcAddr + DSP_IPC_OFF_READ_PTR), &rptr, 1u))
            return false;
        sCachedReadPtr = rptr & DSP_IPC_CMD_QUEUE_MASK;

        for (u32 spin = 0; spin < kCmdQueueWaitMaxTries && nextWrite == sCachedReadPtr; ++spin)
        {
            if ((DSP_REG_PSTS & DSP_PSTS_CMD1_UNREAD) == 0)
            {
                DSP_REG_CMD1 = 0;
            }
            if (!dsp_fifoReadData(static_cast<u16>(sDspIpcAddr + DSP_IPC_OFF_READ_PTR), &rptr, 1u))
                return false;
            sCachedReadPtr = rptr & DSP_IPC_CMD_QUEUE_MASK;
        }
        if (nextWrite == sCachedReadPtr)
            return false;
    }

    if (sync)
    {
        cmdHi |= DSP_CMD_FLAG_SYNC_HI;
        // Drain any stale REP0 before queuing a synchronous command
        dsp_spinWait();
        if (DSP_REG_PSTS & DSP_PSTS_REP0_NEW)
        {
            vu16 dummy = DSP_REG_REP0;
            (void)dummy;
        }
    }

    u16 words[4] = { cmdLo, cmdHi, argLo, argHi };
    u16 slotAddr = static_cast<u16>(sDspIpcAddr + DSP_IPC_OFF_CMDS + sCmdWritePtr * 4u);
    if (!dsp_fifoWriteData(words, slotAddr, 4u))
        return false;

    sCmdWritePtr = nextWrite;
    if (!dsp_fifoWriteData(&sCmdWritePtr, static_cast<u16>(sDspIpcAddr + DSP_IPC_OFF_WRITE_PTR), 1u))
        return false;

    if (sync)
    {
        if (!dsp_sendDataTimeout(1, 1u, syncTimeoutSpins))
            return false;
        u16 reply = 0;
        return dsp_receiveDataTimeout(0, &reply, syncTimeoutSpins);
    }
    else
    {
        // Race-free non-blocking poke: if CMD1 is still unread, DSP will read CMD1
        // and then drain writePtr (already committed in WRAM C) in its INT0 loop.
        if ((DSP_REG_PSTS & DSP_PSTS_CMD1_UNREAD) == 0)
        {
            DSP_REG_CMD1 = 0;
        }
        return true;
    }
}

bool gbas_dspInit(bool enableDsp)
{
    if (!enableDsp)
    {
        if (sDspBooted || gGbaSoundUseDsp)
        {
            gbas_dspShutdown();
        }
        sLastLoadError = DspLoadError::DisabledBySettings;
        return false;
    }

    if (!Environment::IsDsiMode())
    {
        sLastLoadError = DspLoadError::NotDsiMode;
        return false;
    }

#ifndef GBAR3_HAS_DSP_FIRMWARE
    sLastLoadError = DspLoadError::NoFirmware;
    return false;
#else
    // If DSP is already booted (e.g. Soft Reset GBA with DSP kept enabled), perform a clean reset
    if (sDspBooted)
    {
        u32 arm7Resp = sendArm7DspModeIpc(true);
        sDspIs47kHz = (arm7Resp & 1u) != 0;
        bool ok = gbas_dspReset(false);
        if (ok)
        {
            u32 cpsr = dspLockIrqs();
            ok = sendCommandLocked(0, static_cast<u16>(DSP_CMD_SET_SAMPLE_RATE << 8),
                sDspIs47kHz ? 1u : 0u, 0, true, kBootSyncTimeoutSpins);
            DSP_REG_PCLEAR = 0xFFFFu;
            DSP_REG_PMASK = static_cast<u16>(~DSP_SEM_DMA_MASK);
            dspUnlockIrqs(cpsr);
        }
        if (ok)
        {
            gGbaSoundUseDsp = 1;
            updateSoundIoTablePointers(true);
            sLastLoadError = DspLoadError::Ok;
            return true;
        }

        // Clean fallback to ARM7 if DSP stopped responding across Soft Reset
        dsp_powerOff();
        sDspBooted = false;
        sDspPaused = true;
        gGbaSoundUseDsp = 0;
        updateSoundIoTablePointers(false);
        sendArm7DspModeIpc(false);
        sLastLoadError = DspLoadError::SyncCmdTimeout;
        return false;
    }

    u32 tlfSize = static_cast<u32>(gba_audio_dsp_tlf_end - gba_audio_dsp_tlf);
    DspLoadError err = dsp_loadAndBootTlf(gba_audio_dsp_tlf, tlfSize);
    if (err != DspLoadError::Ok)
    {
        sLastLoadError = err;
        return false;
    }

    // Wait for DSP boot handshake: REP0 = &gDspIpc, REP1 = 'GB' (0x4742), REP2 = protocol version (1)
    u16 rep0 = 0;
    u16 rep1 = 0;
    u16 rep2 = 0;
    if (!dsp_receiveDataTimeout(0, &rep0, 2000000u) ||
        !dsp_receiveDataTimeout(1, &rep1, 2000000u) ||
        !dsp_receiveDataTimeout(2, &rep2, 2000000u))
    {
        dsp_powerOff();
        sLastLoadError = DspLoadError::HandshakeTimeout;
        return false;
    }

    if (rep0 < 0x0500u || rep0 >= 0x7000u || rep1 != DSP_IPC_MAGIC || rep2 != DSP_IPC_PROTO_VERSION)
    {
        dsp_powerOff();
        sLastLoadError = DspLoadError::HandshakeBadMagic;
        return false;
    }

    sDspIpcAddr = rep0;
    if (dsp_read16(static_cast<u16>(sDspIpcAddr + DSP_IPC_OFF_MAGIC)) != DSP_IPC_MAGIC)
    {
        dsp_powerOff();
        sLastLoadError = DspLoadError::HandshakeBadMagic;
        return false;
    }

    sDspBooted = true;
    sDspPaused = true;
    sCmdWritePtr = 0;
    sCachedReadPtr = 0;
    sFifoWriteIdx[0] = 0;
    sFifoWriteIdx[1] = 0;
    sDmaIrqCount = 0;
    dsp_resetFifoErrorCount();

    // Ask ARM7 to mute/stop ARM7 sound channels and switch SNDEXCNT mix ratio to 100% DSP (preserving 32/47 kHz bit)
    u32 arm7Resp = sendArm7DspModeIpc(true);
    sDspIs47kHz = (arm7Resp & 1u) != 0;

    u32 cpsr = dspLockIrqs();
    bool ok = sendCommandLocked(0, static_cast<u16>(DSP_CMD_SET_SAMPLE_RATE << 8),
        sDspIs47kHz ? 1u : 0u, 0, true, kBootSyncTimeoutSpins);
    if (ok)
    {
        DSP_REG_PCLEAR = 0xFFFFu;
        DSP_REG_PMASK = static_cast<u16>(~DSP_SEM_DMA_MASK);
        ok = sendCommandLocked(0, static_cast<u16>(DSP_CMD_SET_PAUSE << 8),
            0u, 0, true, kBootSyncTimeoutSpins);
    }
    if (ok)
    {
        sDspPaused = false;
    }
    dspUnlockIrqs(cpsr);

    if (!ok)
    {
        dsp_powerOff();
        sDspBooted = false;
        sDspPaused = true;
        gGbaSoundUseDsp = 0;
        updateSoundIoTablePointers(false);
        sendArm7DspModeIpc(false);
        sLastLoadError = DspLoadError::SyncCmdTimeout;
        return false;
    }

    gGbaSoundUseDsp = 1;
    updateSoundIoTablePointers(true);
    sLastLoadError = DspLoadError::Ok;
    return true;
#endif
}

void gbas_dspShutdown(void)
{
    u32 cpsr = dspLockIrqs();
    bool wasBooted = sDspBooted;
    gGbaSoundUseDsp = 0;
    updateSoundIoTablePointers(false);
    if (wasBooted)
    {
        sendCommandLocked(0, static_cast<u16>(DSP_CMD_SET_PAUSE << 8), 1u, 0, true);
        dsp_powerOff();
        sDspBooted = false;
        sDspPaused = true;
    }
    dspUnlockIrqs(cpsr);

    if (wasBooted && Environment::IsDsiMode())
    {
        sendArm7DspModeIpc(false);
    }
}

bool gbas_dspReset(bool keepPaused)
{
    if (!sDspBooted)
        return false;

    u32 cpsr = dspLockIrqs();
    bool ok = sendCommandLocked(0, static_cast<u16>(DSP_CMD_RESET << 8),
        keepPaused ? 1u : 0u, 0, true, kBootSyncTimeoutSpins);
    sFifoWriteIdx[0] = 0;
    sFifoWriteIdx[1] = 0;
    sDmaIrqCount = 0;
    dsp_resetFifoErrorCount();
    sDspPaused = keepPaused;
    DSP_REG_PCLEAR = 0xFFFFu;
    dspUnlockIrqs(cpsr);
    return ok;
}

void gbas_dspSetPaused(bool paused)
{
    if (!sDspBooted)
        return;
    if (sDspPaused == paused)
        return;

    u32 cpsr = dspLockIrqs();
    sendCommandLocked(0, static_cast<u16>(DSP_CMD_SET_PAUSE << 8), paused ? 1u : 0u, 0, true);
    sDspPaused = paused;
    if (paused)
    {
        DSP_REG_PCLEAR = 0xFFFFu;
    }
    dspUnlockIrqs(cpsr);
}

bool gbas_dspIsPaused(void)
{
    return sDspPaused;
}

bool gbas_dspIs47kHz(void)
{
    return sDspIs47kHz;
}

const char* gbas_dspGetStatusString(void)
{
    if (gGbaSoundUseDsp)
    {
        return sDspIs47kHz ? "Teak DSP 47.6kHz" : "Teak DSP 32.7kHz";
    }
    switch (sLastLoadError)
    {
        case DspLoadError::NotDsiMode:         return "ARM7 (NDS Mode)";
        case DspLoadError::DisabledBySettings: return "ARM7 (DSP Off)";
        case DspLoadError::NoFirmware:         return "ARM7 (No TLF)";
        case DspLoadError::NwramUnavailable:   return "ARM7 (NWRAM Lock)";
        case DspLoadError::NwramVerifyFailed:  return "ARM7 (NWRAM Fail)";
        case DspLoadError::BadTlfHeader:       return "ARM7 (Bad TLF)";
        case DspLoadError::HandshakeTimeout:   return "ARM7 (DSP Timeout)";
        case DspLoadError::HandshakeBadMagic:  return "ARM7 (Bad Magic)";
        case DspLoadError::SyncCmdTimeout:     return "ARM7 (Sync Timeout)";
        default:                               return "ARM7";
    }
}

void gbas_dspFormatDebugInfo(char* out, u32 outSize)
{
    if (gGbaSoundUseDsp && sDspBooted)
    {
        u32 cpsr = dspLockIrqs();
        u16 rPtr = 0;
        u16 wPtr = 0;
        u16 sCnt = 0;
        bool ok = dsp_fifoReadData(static_cast<u16>(sDspIpcAddr + DSP_IPC_OFF_READ_PTR), &rPtr, 1u)
               && dsp_fifoReadData(static_cast<u16>(sDspIpcAddr + DSP_IPC_OFF_WRITE_PTR), &wPtr, 1u)
               && dsp_fifoReadData(static_cast<u16>(sDspIpcAddr + DSP_IPC_OFF_SAMPLE_COUNT), &sCnt, 1u);
        u16 psts = DSP_REG_PSTS;
        u16 pcfg = DSP_REG_PCFG;
        u32 fifoErrs = dsp_getFifoErrorCount();
        dspUnlockIrqs(cpsr);

        if (!ok)
        {
            mini_snprintf(out, outSize, "ERR P:%04X C:%04X D:%u",
                static_cast<u32>(psts),
                static_cast<u32>(pcfg),
                sDmaIrqCount);
        }
        else if (fifoErrs > 0)
        {
            mini_snprintf(out, outSize, "R:%02X W:%02X S:%04X E:%u",
                static_cast<u32>(rPtr & 0xFFu),
                static_cast<u32>(wPtr & 0xFFu),
                static_cast<u32>(sCnt),
                fifoErrs);
        }
        else
        {
            mini_snprintf(out, outSize, "R:%02X W:%02X S:%04X D:%u",
                static_cast<u32>(rPtr & 0xFFu),
                static_cast<u32>(wPtr & 0xFFu),
                static_cast<u32>(sCnt),
                sDmaIrqCount);
        }
    }
    else if (Environment::IsDsiMode())
    {
        mini_snprintf(out, outSize, "E:%04X C:%02X M:%04X",
            static_cast<u32>(DSP_REG_SCFG_EXT >> 16),
            static_cast<u32>(DSP_REG_SCFG_CLK & 0xFFu),
            static_cast<u32>((DSP_REG_MBK9 >> 8) & 0xFFFFu));
    }
    else
    {
        mini_snprintf(out, outSize, "NDS");
    }
}

void gbas_dspWriteReg(u32 regOffset, u32 value, u32 length, bool syncFifoReset)
{
    u32 cpsr = dspLockIrqs();
    u16 cmdLo = static_cast<u16>(regOffset & 0xFFu);
    u16 cmdHi = static_cast<u16>((DSP_CMD_WRITE_REG << 8) | (length & 0xFFu));
    bool ok = sendCommandLocked(cmdLo, cmdHi, static_cast<u16>(value & 0xFFFFu), static_cast<u16>(value >> 16), syncFifoReset);
    if (syncFifoReset && ok)
    {
        // Re-sync local write pointers after FIFO A/B reset inside DSP
        sFifoWriteIdx[0] = dsp_read16(static_cast<u16>(sDspIpcAddr + DSP_IPC_OFF_FIFO_WRITE_A)) & DSP_FIFO_WORD_MASK;
        sFifoWriteIdx[1] = dsp_read16(static_cast<u16>(sDspIpcAddr + DSP_IPC_OFF_FIFO_WRITE_B)) & DSP_FIFO_WORD_MASK;
    }
    dspUnlockIrqs(cpsr);
}

void gbas_dspSetTimer(u32 timerAndOp, u32 value)
{
    u16 timer = static_cast<u16>(timerAndOp & 1u);
    u32 op = timerAndOp >> 1;
    u16 opcode = (op == 0u) ? DSP_CMD_SET_TIMER_RELOAD
               : (op == 1u) ? DSP_CMD_SET_TIMER_CONTROL
                            : DSP_CMD_SET_TIMER_32;
    u16 argLo = static_cast<u16>(value & 0xFFFFu);
    u16 argHi = (op == 2u) ? static_cast<u16>(value >> 16) : 0u;

    u32 cpsr = dspLockIrqs();
    sendCommandLocked(timer, static_cast<u16>(opcode << 8), argLo, argHi, false);
    dspUnlockIrqs(cpsr);
}

void gbas_dspWriteFifo32(u32 channel, u32 value)
{
    u32 ch = channel & 1u;
    u32 cpsr = dspLockIrqs();
    u16 idx = sFifoWriteIdx[ch] & DSP_FIFO_WORD_MASK;
    u16 fifoBase = static_cast<u16>(sDspIpcAddr + (ch == 0 ? DSP_IPC_OFF_FIFO_A : DSP_IPC_OFF_FIFO_B));
    u16 words[2] = { static_cast<u16>(value & 0xFFFFu), static_cast<u16>(value >> 16) };
    dsp_fifoWriteData(words, static_cast<u16>(fifoBase + (idx << 1)), 2u);
    idx = static_cast<u16>((idx + 1u) & DSP_FIFO_WORD_MASK);
    sFifoWriteIdx[ch] = idx;
    dsp_write16(static_cast<u16>(sDspIpcAddr + (ch == 0 ? DSP_IPC_OFF_FIFO_WRITE_A : DSP_IPC_OFF_FIFO_WRITE_B)), idx);
    dspUnlockIrqs(cpsr);
}

void gbas_dspWriteFifoMasked(u32 channel, u32 byteOffset, u32 value, u32 length)
{
    u32 ch = channel & 1u;
    u32 cpsr = dspLockIrqs();
    u16 cmdLo = static_cast<u16>(ch | ((byteOffset & 3u) << 8));
    u16 cmdHi = static_cast<u16>((DSP_CMD_WRITE_FIFO_MASKED << 8) | (length & 0xFFu));
    if (sendCommandLocked(cmdLo, cmdHi, static_cast<u16>(value & 0xFFFFu), 0, true))
    {
        sFifoWriteIdx[ch] = dsp_read16(static_cast<u16>(sDspIpcAddr + (ch == 0 ? DSP_IPC_OFF_FIFO_WRITE_A : DSP_IPC_OFF_FIFO_WRITE_B))) & DSP_FIFO_WORD_MASK;
    }
    dspUnlockIrqs(cpsr);
}

void gbas_dspWriteFifoDmaBurst(u32 fifoChannel, u32 dmaChannelIdx, const u32* words4)
{
    u32 fCh = fifoChannel & 1u;
    u32 dCh = dmaChannelIdx & 1u;
    u32 cpsr = dspLockIrqs();

    u16 fifoBase = static_cast<u16>(sDspIpcAddr + (fCh == 0 ? DSP_IPC_OFF_FIFO_A : DSP_IPC_OFF_FIFO_B));
    u16 idx = sFifoWriteIdx[fCh] & DSP_FIFO_WORD_MASK;
    u32 firstWords = DSP_FIFO_WORDS - idx;
    if (firstWords > 4u)
        firstWords = 4u;
    u32 secondWords = 4u - firstWords;

    const auto* hw = reinterpret_cast<const u16*>(words4);
    dsp_fifoWriteData(hw, static_cast<u16>(fifoBase + (idx << 1)), firstWords << 1);
    if (secondWords > 0)
    {
        dsp_fifoWriteData(hw + (firstWords << 1), fifoBase, secondWords << 1);
    }

    u16 newIdx = static_cast<u16>((idx + 4u) & DSP_FIFO_WORD_MASK);
    sFifoWriteIdx[fCh] = newIdx;
    dsp_write16(static_cast<u16>(sDspIpcAddr + (fCh == 0 ? DSP_IPC_OFF_FIFO_WRITE_A : DSP_IPC_OFF_FIFO_WRITE_B)), newIdx);
    // Clear dmaReq AFTER fifoWriteIdx is updated so DSP never double-triggers
    dsp_write16(static_cast<u16>(sDspIpcAddr + (dCh == 0 ? DSP_IPC_OFF_DMA_REQ_A : DSP_IPC_OFF_DMA_REQ_B)), 0u);

    dspUnlockIrqs(cpsr);
}

bool gbas_dspIsDmaRequested(u32 channel)
{
    u32 ch = channel & 1u;
    u32 cpsr = dspLockIrqs();
    u16 req = dsp_read16(static_cast<u16>(sDspIpcAddr + (ch == 0 ? DSP_IPC_OFF_DMA_REQ_A : DSP_IPC_OFF_DMA_REQ_B)));
    dspUnlockIrqs(cpsr);
    return req != 0;
}

void gbas_dspClearDmaReq(u32 channel)
{
    if (!sDspBooted)
        return;
    u32 ch = channel & 1u;
    u32 cpsr = dspLockIrqs();
    dsp_write16(static_cast<u16>(sDspIpcAddr + (ch == 0 ? DSP_IPC_OFF_DMA_REQ_A : DSP_IPC_OFF_DMA_REQ_B)), 0u);
    dspUnlockIrqs(cpsr);
}

u32 gbas_dspReadSoundCntX(void)
{
    if (!gGbaSoundShared.masterEnable)
        return 0u;

    u32 cpsr = dspLockIrqs();
    u16 val = dsp_read16(static_cast<u16>(sDspIpcAddr + DSP_IPC_OFF_SOUNDCNT_X));
    dspUnlockIrqs(cpsr);
    return (val & 0x0Fu) | 0x80u;
}

void gbas_dspIrqHandler(void)
{
    if (!gGbaSoundUseDsp)
    {
        DSP_REG_PCLEAR = 0xFFFFu;
        return;
    }

    // Drain semaphore bits in a loop so the combined DSP IRQ line drops cleanly
    // to 0 before returning, guaranteeing a clean rising edge for the next IRQ.
    for (u32 iter = 0; iter < 4u; ++iter)
    {
        dsp_spinWait();
        u16 sem = DSP_REG_SEM & DSP_SEM_DMA_MASK;
        if (sem == 0)
            break;
        DSP_REG_PCLEAR = sem;
        // Ack DS REG_IF bit 24 after clearing semaphore to avoid spurious double-entry
        *(vu32*)0x04000214u = DS_IRQ_DSP;
        ++sDmaIrqCount;

        if (sem & DSP_SEM_DMA_A)
        {
            dma_dmaSoundDsp(1u);
        }
        if (sem & DSP_SEM_DMA_B)
        {
            dma_dmaSoundDsp(2u);
        }
    }

    // Re-arm edge-triggered DSP semaphore IRQ (matches GBARunner2 irq.s):
    // if a second semaphore bit arrived concurrently before clearing, toggling
    // PMASK guarantees a fresh 0->1 rising edge on DS IRQ #24.
    DSP_REG_PMASK = 0xFFFFu;
    dsp_spinWait();
    DSP_REG_PMASK = static_cast<u16>(~DSP_SEM_DMA_MASK);
}
