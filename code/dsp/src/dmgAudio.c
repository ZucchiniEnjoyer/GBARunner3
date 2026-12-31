#include "teak/teak.h"
#include "GbaSoundDspProtocol.h"
#include "gbaTimer.h"
#include "ipc.h"
#include "dmg/dmgSweep.h"
#include "dmg/dmgEnvelope.h"
#include "dmgAudio.h"

// Channel 4 noise step per output sample (ticks << 7):
//   32.7285 kHz: 512 << 7 = 65536
//   47.6051 kHz: 352 << 7 = 45056
static u32 sNoiseTicksPerSample = 65536UL;

static vu16 sMasterEnable;

static gbat_t sFrameSeqTimer;
static vu16 sFrameSeqStep;

static vu16 sChannelLengthCounter[4];
static vu16 sChannelUseLen[4];
static vu16 sChannelFreq[4];
static vu16 sChannel3Volume;

static vu16 sChannel1Duty;
static vu16 sChannel2Duty;

static vu16 sChannel3IsMode64;
static vu16 sChannel3CurPlayBank;
static vu16 sChannel3IsEnabled;
static vu16 sChannel3WaveData[16];
static vu16 sChannel3Ptr;

static vu16 sChannel4Div;
static vu16 sChannel4Is7Bit;
static vu16 sChannel4ShiftFreq;
static vu16 sChannel4CounterLo;
static vu16 sChannel4CounterHi;
static vu16 sChannel4Lfsr;

static vu16 sChannelEnableL;
static vu16 sChannelEnableR;
static vu16 sMasterVolumeL;
static vu16 sMasterVolumeR;
static vu16 sMixVolume;

static vu16 sChannelPlaying;

static vu16 sChannel1PwmStep;
static vu16 sChannel2PwmStep;

static gbat_t sChannel1Timer;
static gbat_t sChannel2Timer;
static gbat_t sChannel3Timer;

static vu16 sChannel1Hi;
static vu16 sChannel2Hi;
static vs16 sChannel3Sample;
static vu16 sChannel4Hi;

static dmga_sweep_t sChannel1Sweep;
static dmga_envelope_t sChannel1Env;
static dmga_envelope_t sChannel2Env;
static dmga_envelope_t sChannel4Env;

void dmga_setSampleRate47kHz(u16 is47kHz)
{
    sNoiseTicksPerSample = is47kHz ? 45056UL : 65536UL;
}

u16 dmga_isMasterEnabled(void)
{
    return sMasterEnable;
}

static void publishSoundCntX(void)
{
    gDspIpc.soundCntX = (sChannelPlaying & 0x0Fu) | (sMasterEnable ? 0x80u : 0u);
}

static void resetRegistersKeepWaveRam(void)
{
    sFrameSeqStep = 0;

    for (u16 i = 0; i < 4; i++)
    {
        sChannelLengthCounter[i] = 0;
        sChannelUseLen[i] = FALSE;
        sChannelFreq[i] = 0;
    }
    sChannel3Volume = 0;

    sChannel1Duty = 0;
    sChannel2Duty = 0;

    sChannel3IsMode64 = FALSE;
    sChannel3CurPlayBank = 0;
    sChannel3IsEnabled = FALSE;
    sChannel3Ptr = 0;

    sChannel4Div = 0;
    sChannel4Is7Bit = FALSE;
    sChannel4ShiftFreq = 0;
    sChannel4CounterLo = 0;
    sChannel4CounterHi = 0;
    sChannel4Lfsr = 0;

    sChannelEnableL = 0;
    sChannelEnableR = 0;
    sMasterVolumeL = 0;
    sMasterVolumeR = 0;
    sMixVolume = 0;

    sChannelPlaying = 0;
    sMasterEnable = FALSE;

    sChannel1PwmStep = 0;
    sChannel2PwmStep = 0;
    sChannel1Hi = 0;
    sChannel2Hi = 0;
    sChannel3Sample = 0;
    sChannel4Hi = 0;

    gbat_initTimer(&sChannel1Timer);
    sChannel1Timer.reload = (u16)(-16 * 2048);
    sChannel1Timer.control = GBAT_CONTROL_ENABLED;

    gbat_initTimer(&sChannel2Timer);
    sChannel2Timer.reload = (u16)(-16 * 2048);
    sChannel2Timer.control = GBAT_CONTROL_ENABLED;

    gbat_initTimer(&sChannel3Timer);
    sChannel3Timer.reload = (u16)(-8 * 2048);
    sChannel3Timer.control = GBAT_CONTROL_ENABLED;

    // 512 Hz frame sequencer timer (16.777216 MHz / 32768 = 512 Hz)
    gbat_initTimer(&sFrameSeqTimer);
    sFrameSeqTimer.reload = (u16)(-32768);
    sFrameSeqTimer.control = GBAT_CONTROL_ENABLED;

    dmga_writeSweep(&sChannel1Sweep, 0);
    dmga_writeEnvelope(&sChannel1Env, 0);
    dmga_writeEnvelope(&sChannel2Env, 0);
    dmga_writeEnvelope(&sChannel4Env, 0);

    publishSoundCntX();
}

