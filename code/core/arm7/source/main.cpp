#include "common.h"
#include <libtwl/ipc/ipcFifo.h>
#include <libtwl/ipc/ipcFifoSystem.h>
#include <libtwl/ipc/ipcSync.h>
#include <libtwl/sys/sysPower.h>
#include <libtwl/sys/swi.h>
#include <libtwl/mem/memSwap.h>
#include <libtwl/rtos/rtosIrq.h>
#include <libtwl/rtos/rtosThread.h>
#include <libtwl/rtos/rtosEvent.h>
#include <libtwl/sound/sound.h>
#include <libtwl/sound/soundChannel.h>
#include <libtwl/sio/sio.h>
#include <libtwl/gfx/gfxStatus.h>
#include <libtwl/i2c/i2cMcu.h>
#include <libtwl/spi/spiPmic.h>
#include <libtwl/spi/spiCodec.h>
#include "IpcServices/FsIpcService.h"
#include "IpcServices/GbaSoundIpcService.h"
#include "IpcServices/SystemIpcService.h"
#include "IpcServices/GbaSaveIpcService.h"
#include "Arm7State.h"
#include "BiosSwi.h"
#include "ExitMode.h"
#include "FramerateAdjustment.h"
#include "Sound/GbaSound7.h"
#include "Sound/GbSound.h"
#include "Sound/SoundThread.h"
#include "SystemShared.h"
#include "mmc/tmio.h"

#define ARM7_REG_KEYCNT                 (*(vu16*)0x04000132)
#define ARM7_REG_KEYXY                  (*(vu16*)0x04000136)
#define ARM7_REG_SNDEXCNT               (*(vu16*)0x04004700)
#define SNDEXCNT_MUTE_BIT               (1u << 14)

#define LID_SLEEP_DEBOUNCE_FRAMES       10
#define SLEEP_SAVE_FLUSH_TIMEOUT_FRAMES 120
#define SLEEP_WAKE_STABILIZE_LOOPS      838000

enum class SleepSource
{
    Lid,
    GbaStop
};

static FsIpcService sFsIpcService;
static GbaSoundIpcService sGbaSoundIpcService;
static SystemIpcService sSystemIpcService;
static GbaSaveIpcService sGbaSaveIpcService;
static rtos_event_t sVBlankEvent;
static volatile u8 sMcuIrqFlag = false;
static Arm7State sState;
static ExitMode sExitMode;
static SleepSource sSleepSource;
static u32 sLidClosedFrames = 0;
static u32 sSaveFlushWaitFrames = 0;
static u32 sRtcUpdateFrameCounter = 0;
static volatile bool sMenuAudioPaused = false;
static u32 sMenuSavedSoundCnt = 0;
static u16 sMenuSavedSndExCnt = 0;

struct BootStub
{
    u64 bootsig;
    void (*arm9reboot)(void);
    void (*arm7reboot)(void);
    u32 bootaddr;
    u32 bootsize;
};

static constexpr u64 kBootStubMagic = 0x62757473746F6F62ULL;

static inline void rtcDelay1us(void)
{
    swi_waitByLoop(8);
}

static void rtcStartTransfer(void)
{
    sio_setGpioMode(RCNT0_L_MODE_GPIO);
    sio_setRtcPins(
        RCNT1_DIR_RTC_CS_OUTPUT | RCNT1_DIR_RTC_SCK_OUTPUT | RCNT1_DIR_RTC_SIO_OUTPUT,
        RCNT1_DATA_RTC_SCK);
    rtcDelay1us();
    sio_setRtcChipSelect(true);
    rtcDelay1us();
}

static void rtcEndTransfer(void)
{
    rtcDelay1us();
    sio_setRtcChipSelect(false);
    rtcDelay1us();
}

