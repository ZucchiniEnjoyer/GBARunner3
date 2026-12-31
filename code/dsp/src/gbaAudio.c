#include "teak/teak.h"
#include "GbaSoundDspProtocol.h"
#include "gbaTimer.h"
#include "dmgAudio.h"
#include "ipc.h"
#include "gbaAudio.h"

typedef struct
{
    vu16 curPlaySamplesLo;
    vu16 curPlaySamplesHi;
    vu16 curPlaySampleCount;
    vu16 timerIdx;
    vu16 volume;
    vu16 enables;
    vs16 curSample;
} gbaa_direct_channel_t;

static gbaa_direct_channel_t sDirectChannels[2];
static gbat_t sTimers[2];
static vu16 sPaused = TRUE;
static vu16 sIs47kHz = FALSE;

// Static buffers (never pass stack variable addresses on llvm-teak!)
static s16 sDmgSamp[2];
static u16 sPendingSemBits;

static void resetDirectChannel(u16 chIdx)
{
    gbaa_direct_channel_t* chan = &sDirectChannels[chIdx];
    chan->curPlaySamplesLo = 0;
    chan->curPlaySamplesHi = 0;
    chan->curPlaySampleCount = 0;
    chan->curSample = 0;

    vu16* fifo = (chIdx == 0) ? gDspIpc.fifoA : gDspIpc.fifoB;
    for (u16 i = 0; i < 16; i++)
    {
        fifo[i] = 0;
    }

    gDspIpc.fifoReadIdx[chIdx] = 0;
    gDspIpc.fifoWriteIdx[chIdx] = 0;
    gDspIpc.dmaReq[chIdx] = 0;
}

static void resetAllAudioState(void)
{
    gbat_initTimer(&sTimers[0]);
    gbat_initTimer(&sTimers[1]);

    for (u16 ch = 0; ch < 2; ch++)
    {
        sDirectChannels[ch].timerIdx = 0;
        sDirectChannels[ch].volume = 0;
        sDirectChannels[ch].enables = 0;
        resetDirectChannel(ch);
    }

    dmga_init();
    REG_APBP_PSEM = 0;
}

void gbaa_init(void)
{
    sPaused = TRUE;
    sIs47kHz = FALSE;
    gbat_setSampleRate47kHz(FALSE);
    dmga_setSampleRate47kHz(FALSE);
    resetAllAudioState();
}

void gbaa_setupBtdmp(void)
{
    REG_BTDMP_TRANSMIT_UNK20(0) = 0xFu | (2u << 8);
    REG_BTDMP_TRANSMIT_UNK22(0) = 0x1004u;
    REG_BTDMP_TRANSMIT_UNK24(0) = 4u;
    REG_BTDMP_TRANSMIT_UNK26(0) = 0x21u;
    REG_BTDMP_TRANSMIT_UNK28(0) = 0u;
    REG_BTDMP_TRANSMIT_UNK2A(0) = 0u;

    btdmp_disableTransmit(0);
    btdmp_flushTransmitFifo(0);

    // Route BTDMP0 level-triggered IRQ to INT1, kept disabled while sPaused == TRUE
    REG_ICU_IRQ_DISABLE |= ICU_IRQ_MASK_BTDMP0;
    REG_ICU_IRQ_ACK = ICU_IRQ_MASK_BTDMP0;
    REG_ICU_IRQ_INT1 = ICU_IRQ_MASK_BTDMP0;
    REG_ICU_IRQ_MODE &= ~ICU_IRQ_MASK_BTDMP0;
    REG_ICU_IRQ_POLARITY &= ~ICU_IRQ_MASK_BTDMP0;
    cpu_enableInt1();
}

static void setPausedInternal(u16 paused)
{
    if (paused)
    {
        sPaused = TRUE;
        gDspIpc.statusFlags |= DSP_STATUS_PAUSED;
        REG_ICU_IRQ_DISABLE |= ICU_IRQ_MASK_BTDMP0;
        REG_ICU_IRQ_ACK = ICU_IRQ_MASK_BTDMP0;
        btdmp_disableTransmit(0);
        btdmp_flushTransmitFifo(0);
    }
    else
    {
        sPaused = FALSE;
        gDspIpc.statusFlags &= (u16)~DSP_STATUS_PAUSED;
        btdmp_disableTransmit(0);
        btdmp_flushTransmitFifo(0);
        REG_ICU_IRQ_ACK = ICU_IRQ_MASK_BTDMP0;
        REG_ICU_IRQ_DISABLE &= ~ICU_IRQ_MASK_BTDMP0;
        btdmp_enableTransmit(0);
    }
}