void dmga_init(void)
{
    for (u16 i = 0; i < 16; i++)
    {
        sChannel3WaveData[i] = 0;
    }
    resetRegistersKeepWaveRam();
}

static void updateChannelFreq(u16 channel)
{
    switch (channel)
    {
        case 0:
            sChannel1Timer.reload = (u16)(-16 * (2048 - sChannelFreq[0]));
            break;
        case 1:
            sChannel2Timer.reload = (u16)(-16 * (2048 - sChannelFreq[1]));
            break;
        case 2:
            sChannel3Timer.reload = (u16)(-8 * (2048 - sChannelFreq[2]));
            break;
        default:
            break;
    }
}

static void startChannel(u16 channel)
{
    sChannelPlaying |= (u16)(1u << channel);
    publishSoundCntX();
}

static void stopChannel(u16 channel)
{
    sChannelPlaying &= (u16)~(1u << channel);
    if (channel == 2)
    {
        sChannel3Sample = 0;
    }
    publishSoundCntX();
}

static void frameSeqUpdateLength(void)
{
    for (u16 i = 0; i < 4; i++)
    {
        if (sChannelUseLen[i] && sChannelLengthCounter[i])
        {
            if (--sChannelLengthCounter[i] == 0)
            {
                stopChannel(i);
            }
        }
    }
}

static void frameSeqUpdateVolume(void)
{
    if (sChannelPlaying & 1)
        dmga_updateEnvelope(&sChannel1Env);
    if (sChannelPlaying & 2)
        dmga_updateEnvelope(&sChannel2Env);
    if (sChannelPlaying & 8)
        dmga_updateEnvelope(&sChannel4Env);
}

static void frameSeqUpdateSweep(void)
{
    if (sChannel1Sweep.enabled)
    {
        if (--sChannel1Sweep.step == 0)
        {
            if (!dmga_updateSweep(&sChannel1Sweep, 0, &sChannelFreq[0]))
            {
                stopChannel(0);
            }
            updateChannelFreq(0);
        }
    }
}

static void frameSeqUpdate(void)
{
    if ((sFrameSeqStep & 1) == 0)
        frameSeqUpdateLength();
    if ((sFrameSeqStep & 3) == 2)
        frameSeqUpdateSweep();
    if (sFrameSeqStep == 7)
        frameSeqUpdateVolume();

    sFrameSeqStep = (sFrameSeqStep + 1) & 7;
}

static u16 evalDutyHigh(u16 duty, u16 step)
{
    switch (duty)
    {
        case 0: return step == 7;
        case 1: return step == 0 || step == 7;
        case 2: return step == 0 || step >= 5;
        default: return step != 0 && step != 7;
    }
}

static void updateChannel1(void)
{
    if (!(sChannelPlaying & 1) || sChannel1Env.dead == 2)
        return;
    gbat_updateTimer(&sChannel1Timer);
    u16 overflows = sChannel1Timer.curNrOverflows;
    if (overflows)
    {
        u16 step = (sChannel1PwmStep + overflows - 1) & 7;
        sChannel1Hi = evalDutyHigh(sChannel1Duty, step);
        sChannel1PwmStep = (step + 1) & 7;
    }
}