static void rtcSendByte(u32 byte)
{
    sio_setRtcPins(
        RCNT1_DIR_RTC_CS_OUTPUT | RCNT1_DIR_RTC_SCK_OUTPUT | RCNT1_DIR_RTC_SIO_OUTPUT,
        RCNT1_DATA_RTC_CS | RCNT1_DATA_RTC_SCK);
    for (u32 i = 0; i < 8; ++i)
    {
        u32 bit = (byte >> i) & 1u;
        REG_RCNT1 = (REG_RCNT1 & ~(RCNT1_DATA_RTC_SIO | RCNT1_DATA_RTC_SCK)) | (bit ? RCNT1_DATA_RTC_SIO : 0);
        rtcDelay1us();
        REG_RCNT1 |= RCNT1_DATA_RTC_SCK;
        rtcDelay1us();
    }
}

static u8 rtcRecvByte(void)
{
    sio_setRtcPins(
        RCNT1_DIR_RTC_CS_OUTPUT | RCNT1_DIR_RTC_SCK_OUTPUT,
        RCNT1_DATA_RTC_CS | RCNT1_DATA_RTC_SCK);
    u32 result = 0;
    for (u32 i = 0; i < 8; ++i)
    {
        REG_RCNT1 &= ~(RCNT1_DATA_RTC_SIO | RCNT1_DATA_RTC_SCK);
        rtcDelay1us();
        u32 bit = REG_RCNT1 & RCNT1_DATA_RTC_SIO;
        REG_RCNT1 |= RCNT1_DATA_RTC_SCK;
        rtcDelay1us();
        result = (result >> 1) | (bit << 7);
    }
    return static_cast<u8>(result);
}

static void rtcReadRegRaw(u8 reg, u8* dst, u32 len)
{
    rtcStartTransfer();
    rtcSendByte(reg | 0x80u);
    for (u32 i = 0; i < len; ++i)
    {
        dst[i] = rtcRecvByte();
    }
    rtcEndTransfer();
}

static void publishRtcDateTime(system_shared_t* shared)
{
    if (!shared)
        return;

    u8 status1 = 0;
    u8 dt[7] = { 0 };
    rtcReadRegRaw(0x06, &status1, 1); // RTC_REG_STATUS1
    rtcReadRegRaw(0x26, dt, 7);       // RTC_REG_DATA1

    u8 hourBcd = dt[4] & 0x3Fu;
    if (!(status1 & 0x02u))
    {
        // Convert 12-hour BCD + PM flag (bit 6) to 24-hour BCD
        u32 h = ((hourBcd >> 4) & 0xFu) * 10u + (hourBcd & 0xFu);
        if (h == 12u)
            h = 0u;
        if (dt[4] & 0x40u)
            h += 12u;
        if (h > 23u)
            h = 0u;
        hourBcd = static_cast<u8>(((h / 10u) << 4) | (h % 10u));
    }

    u32 seq = shared->arm7ToArm9.rtcSeq;
    shared->arm7ToArm9.rtcSeq = seq + 1; // odd = update in progress
    shared->arm7ToArm9.rtcDateTime[0] = dt[0];
    shared->arm7ToArm9.rtcDateTime[1] = dt[1];
    shared->arm7ToArm9.rtcDateTime[2] = dt[2];
    shared->arm7ToArm9.rtcDateTime[3] = dt[3] & 0x07u;
    shared->arm7ToArm9.rtcDateTime[4] = hourBcd;
    shared->arm7ToArm9.rtcDateTime[5] = dt[5];
    shared->arm7ToArm9.rtcDateTime[6] = dt[6];
    shared->arm7ToArm9.rtcValid = 1;
    shared->arm7ToArm9.rtcSeq = seq + 2; // even = stable snapshot
}

static void publishBatteryInfo(system_shared_t* shared)
{
    if (!shared)
        return;

    u16 batt = 0;
    u32 cpsr = rtos_disableIrqs();
    if (isDSiMode())
    {
        u8 info = mcu_readReg(MCU_REG_POWER_INFO);
        batt = static_cast<u16>(BATTERY_FLAG_DSI_MODE | (info & (BATTERY_FLAG_CHARGING | BATTERY_LEVEL_MASK)));
    }
    else
    {
        bool low = pmic_isBatteryLow();
        bool ext = pmic_isExternalPowerConnected();
        batt = static_cast<u16>((ext ? BATTERY_FLAG_CHARGING : 0u) | (low ? 0x3u : 0xFu));
    }
    rtos_restoreIrqs(cpsr);
    shared->arm7ToArm9.arm7Battery = batt;
}