static s16 updateDirectChannel(u16 chIdx, u16 timerOverflows)
{
    gbaa_direct_channel_t* chan = &sDirectChannels[chIdx];
    if (timerOverflows == 0 || timerOverflows > 10)
    {
        return chan->curSample;
    }

    vu16* fifo = (chIdx == 0) ? gDspIpc.fifoA : gDspIpc.fifoB;
    u32 samples = ((u32)chan->curPlaySamplesHi << 16) | (u32)chan->curPlaySamplesLo;
    u16 sampleCount = chan->curPlaySampleCount;

    for (u16 i = 0; i < timerOverflows; i++)
    {
        u16 readIdx = gDspIpc.fifoReadIdx[chIdx] & DSP_FIFO_WORD_MASK;
        u16 writeIdx = gDspIpc.fifoWriteIdx[chIdx] & DSP_FIFO_WORD_MASK;
        u16 fifoWords = (writeIdx - readIdx) & DSP_FIFO_WORD_MASK;

        if (!(fifoWords & 4u) && !gDspIpc.dmaReq[chIdx])
        {
            gDspIpc.dmaReq[chIdx] = 1;
            sPendingSemBits |= (u16)(1u << chIdx);
        }

        if (sampleCount != 0)
        {
            samples >>= 8;
            sampleCount--;
        }
        else if (fifoWords != 0)
        {
            u16 wordOff = readIdx << 1;
            u16 lo = fifo[wordOff];
            u16 hi = fifo[wordOff + 1];
            samples = ((u32)hi << 16) | (u32)lo;
            sampleCount = 3;
            gDspIpc.fifoReadIdx[chIdx] = (readIdx + 1u) & DSP_FIFO_WORD_MASK;
        }
    }

    chan->curPlaySamplesLo = (u16)(samples & 0xFFFFu);
    chan->curPlaySamplesHi = (u16)(samples >> 16);
    chan->curPlaySampleCount = sampleCount;

    // Sign-extend low 8 bits (-128..+127)
    s16 samp = (s16)((samples & 0xFFu) << 8);
    samp >>= 8;
    chan->curSample = samp;
    return samp;
}

static s16 applyBiasAndClamp(s16 val)
{
    s16 biased = (s16)(val + 0x200);
    if (biased >= 0x400)
        biased = 0x3FF;
    else if (biased < 0)
        biased = 0;
    return (s16)((biased - 0x200) << 6);
}

void gbaa_updateMixer(void)
{
    s16 left = 0;
    s16 right = 0;

    if (!sPaused)
    {
        gDspIpc.sampleCountLo++;
        gbat_updateDirectSoundTimer(&sTimers[0]);
        gbat_updateDirectSoundTimer(&sTimers[1]);

        if (dmga_isMasterEnabled())
        {
            sPendingSemBits = 0;

            u16 t0Ovf = sTimers[0].curNrOverflows;
            u16 t1Ovf = sTimers[1].curNrOverflows;

            s16 sampA = updateDirectChannel(0, sDirectChannels[0].timerIdx ? t1Ovf : t0Ovf);
            s16 sampB = updateDirectChannel(1, sDirectChannels[1].timerIdx ? t1Ovf : t0Ovf);

            if (sPendingSemBits)
            {
                apbp_setSemaphore(sPendingSemBits);
            }

            dmga_sample(sDmgSamp);
            left = sDmgSamp[0];
            right = sDmgSamp[1];

            sampA = (s16)(sampA << (sDirectChannels[0].volume ? 2 : 1));
            if (sDirectChannels[0].enables & 2u)
                left += sampA;
            if (sDirectChannels[0].enables & 1u)
                right += sampA;

            sampB = (s16)(sampB << (sDirectChannels[1].volume ? 2 : 1));
            if (sDirectChannels[1].enables & 2u)
                left += sampB;
            if (sDirectChannels[1].enables & 1u)
                right += sampB;
        }
    }

    s16 outL = applyBiasAndClamp(left);
    s16 outR = applyBiasAndClamp(right);

    while (REG_BTDMP_TRANSMIT_FIFO_STAT(0) & BTDMP_TRANSMIT_FIFO_STAT_FULL);
    REG_BTDMP_TRANSMIT_FIFO_DATA(0) = outL;
    while (REG_BTDMP_TRANSMIT_FIFO_STAT(0) & BTDMP_TRANSMIT_FIFO_STAT_FULL);
    REG_BTDMP_TRANSMIT_FIFO_DATA(0) = outR;

    REG_ICU_IRQ_ACK = ICU_IRQ_MASK_BTDMP0;
}