static void updateChannel2(void)
{
    if (!(sChannelPlaying & 2) || sChannel2Env.dead == 2)
        return;
    gbat_updateTimer(&sChannel2Timer);
    u16 overflows = sChannel2Timer.curNrOverflows;
    if (overflows)
    {
        u16 step = (sChannel2PwmStep + overflows - 1) & 7;
        sChannel2Hi = evalDutyHigh(sChannel2Duty, step);
        sChannel2PwmStep = (step + 1) & 7;
    }
}

static void updateChannel3(void)
{
    if (!(sChannelPlaying & 4))
        return;
    gbat_updateTimer(&sChannel3Timer);
    u16 overflows = sChannel3Timer.curNrOverflows;
    if (!overflows)
        return;

    u16 ptr = sChannel3Ptr;
    if (overflows > 1)
    {
        ptr += overflows - 1;
        if (sChannel3IsMode64)
            ptr &= 0x3Fu;
        else
            ptr = (ptr & 0x1Fu) + (sChannel3CurPlayBank ? 32u : 0u);
    }

    u16 samps = sChannel3WaveData[ptr >> 2];
    if (ptr & 2)
        samps >>= 8;
    if (!(ptr & 1))
        samps >>= 4;

    // Centered signed wave sample in [-15..+15] scaled by wave volume (0, 4, 8, 12, 16)
    // Use shift-and-add (avoids llvm-teak i40 mul ISel failure on volatile globals)
    s16 nib = (s16)(samps & 0xFu);
    s16 centered = (s16)((nib << 1) - 15);
    u16 ch3Vol = sChannel3Volume;
    if (ch3Vol == 16u)
        sChannel3Sample = centered;
    else if (ch3Vol == 12u)
        sChannel3Sample = (s16)(((centered << 1) + centered) >> 2);
    else if (ch3Vol == 8u)
        sChannel3Sample = (s16)(centered >> 1);
    else if (ch3Vol == 4u)
        sChannel3Sample = (s16)(centered >> 2);
    else
        sChannel3Sample = 0;

    ptr++;
    if (sChannel3IsMode64)
        ptr &= 0x3Fu;
    else
        ptr = (ptr & 0x1Fu) + (sChannel3CurPlayBank ? 32u : 0u);
    sChannel3Ptr = ptr;
}

static void updateChannel4(void)
{
    if (!(sChannelPlaying & 8) || sChannel4Env.dead == 2)
        return;
    if (sChannel4ShiftFreq >= 14)
        return;

    u32 cycles = (u32)(sChannel4Div ? (sChannel4Div * 2) : 1);
    cycles <<= (sChannel4ShiftFreq + 12);

    u32 counter = ((u32)sChannel4CounterHi << 16) | (u32)sChannel4CounterLo;
    counter += sNoiseTicksPerSample;

    u16 xorMask = sChannel4Is7Bit ? 0x60u : 0x6000u;
    while (counter >= cycles)
    {
        counter -= cycles;
        u16 lfsr = sChannel4Lfsr;
        u16 lsb = lfsr & 1u;
        sChannel4Hi = lsb;
        lfsr >>= 1;
        if (lsb)
            lfsr ^= xorMask;
        sChannel4Lfsr = lfsr;
    }

    sChannel4CounterLo = (u16)(counter & 0xFFFFu);
    sChannel4CounterHi = (u16)(counter >> 16);
}

static s16 mulMasterVol(s16 x, u16 vol)
{
    u16 factor = (vol & 7u) + 1u; // 1..8
    s16 acc = 0;
    if (factor & 1u) acc = (s16)(acc + x);
    if (factor & 2u) acc = (s16)(acc + (s16)(x << 1));
    if (factor & 4u) acc = (s16)(acc + (s16)(x << 2));
    if (factor & 8u) acc = (s16)(acc + (s16)(x << 3));
    return acc;
}