static void codecWriteMask(u8 reg, u8 mask, u8 value)
{
    u8 cur = codec_readRegister(reg);
    codec_writeRegister(reg, static_cast<u8>((cur & ~mask) | (value & mask)));
}

static void dsiTouchInit(void)
{
    if (!isDSiMode())
        return;

    u32 cpsr = rtos_disableIrqs();
    codec_setPage(CODEC_PAGE_3);
    codecWriteMask(0x0E, 0x80, 0x00); // disable TWL pen down during config
    codecWriteMask(0x02, 0x18, 0x18); // SAR ADC clock div 8
    codec_writeRegister(0x0F, 0xA0);  // scan mode timer
    codecWriteMask(0x0E, 0x38, 5 << 3);
    codecWriteMask(0x0E, 0x40, 0x00);
    codec_writeRegister(0x03, 0x8B);  // self conversion, scan XYZ, IRQ=3
    codecWriteMask(0x05, 0x07, 0x04); // panel voltage stabilization 30us
    codecWriteMask(0x04, 0x07, 0x06); // sense time 300us
    codecWriteMask(0x04, 0x70, 0x40); // precharge time 30us
    codecWriteMask(0x12, 0x07, 0x00); // debounce penup 0us
    codecWriteMask(0x0E, 0x80, 0x80); // enable TWL pen down
    rtos_restoreIrqs(cpsr);
}

static bool dsiTouchPenDown(void)
{
    u32 cpsr = rtos_disableIrqs();
    codec_setPage(CODEC_PAGE_3);
    u8 status = codec_readRegister(CODEC_REG_PAGE3_STATUS_1); // 0x09
    u8 penReg = codec_readRegister(0x0E);                     // TWL_PEN_DOWN
    rtos_restoreIrqs(cpsr);
    return ((status & 0xC0u) != 0x40u) && !(penReg & 0x02u);
}

extern "C" bool arm7_isMenuAudioPaused(void)
{
    return sMenuAudioPaused;
}

extern "C" void arm7_setMenuPaused(bool paused)
{
    if (paused)
    {
        if (sMenuAudioPaused)
            return;

        fps_stopFramerateAdjustment();
        gbas_setPaused(true);
        sndt_pause();
        gbs_pause();

        sMenuSavedSoundCnt = REG_SOUNDCNT;
        REG_SOUNDCNT = 0;

        if (isDSiMode())
        {
            sMenuSavedSndExCnt = ARM7_REG_SNDEXCNT;
            ARM7_REG_SNDEXCNT = sMenuSavedSndExCnt | SNDEXCNT_MUTE_BIT;
        }

        swi_changeSoundBias(0, 0x80);
        sMenuAudioPaused = true;
    }
    else
    {
        if (!sMenuAudioPaused)
            return;

        swi_changeSoundBias(1, 0x80);
        if (isDSiMode())
        {
            ARM7_REG_SNDEXCNT = sMenuSavedSndExCnt;
        }
        REG_SOUNDCNT = sMenuSavedSoundCnt;

        gbs_resume();
        sndt_resume();
        gbas_setPaused(false);
        fps_startFramerateAdjustment();
        sMenuAudioPaused = false;
    }
}

extern "C" u32 arm7_getBacklightLevel(void)
{
    u32 result = 0;
    u32 cpsr = rtos_disableIrqs();
    if (isDSiMode())
    {
        u8 lvl = mcu_readReg(MCU_REG_BACKLIGHT);
        if (lvl > 4)
            lvl = 4;
        result = (1u << 8) | lvl;
    }
    else
    {
        u8 reg = pmic_readRegister(PMIC_REG_BACKLIGHT);
        result = reg & PMIC_BACKLIGHT_MASK;
    }
    rtos_restoreIrqs(cpsr);
    return result;
}