static void handleWriteReg(u16 regAddr, u16 length, u32 value)
{
    for (u16 i = 0; i < length; i++)
    {
        u16 byteVal = (u16)(value & 0xFFu);
        if (regAddr == 0x82u)
        {
            // SOUNDCNT_H low byte
            dmga_setMixVolume(byteVal & 3u);
            sDirectChannels[0].volume = (byteVal >> 2) & 1u;
            sDirectChannels[1].volume = (byteVal >> 3) & 1u;
        }
        else if (regAddr == 0x83u)
        {
            // SOUNDCNT_H high byte
            sDirectChannels[0].enables = byteVal & 3u;
            sDirectChannels[0].timerIdx = (byteVal >> 2) & 1u;
            if (byteVal & (1u << 3))
            {
                resetDirectChannel(0);
            }

            sDirectChannels[1].enables = (byteVal >> 4) & 3u;
            sDirectChannels[1].timerIdx = (byteVal >> 6) & 1u;
            if (byteVal & (1u << 7))
            {
                resetDirectChannel(1);
            }
        }
        else if (regAddr >= 0x60u && regAddr <= 0x9Fu)
        {
            dmga_writeReg(regAddr, byteVal);
        }
        regAddr++;
        value >>= 8;
    }
}

static void handleWriteFifoMasked(u16 cmdLo, u16 length, u16 argLo)
{
    u16 chIdx = cmdLo & 1u;
    u16 byteOff = (cmdLo >> 8) & 3u;
    vu16* fifo = (chIdx == 0) ? gDspIpc.fifoA : gDspIpc.fifoB;
    u16 wIdx = gDspIpc.fifoWriteIdx[chIdx] & DSP_FIFO_WORD_MASK;
    u16 wordOff = wIdx << 1;

    u32 oldVal = ((u32)fifo[wordOff + 1] << 16) | (u32)fifo[wordOff];
    u32 mask = (length == 1u) ? 0xFFUL : 0xFFFFUL;
    u32 shiftedVal = ((u32)argLo) << (byteOff * 8u);
    mask <<= (byteOff * 8u);

    oldVal = (oldVal & ~mask) | (shiftedVal & mask);
    fifo[wordOff] = (u16)(oldVal & 0xFFFFu);
    fifo[wordOff + 1] = (u16)(oldVal >> 16);
    gDspIpc.fifoWriteIdx[chIdx] = (wIdx + 1u) & DSP_FIFO_WORD_MASK;
}

void gbaa_handleCommand(u16 cmdLo, u16 cmdHi, u16 argLo, u16 argHi)
{
    u16 opcode = (cmdHi >> 8) & 0x0Fu;
    switch (opcode)
    {
        case DSP_CMD_WRITE_REG:
        {
            u16 length = cmdHi & 0xFFu;
            u32 value = ((u32)argHi << 16) | (u32)argLo;
            handleWriteReg(cmdLo, length, value);
            break;
        }
        case DSP_CMD_SET_PAUSE:
        {
            setPausedInternal(argLo & 1u);
            break;
        }
        case DSP_CMD_SET_TIMER_RELOAD:
        {
            u16 tmr = cmdLo & 1u;
            sTimers[tmr].reload = argLo;
            break;
        }
        case DSP_CMD_SET_TIMER_CONTROL:
        {
            u16 tmr = cmdLo & 1u;
            sTimers[tmr].control = argLo;
            if (!(argLo & GBAT_CONTROL_ENABLED))
            {
                sTimers[tmr].isStarted = 0;
            }
            break;
        }
        case DSP_CMD_SET_TIMER_32:
        {
            u16 tmr = cmdLo & 1u;
            sTimers[tmr].reload = argLo;
            sTimers[tmr].control = argHi;
            if (!(argHi & GBAT_CONTROL_ENABLED))
            {
                sTimers[tmr].isStarted = 0;
            }
            break;
        }
        case DSP_CMD_SET_SAMPLE_RATE:
        {
            sIs47kHz = (argLo & 1u) ? TRUE : FALSE;
            gbat_setSampleRate47kHz(sIs47kHz);
            dmga_setSampleRate47kHz(sIs47kHz);
            if (sIs47kHz)
                gDspIpc.statusFlags |= DSP_STATUS_RATE_47KHZ;
            else
                gDspIpc.statusFlags &= (u16)~DSP_STATUS_RATE_47KHZ;
            break;
        }
        case DSP_CMD_RESET:
        {
            setPausedInternal(TRUE);
            resetAllAudioState();
            if (!(argLo & 1u))
            {
                setPausedInternal(FALSE);
            }
            break;
        }
        case DSP_CMD_WRITE_FIFO_MASKED:
        {
            handleWriteFifoMasked(cmdLo, cmdHi & 0xFFu, argLo);
            break;
        }
        default:
            break;
    }
}
