#include "common.h"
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
    u32 irqMask = mcu_getIrqMask();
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
    // 1. Pause framerate adjustment and sound playback cleanly (no pops/hiss/desync)
    fps_stopFramerateAdjustment();
    gbas_setPaused(true);
    sndt_pause();
    gbs_pause();

    u32 savedSoundCnt = REG_SOUNDCNT;
    REG_SOUNDCNT = 0;

    u16 savedSndExCnt = 0;
    if (isDSiMode())
    {
        savedSndExCnt = ARM7_REG_SNDEXCNT;
        ARM7_REG_SNDEXCNT = savedSndExCnt | SNDEXCNT_MUTE_BIT;
    }

    swi_changeSoundBias(0, 0x80);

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
    swi_changeSoundBias(1, 0x80);
    if (isDSiMode())
    {
        ARM7_REG_SNDEXCNT = savedSndExCnt;
    }
    REG_SOUNDCNT = savedSoundCnt;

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

    // Refresh RTC immediately after waking from sleep
    publishRtcDateTime(shared);
    sRtcUpdateFrameCounter = 0;

    // 5. Resume sound synthesis and framerate adjustment now that ARM9 & LCD are running
    gbs_resume();
    sndt_resume();
    gbas_setPaused(false);
    fps_startFramerateAdjustment();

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
        shared->arm7ToArm9.arm7KeyXy = ARM7_REG_KEYXY;
        if (sRtcUpdateFrameCounter == 0)
        {
            publishRtcDateTime(shared);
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