extern "C" u32 arm7_setBacklightLevel(u32 level)
{
    u32 result = 0;
    u32 cpsr = rtos_disableIrqs();
    if (isDSiMode())
    {
        if (level > 4)
            level = 4;
        mcu_writeReg(MCU_REG_BACKLIGHT, static_cast<u8>(level));
        result = (1u << 8) | level;
    }
    else
    {
        if (level > 3)
            level = 3;
        u8 reg = pmic_readRegister(PMIC_REG_BACKLIGHT);
        reg = static_cast<u8>((reg & ~PMIC_BACKLIGHT_MASK) | level);
        pmic_writeRegister(PMIC_REG_BACKLIGHT, reg);
        result = level;
    }
    rtos_restoreIrqs(cpsr);
    return result;
}

extern "C" void arm7_exitToLauncher(bool tryBootstub)
{
    while (sFsIpcService.IsBusy())
    {
        swi_waitByLoop(1000);
    }

    arm7_setMenuPaused(true);

    // Unmute DSi SNDEXCNT & restore sound bias while REG_SOUNDCNT=0 so launcher has audio
    swi_changeSoundBias(1, 0x80);
    if (isDSiMode())
    {
        ARM7_REG_SNDEXCNT = sMenuSavedSndExCnt & ~SNDEXCNT_MUTE_BIT;
    }

    u32 cpsr = rtos_disableIrqs();
    pmic_setTopBacklightEnable(true);
    pmic_setBottomBacklightEnable(true);
    pmic_setPowerLedBlink(PMIC_CONTROL_POWER_LED_BLINK_NONE);
    rtos_restoreIrqs(cpsr);

    const volatile BootStub* bs = reinterpret_cast<const volatile BootStub*>(0x02FF4000);
    u32 arm9RebootAddr = reinterpret_cast<u32>(bs->arm9reboot);
    bool useBootstub = tryBootstub &&
                       bs->bootsig == kBootStubMagic &&
                       arm9RebootAddr >= 0x02000000u &&
                       arm9RebootAddr < 0x03000000u;

    // Disable ARM7 IRQs BEFORE replying to ARM9 so libtwl's FIFO IRQ handler
    // cannot steal bootstub's 0x0C04000C message from REG_IPC_FIFO_RX!
    rtos_disableIrqs();
    REG_IME = 0;

    if (isDSiMode())
    {
        TMIO_deinit();
        REG_IE2 = 0;
    }
    REG_IE = 0;

    // Stop all ARM7 DMAs, NDMAs (DSi), and timers
    for (u32 i = 0; i < 4; ++i)
    {
        *(vu32*)(0x040000B8u + i * 12u) = 0;
        *(vu16*)(0x04000102u + i * 4u) = 0;
        if (isDSiMode())
        {
            *(vu32*)(0x0400411Cu + i * 0x1Cu) = 0; // NDMAxCNT
        }
    }

    REG_IF = ~0u;
    if (isDSiMode())
    {
        REG_IF2 = ~0u;
    }

    // Clear ARM7 outgoing IPC_SYNC bits before replying so bootstub handshake starts at 0
    *(vu16*)0x04000180 = 0;

    // Send ACK directly to ARM9 via IPC FIFO
    while (ipc_isSendFifoFull());
    ipc_sendWordDirect(((useBootstub ? 1u : 0u) << IPC_FIFO_MSG_CHANNEL_BITS) | IPC_CHANNEL_SYSTEM);

    if (useBootstub)
    {
        // Partner handshake for devkitPro / TWiLightMenu++ bootstub hook7from9 (arm9reboot):
        // 1. Wait for hook7from9 to copy loader to VRAM, set 0x02FFFE34, and send 0x0C04000C via FIFO.
        *(vu16*)0x04000184 = (1u << 15) | (1u << 14); // enable FIFO, clear error
        while (true)
        {
            while (*(vu16*)0x04000184 & (1u << 8)); // wait while recv FIFO empty
            u32 msg = *(vu32*)0x04100000;           // REG_IPC_FIFO_RX
            if (msg == 0x0C04000Cu)
                break;
        }

        // 2. Sync with hook7from9 via REG_IPC_SYNC: ARM7 sends 1 -> waits 1 -> sends 0 -> waits 0.
        *(vu16*)0x04000180 = 0x0100u;
        while ((*(vu16*)0x04000180 & 0x000Fu) != 1u);
        *(vu16*)0x04000180 = 0x0000u;
        while ((*(vu16*)0x04000180 & 0x000Fu) != 0u);

        // 3. Jump directly to *(u32*)0x02FFFE34 (TWiLightMenu++ / nds-hb-menu loader in VRAM).
        // Do NOT use BIOS `swi 0x00`: on DSi (16 MB RAM), ARM7 BIOS SWI 0x00 reads the reset
        // vector from 0x027FFE34 (inside our 10 MB SD Cache!) instead of 0x02FFFE34.
        // Matches libnds swiSoftReset.s (`ldr r0, =0x02FFFE34; ldr r0, [r0]; bx r0`).
        u32 entryAddr = *reinterpret_cast<const volatile u32*>(0x02FFFE34);
        reinterpret_cast<void (*)(void)>(entryAddr)();
    }
    else
    {
        swi_waitByLoop(4000);
        if (isDSiMode())
        {
            mcu_setWarmBootFlag(true);
            mcu_hardReset();
        }
        else
        {
            pmic_shutdown();
        }
    }

    while (true);
}