void dmga_sample(s16* pSamp)
{
    if (!sMasterEnable)
    {
        pSamp[0] = 0;
        pSamp[1] = 0;
        return;
    }

    gbat_updateTimer(&sFrameSeqTimer);
    if (sFrameSeqTimer.curNrOverflows)
    {
        frameSeqUpdate();
    }

    updateChannel1();
    updateChannel2();
    updateChannel3();
    updateChannel4();

    s16 left = 0;
    s16 right = 0;

    if ((sChannelPlaying & 1) && sChannel1Env.curVolume)
    {
        s16 vol = (s16)sChannel1Env.curVolume;
        s16 samp = sChannel1Hi ? vol : (s16)(-vol);
        if (sChannelEnableL & 1) left += samp;
        if (sChannelEnableR & 1) right += samp;
    }

    if ((sChannelPlaying & 2) && sChannel2Env.curVolume)
    {
        s16 vol = (s16)sChannel2Env.curVolume;
        s16 samp = sChannel2Hi ? vol : (s16)(-vol);
        if (sChannelEnableL & 2) left += samp;
        if (sChannelEnableR & 2) right += samp;
    }

    if (sChannelPlaying & 4)
    {
        s16 samp = sChannel3Sample;
        if (sChannelEnableL & 4) left += samp;
        if (sChannelEnableR & 4) right += samp;
    }

    if ((sChannelPlaying & 8) && sChannel4Env.curVolume)
    {
        s16 vol = (s16)sChannel4Env.curVolume;
        s16 samp = sChannel4Hi ? vol : (s16)(-vol);
        if (sChannelEnableL & 8) left += samp;
        if (sChannelEnableR & 8) right += samp;
    }

    // Peak-to-peak matches GBA hardware: ±15 * 4 * 8 >> (4 - mixVol) = ±120 at 100% per channel
    left <<= 2;
    right <<= 2;

    left = mulMasterVol(left, sMasterVolumeL);
    right = mulMasterVol(right, sMasterVolumeR);

    u16 mixVol = sMixVolume;
    if (mixVol > 2)
        mixVol = 2;
    u16 shift = 4 - mixVol;
    left >>= shift;
    right >>= shift;

    pSamp[0] = left;
    pSamp[1] = right;
}