static void vblankIrq(u32 irqMask)
{
    rtos_signalEvent(&sVBlankEvent);
}

static void mcuIrq(u32 irq2Mask)
{
    sMcuIrqFlag = true;
}

static void checkMcuIrq(void)
{
    // mcu only exists in DSi mode
    if (!isDSiMode())
        return;

    // check and ack the flag atomically
    if (!mem_swapByte(false, &sMcuIrqFlag))
        return;

    // check the irq mask
    u32 cpsr = rtos_disableIrqs();
    u32 irqMask = mcu_getIrqMask();
    rtos_restoreIrqs(cpsr);
    if (irqMask & MCU_IRQ_RESET)
    {
        // power button was released
        sExitMode = ExitMode::Reset;
        sState = Arm7State::ExitRequested;
    }
    else if (irqMask & MCU_IRQ_POWER_OFF)
    {
        // power button was held long to trigger a power off
        sExitMode = ExitMode::PowerOff;
        sState = Arm7State::ExitRequested;
    }
}

static void notifyArm7Ready()
{
    ipc_setArm7SyncBits(7);
}

static void signalSleepAck(void)
{
    rtos_signalEvent(&sVBlankEvent);
}

static void signalFsIdle(void)
{
    if (sState == Arm7State::SleepRequested)
    {
        rtos_signalEvent(&sVBlankEvent);
    }
}

static void initializeIpcServices()
{
    sFsIpcService.SetIdleCallback(signalFsIdle);
    sSystemIpcService.SetSleepAckCallback(signalSleepAck);
    sFsIpcService.Start();
    sGbaSoundIpcService.Start();
    sSystemIpcService.Start();
    sGbaSaveIpcService.Start();
}

static void initializeVBlankIrq()
{
    rtos_setIrqFunc(RTOS_IRQ_VBLANK, vblankIrq);
    rtos_enableIrqMask(RTOS_IRQ_VBLANK);
    gfx_setVBlankIrqEnabled(true);
}

static void initializeArm7()
{
    rtos_initIrq();
    rtos_startMainThread();

    while (ipc_getArm9SyncBits() != 0);

    ipc_initFifoSystem();

    // clear sound registers
    dmaFillWords(0, (void*)&REG_SOUNDxCNT(0), 0x100);

    pmic_setAmplifierEnable(true);
    sys_setSoundPower(true);

    readUserSettings();
    pmic_setPowerLedBlink(PMIC_CONTROL_POWER_LED_BLINK_NONE);

    sio_setGpioSiIrq(false);
    sio_setGpioMode(RCNT0_L_MODE_GPIO);

    if (isDSiMode())
    {
        TMIO_init();
        dsiTouchInit();
    }
    
    rtos_createEvent(&sVBlankEvent);
    initializeIpcServices();

    snd_setMasterVolume(127);
    snd_setMasterEnable(true);

    initializeVBlankIrq();

    if (isDSiMode())
    {
        rtos_setIrq2Func(RTOS_IRQ2_MCU, mcuIrq);
        rtos_enableIrq2Mask(RTOS_IRQ2_MCU);
    }

    fps_initializeFramerateAdjustment();
    fps_startFramerateAdjustment();

    notifyArm7Ready();
}

static inline bool isLidClosed(void)
{
    return (ARM7_REG_KEYXY & (1u << 7)) != 0;
}

static void sleepWakeIrq(u32 irqMask)
{
    // Mask all wake IRQs immediately so level-triggered IRQ_KEYS
    // cannot re-enter in an interrupt storm while buttons remain held.
    REG_IE = 0;
}

static void updateArm7SleepRequestedState();

static void checkSleepTriggers(void)
{
    system_shared_t* shared = sSystemIpcService.GetSystemShared();
    if (!shared)
        return;

    if (shared->arm9ToArm7.arm9State == ARM9_SLEEP_GBA_STOP)
    {
        sSleepSource = SleepSource::GbaStop;
        sSaveFlushWaitFrames = 0;
        sState = Arm7State::SleepRequested;
        // ARM9 has already turned off POWCNT_LCD and parked in WFI, so VBlank
        // may no longer fire; enter sleep state machine immediately.
        updateArm7SleepRequestedState();
        return;
    }

    if (isLidClosed())
    {
        if (sLidClosedFrames < LID_SLEEP_DEBOUNCE_FRAMES)
        {
            ++sLidClosedFrames;
        }
        if (sLidClosedFrames >= LID_SLEEP_DEBOUNCE_FRAMES)
        {
            sSleepSource = SleepSource::Lid;
            sSaveFlushWaitFrames = 0;
            sState = Arm7State::SleepRequested;
        }
    }
    else
    {
        sLidClosedFrames = 0;
    }
}