void dmga_writeReg(u16 reg, u16 val)
{
    val &= 0xFFu;
    if (!sMasterEnable && reg != 0x84 && reg < 0x90)
        return;

    switch (reg)
    {
        case 0x60: // NR10
            if (!dmga_writeSweep(&sChannel1Sweep, val))
                stopChannel(0);
            break;
        case 0x62: // NR11
            sChannelLengthCounter[0] = 64 - (val & 0x3Fu);
            sChannel1Duty = val >> 6;
            break;
        case 0x63: // NR12
            if (!dmga_writeEnvelope(&sChannel1Env, val))
                stopChannel(0);
            break;
        case 0x64: // NR13
            sChannelFreq[0] = (sChannelFreq[0] & 0x700u) | val;
            updateChannelFreq(0);
            break;
        case 0x65: // NR14
            sChannelFreq[0] = (sChannelFreq[0] & 0xFFu) | ((val & 7u) << 8);
            updateChannelFreq(0);
            sChannelUseLen[0] = (val >> 6) & 1u;
            if (val & 0x80u)
            {
                if (sChannelLengthCounter[0] == 0)
                    sChannelLengthCounter[0] = 64;
                sChannel1Timer.isStarted = 0;
                sChannel1Sweep.realFreq = sChannelFreq[0];
                dmga_resetSweep(&sChannel1Sweep);
                u16 playing = dmga_resetEnvelope(&sChannel1Env);
                if (playing && sChannel1Sweep.shift)
                    playing = dmga_updateSweep(&sChannel1Sweep, TRUE, &sChannelFreq[0]);
                if (playing)
                    startChannel(0);
                else
                    stopChannel(0);
            }
            break;

        case 0x68: // NR21
            sChannelLengthCounter[1] = 64 - (val & 0x3Fu);
            sChannel2Duty = val >> 6;
            break;
        case 0x69: // NR22
            if (!dmga_writeEnvelope(&sChannel2Env, val))
                stopChannel(1);
            break;
        case 0x6C: // NR23
            sChannelFreq[1] = (sChannelFreq[1] & 0x700u) | val;
            updateChannelFreq(1);
            break;
        case 0x6D: // NR24
            sChannelFreq[1] = (sChannelFreq[1] & 0xFFu) | ((val & 7u) << 8);
            updateChannelFreq(1);
            sChannelUseLen[1] = (val >> 6) & 1u;
            if (val & 0x80u)
            {
                if (sChannelLengthCounter[1] == 0)
                    sChannelLengthCounter[1] = 64;
                sChannel2Timer.isStarted = 0;
                if (dmga_resetEnvelope(&sChannel2Env))
                    startChannel(1);
                else
                    stopChannel(1);
            }
            break;

        case 0x70: // NR30
            sChannel3IsMode64 = (val >> 5) & 1u;
            sChannel3CurPlayBank = (val >> 6) & 1u;
            sChannel3IsEnabled = (val >> 7) & 1u;
            if (!sChannel3IsEnabled)
                stopChannel(2);
            break;
        case 0x72: // NR31
            sChannelLengthCounter[2] = 256 - val;
            break;
        case 0x73: // NR32
            if (val & 0x80u)
                sChannel3Volume = 12; // 75%
            else
            {
                u16 vol = (val >> 5) & 3u;
                if (vol == 0)
                    sChannel3Volume = 0;
                else if (vol == 1)
                    sChannel3Volume = 16;
                else if (vol == 2)
                    sChannel3Volume = 8;
                else
                    sChannel3Volume = 4;
            }
            break;
        case 0x74: // NR33
            sChannelFreq[2] = (sChannelFreq[2] & 0x700u) | val;
            updateChannelFreq(2);
            break;
        case 0x75: // NR34
            sChannelFreq[2] = (sChannelFreq[2] & 0xFFu) | ((val & 7u) << 8);
            updateChannelFreq(2);
            sChannelUseLen[2] = (val >> 6) & 1u;
            if (val & 0x80u)
            {
                if (sChannelLengthCounter[2] == 0)
                    sChannelLengthCounter[2] = 256;
                sChannel3Timer.isStarted = 0;
                if (sChannel3IsEnabled)
                {
                    sChannel3Ptr = sChannel3CurPlayBank ? 32u : 0u;
                    startChannel(2);
                }
            }
            break;

        case 0x78: // NR41
            sChannelLengthCounter[3] = 64 - (val & 0x3Fu);
            break;
        case 0x79: // NR42
            if (!dmga_writeEnvelope(&sChannel4Env, val))
                stopChannel(3);
            break;
        case 0x7C: // NR43
            sChannel4Div = val & 7u;
            sChannel4Is7Bit = (val >> 3) & 1u;
            sChannel4ShiftFreq = (val >> 4) & 0xFu;
            break;
        case 0x7D: // NR44
            sChannelUseLen[3] = (val >> 6) & 1u;
            if (val & 0x80u)
            {
                if (sChannelLengthCounter[3] == 0)
                    sChannelLengthCounter[3] = 64;
                sChannel4CounterLo = 0;
                sChannel4CounterHi = 0;
                sChannel4Lfsr = sChannel4Is7Bit ? 0x7Fu : 0x7FFFu;
                if (dmga_resetEnvelope(&sChannel4Env))
                    startChannel(3);
                else
                    stopChannel(3);
            }
            break;

        case 0x80: // NR50
            sMasterVolumeL = (val >> 4) & 7u;
            sMasterVolumeR = val & 7u;
            break;
        case 0x81: // NR51
            sChannelEnableL = (val >> 4) & 0xFu;
            sChannelEnableR = val & 0xFu;
            break;

        case 0x84: // NR52 (SOUNDCNT_X)
            if (!(val & 0x80u))
            {
                resetRegistersKeepWaveRam();
            }
            else
            {
                sMasterEnable = TRUE;
                publishSoundCntX();
            }
            break;

        case 0x90:
        case 0x91:
        case 0x92:
        case 0x93:
        case 0x94:
        case 0x95:
        case 0x96:
        case 0x97:
        case 0x98:
        case 0x99:
        case 0x9A:
        case 0x9B:
        case 0x9C:
        case 0x9D:
        case 0x9E:
        case 0x9F:
        {
            u16 bankOffset = (1u - sChannel3CurPlayBank) * 8u;
            vu16* waveData = &sChannel3WaveData[bankOffset + ((reg & 0xFu) >> 1)];
            if (reg & 1u)
                *waveData = (*waveData & 0x00FFu) | (val << 8);
            else
                *waveData = (*waveData & 0xFF00u) | val;
            break;
        }
        default:
            break;
    }
}

void dmga_setMixVolume(u16 mixVolume)
{
    sMixVolume = mixVolume & 3u;
}