static void performHardwareSleep(system_shared_t* shared)
{
    bool wasMenuPaused = sMenuAudioPaused;
    u32 savedSoundCnt = 0;
    u16 savedSndExCnt = 0;

    // 1. Pause framerate adjustment and sound playback cleanly (no pops/hiss/desync)
    if (!wasMenuPaused)
    {
        fps_stopFramerateAdjustment();
        gbas_setPaused(true);
        sndt_pause();
        gbs_pause();

        savedSoundCnt = REG_SOUNDCNT;
        REG_SOUNDCNT = 0;

        if (isDSiMode())
        {
            savedSndExCnt = ARM7_REG_SNDEXCNT;
            ARM7_REG_SNDEXCNT = savedSndExCnt | SNDEXCNT_MUTE_BIT;
        }

        swi_changeSoundBias(0, 0x80);
    }

    // 2. Enter true DS/DSi hardware sleep (SWI 0x07 -> HALTCNT = 0xC0)
    u32 savedCpsr = rtos_disableIrqs();
    u32 savedIme = REG_IME;
    REG_IME = 0;

    u32 savedIe = REG_IE;
    u32 savedIe2 = isDSiMode() ? REG_IE2 : 0;
    u16 savedKeyCnt = ARM7_REG_KEYCNT;

    u8 savedPmicCtrl = pmic_readRegister(PMIC_REG_CONTROL);
    pmic_writeRegister(PMIC_REG_CONTROL, PMIC_CONTROL_POWER_LED_BLINK_SLOW);
    sys_setSoundPower(false);

    rtos_setIrqFunc(RTOS_IRQ_PMIC | RTOS_IRQ_KEYS, sleepWakeIrq);

    REG_IF = ~0u;
    if (isDSiMode())
    {
        REG_IF2 = ~0u;
    }

    bool shouldSleep = true;
    if (sSleepSource == SleepSource::Lid)
    {
        REG_IE = RTOS_IRQ_PMIC;
        if (isDSiMode())
        {
            REG_IE2 = 0;
        }

        // Guard against the lid reopening during the ~8ms sound ramp-down
        if (!isLidClosed())
        {
            shouldSleep = false;
        }
    }
    else
    {
        u16 wakeKeyCnt = shared->arm9ToArm7.gbaWakeKeyCnt;
        u32 wakeIrqMask = 0;

        if (wakeKeyCnt & (1u << 14))
        {
            ARM7_REG_KEYCNT = wakeKeyCnt;
            wakeIrqMask |= RTOS_IRQ_KEYS;
        }
        else
        {
            // Fallback if a game enters Stop without KEYCNT IRQ enabled:
            // allow any button press (OR mode) so the console cannot soft-lock.
            ARM7_REG_KEYCNT = (1u << 14) | 0x03FF;
            wakeIrqMask |= RTOS_IRQ_KEYS;
        }

        // Only arm RTOS_IRQ_PMIC (lid unfolding) when the lid is actually closed,
        // because RTOS_IRQ_PMIC asserts immediately while the lid is open.
        if (isLidClosed())
        {
            wakeIrqMask |= RTOS_IRQ_PMIC;
        }

        REG_IE = wakeIrqMask;
        if (isDSiMode())
        {
            REG_IE2 = 0;
        }
    }

    if (shouldSleep)
    {
        REG_IME = 1;
        rtos_enableIrqs();
        swi_sleep();
        rtos_disableIrqs();
        REG_IME = 0;

        // Allow power rails, LCD, and audio hardware to stabilize (~100ms)
        swi_waitByLoop(SLEEP_WAKE_STABILIZE_LOOPS);
    }

    rtos_setIrqFunc(RTOS_IRQ_PMIC | RTOS_IRQ_KEYS, nullptr);
    ARM7_REG_KEYCNT = savedKeyCnt;
    REG_IF = ~0u;
    if (isDSiMode())
    {
        REG_IF2 = ~0u;
    }

    // Re-enable sound circuit and restore exact original backlight, amplifier, and LED state
    sys_setSoundPower(true);
    pmic_writeRegister(PMIC_REG_CONTROL, savedPmicCtrl);
    REG_IE = savedIe;
    if (isDSiMode())
    {
        REG_IE2 = savedIe2;
    }
    REG_IME = savedIme;
    rtos_restoreIrqs(savedCpsr);

    // 3. Restore sound mixer hardware in reverse order (channels still paused/silent)
    if (!wasMenuPaused)
    {
        swi_changeSoundBias(1, 0x80);
        if (isDSiMode())
        {
            ARM7_REG_SNDEXCNT = savedSndExCnt;
        }
        REG_SOUNDCNT = savedSoundCnt;
    }

    // 4. Wake ARM9 (re-enables POWCNT_LCD so VCOUNT resumes) before resuming sound threads and FPS adjustment
    shared->arm7ToArm9.wakeupIrqMask = (sSleepSource == SleepSource::GbaStop) ? (1u << 12) : 0u;
    shared->arm7ToArm9.arm7Cmd = SLEEP_CMD_WAKE;
    ipc_triggerArm7Irq();

    while (shared->arm9ToArm7.arm9State != ARM9_SLEEP_AWAKE)
    {
        ipc_triggerArm7Irq();
        swi_waitByLoop(1000);
    }

    shared->arm7ToArm9.wakeupIrqMask = 0;
    shared->arm7ToArm9.arm7Cmd = SLEEP_CMD_NONE;

    // Refresh touch controller, RTC & battery immediately after waking from sleep
    dsiTouchInit();
    publishRtcDateTime(shared);
    publishBatteryInfo(shared);
    sRtcUpdateFrameCounter = 0;

    // 5. Resume sound synthesis and framerate adjustment now that ARM9 & LCD are running
    if (!wasMenuPaused)
    {
        gbs_resume();
        sndt_resume();
        gbas_setPaused(false);
        fps_startFramerateAdjustment();
    }

    sLidClosedFrames = 0;
    sState = Arm7State::Idle;
}

static void updateArm7SleepRequestedState()
{
    system_shared_t* shared = sSystemIpcService.GetSystemShared();
    if (!shared)
    {
        sState = Arm7State::Idle;
        return;
    }

    if (sSleepSource == SleepSource::Lid)
    {
        if (!isLidClosed() && shared->arm9ToArm7.arm9State == ARM9_SLEEP_AWAKE)
        {
            shared->arm7ToArm9.arm7Cmd = SLEEP_CMD_NONE;
            sLidClosedFrames = 0;
            sState = Arm7State::Idle;
            return;
        }

        if (shared->arm9ToArm7.arm9State == ARM9_SLEEP_AWAKE)
        {
            if (!sGbaSaveIpcService.FlushSaveIfDirty() &&
                sSaveFlushWaitFrames < SLEEP_SAVE_FLUSH_TIMEOUT_FRAMES)
            {
                ++sSaveFlushWaitFrames;
                return;
            }

            shared->arm7ToArm9.arm7Cmd = SLEEP_CMD_ENTER_LID;
            ipc_triggerArm7Irq();
            return;
        }

        if (shared->arm9ToArm7.arm9State != ARM9_SLEEP_HALTED_LID)
        {
            ipc_triggerArm7Irq();
            return;
        }
    }
    else
    {
        if (shared->arm9ToArm7.arm9State != ARM9_SLEEP_GBA_STOP)
        {
            sState = Arm7State::Idle;
            return;
        }
    }

    // Ensure no SD/DLDI sector transfer is in flight before entering hardware sleep
    u32 ipcSync = REG_IPCSYNC;
    bool fsSyncIdle = ((ipcSync >> IPCSYNC_LOCAL_DATA_SHIFT) & 0xF) == (ipcSync & IPCSYNC_REMOTE_DATA_MASK);
    if (sFsIpcService.IsBusy() || !fsSyncIdle)
    {
        return;
    }

    performHardwareSleep(shared);
}

static void updateArm7IdleState()
{
    checkMcuIrq();
    sGbaSaveIpcService.Update();

    if (sState == Arm7State::ExitRequested)
    {
        snd_setMasterVolume(0); // mute sound
        return;
    }

    checkSleepTriggers();
}

static bool performExit(ExitMode exitMode)
{
    switch (exitMode)
    {
        case ExitMode::Reset:
        {
            mcu_setWarmBootFlag(true);
            mcu_hardReset();
            break;
        }
        case ExitMode::PowerOff:
        {
            pmic_shutdown();
            break;
        }
    }

    while (true); // wait infinitely for exit
}

static void updateArm7ExitRequestedState()
{
    if (sGbaSaveIpcService.FlushSaveIfDirty())
    {
        performExit(sExitMode);
    }
}

static void updateArm7()
{
    system_shared_t* shared = sSystemIpcService.GetSystemShared();
    if (shared)
    {
        u16 keyXy = ARM7_REG_KEYXY;
        if (isDSiMode())
        {
            // On DSi TWL mode, REG_KEYXY bit 6 does not reflect touch state;
            // read real pen-down status from the AIC3000D Codec instead.
            bool penDown = dsiTouchPenDown();
            keyXy = penDown ? static_cast<u16>(keyXy & ~(1u << 6)) : static_cast<u16>(keyXy | (1u << 6));
        }
        shared->arm7ToArm9.arm7KeyXy = keyXy;
        if (sRtcUpdateFrameCounter == 0)
        {
            publishRtcDateTime(shared);
            publishBatteryInfo(shared);
            sRtcUpdateFrameCounter = 60;
        }
        else
        {
            --sRtcUpdateFrameCounter;
        }
    }

    switch (sState)
    {
        case Arm7State::Idle:
        {
            updateArm7IdleState();
            break;
        }
        case Arm7State::SleepRequested:
        {
            updateArm7SleepRequestedState();
            break;
        }
        case Arm7State::ExitRequested:
        {
            updateArm7ExitRequestedState();
            break;
        }
    }
}

int main()
{
    initializeArm7();

    sState = Arm7State::Idle;
    while (true)
    {
        rtos_waitEvent(&sVBlankEvent, true, true);
        updateArm7();
    }
    
    return 0;
}
