#include "common.h"
#include <string.h>
#include <libtwl/ipc/ipcFifo.h>
#include <libtwl/ipc/ipcFifoSystem.h>
#include <libtwl/ipc/ipcSync.h>
#include <libtwl/rtos/rtosIrq.h>
#include <libtwl/sys/sysPower.h>
#include "cp15.h"
#include "GbaIoRegOffsets.h"
#include "Emulator/IoRegisters.h"
#include "VirtualMachine/VMDtcm.h"
#include "Application/InputMapper.h"
#include "SystemIpcCommand.h"
#include "IpcChannels.h"
#include "SystemIpc.h"

extern "C"
{
    [[noreturn]] void qm_jumpToArm9Bootstub(void (*arm9Reboot)(void));
}

struct Arm9BootStub
{
    u64 bootsig;
    void (*arm9reboot)(void);
    void (*arm7reboot)(void);
    u32 bootaddr;
    u32 bootsize;
};

static constexpr u64 kArm9BootStubMagic = 0x62757473746F6F62ULL;

[[gnu::section(".ewram.bss"), gnu::aligned(32)]]
system_shared_t gSystemShared;

static void sendSystemIpcMessage(SystemIpcCommand command, u32 data)
{
    while (ipc_isSendFifoFull());
    ipc_sendWordDirect(
        (data << (IPC_FIFO_MSG_CHANNEL_BITS + 4)) |
        (command << IPC_FIFO_MSG_CHANNEL_BITS) |
        IPC_CHANNEL_SYSTEM);
}

static u32 sendSystemIpcAndWait(SystemIpcCommand command, u32 data)
{
    sendSystemIpcMessage(command, data);
    while (ipc_isRecvFifoEmpty());
    return ipc_recvWordDirect() >> IPC_FIFO_MSG_CHANNEL_BITS;
}

void sysipc_init(void)
{
    memset(&gSystemShared, 0, sizeof(gSystemShared));
    gSystemShared.arm7ToArm9.arm7KeyXy = 0x00FF;
    dc_flushRange(&gSystemShared, sizeof(gSystemShared));
    dc_drainWriteBuffer();
    sendSystemIpcMessage(SYSTEM_IPC_CMD_SETUP, ((u32)&gSystemShared) >> 5);
    while (ipc_isRecvFifoEmpty());
    ipc_recvWordDirect();
    ipc_enableArm7Irq();
}

void sysipc_setTopBacklight(bool enabled)
{
    sendSystemIpcAndWait(SYSTEM_IPC_CMD_SET_TOP_BACKLIGHT, enabled ? 1 : 0);
}

void sysipc_setBottomBacklight(bool enabled)
{
    sendSystemIpcAndWait(SYSTEM_IPC_CMD_SET_BOTTOM_BACKLIGHT, enabled ? 1 : 0);
}

void sysipc_setMenuPaused(bool paused)
{
    sendSystemIpcAndWait(SYSTEM_IPC_CMD_SET_MENU_PAUSED, paused ? 1 : 0);
}

u32 sysipc_getBacklightLevel(void)
{
    return sendSystemIpcAndWait(SYSTEM_IPC_CMD_GET_BACKLIGHT_LEVEL, 0);
}

u32 sysipc_setBacklightLevel(u32 level)
{
    return sendSystemIpcAndWait(SYSTEM_IPC_CMD_SET_BACKLIGHT_LEVEL, level & 0xF);
}

void sysipc_exitToLauncher(bool allowBootstub)
{
    dc_invalidateRange((void*)0x02FF4000, 32);
    const volatile Arm9BootStub* bs = reinterpret_cast<const volatile Arm9BootStub*>(0x02FF4000);
    u32 arm9RebootAddr = reinterpret_cast<u32>(bs->arm9reboot);
    bool hasArm9Bootstub = allowBootstub &&
                           (bs->bootsig == kArm9BootStubMagic &&
                            arm9RebootAddr >= 0x02000000u &&
                            arm9RebootAddr < 0x03000000u);
    void (*arm9Reboot)(void) = hasArm9Bootstub ? bs->arm9reboot : nullptr;

    u32 arm7UseBootstub = sendSystemIpcAndWait(SYSTEM_IPC_CMD_EXIT_TO_LAUNCHER, hasArm9Bootstub ? 1 : 0);

    REG_IME = 0;
    REG_IE = 0;
    REG_IF = ~0u;

    if (arm7UseBootstub && arm9Reboot != nullptr)
    {
        qm_jumpToArm9Bootstub(arm9Reboot);
    }

    while (true)
    {
        arm_waitForInterrupt();
    }
}

static u32 enterSleep(u32 arm9SleepState, u16 gbaWakeKeyCnt)
{
    u32 savedIe = REG_IE;
    u32 savedIme = REG_IME;
    u16 savedPowCnt = REG_POWCNT;

    // Power off LCDs while preserving 2D/3D engine state
    REG_POWCNT = savedPowCnt & ~POWCNT_LCD_ENABLE;

    // Only allow ARM7 IPC_SYNC interrupt to wake ARM9 from WFI
    REG_IE = RTOS_IRQ_IPC_SYNC;
    REG_IF = RTOS_IRQ_IPC_SYNC;
    REG_IME = 1;

    gSystemShared.arm9ToArm7.gbaWakeKeyCnt = gbaWakeKeyCnt;
    gSystemShared.arm9ToArm7.arm9State = arm9SleepState;
    dc_flushRange(&gSystemShared.arm9ToArm7, sizeof(gSystemShared.arm9ToArm7));
    dc_drainWriteBuffer();

    // Notify ARM7 via IPC FIFO so it wakes immediately even with LCD/VBlank stopped
    while (ipc_isSendFifoFull());
    sendSystemIpcMessage(SYSTEM_IPC_CMD_SLEEP_ACK, 0);

    u32 wakeupIrqMask = 0;
    while (true)
    {
        dc_invalidateLine(&gSystemShared.arm7ToArm9);
        if (gSystemShared.arm7ToArm9.arm7Cmd == SLEEP_CMD_WAKE)
        {
            wakeupIrqMask = gSystemShared.arm7ToArm9.wakeupIrqMask;
            break;
        }
        arm_waitForInterrupt();
        REG_IF = RTOS_IRQ_IPC_SYNC;
    }

    REG_POWCNT = savedPowCnt;
    REG_IF = RTOS_IRQ_IPC_SYNC;
    REG_IE = savedIe;
    REG_IME = savedIme;

    gSystemShared.arm9ToArm7.gbaWakeKeyCnt = 0;
    gSystemShared.arm9ToArm7.arm9State = ARM9_SLEEP_AWAKE;
    dc_flushRange(&gSystemShared.arm9ToArm7, sizeof(gSystemShared.arm9ToArm7));
    dc_drainWriteBuffer();

    return wakeupIrqMask;
}

void sysipc_handleArm7IrqSleep(void)
{
    dc_invalidateLine(&gSystemShared.arm7ToArm9);
    if (gSystemShared.arm7ToArm9.arm7Cmd == SLEEP_CMD_ENTER_LID)
    {
        enterSleep(ARM9_SLEEP_HALTED_LID, 0);
    }
}

void sysipc_enterGbaStopSleep(void)
{
    u16 gbaIe = *(const u16*)&emu_ioRegisters[GBA_REG_OFFS_IE];
    u16 gbaKeyCnt = *(const u16*)&emu_ioRegisters[GBA_REG_OFFS_KEYCNT];
    u16 wakeKeyCnt = ((gbaIe & (1u << 12)) && (gbaKeyCnt & (1u << 14)))
        ? input_translateGbaKeyCntToDs(gbaKeyCnt)
        : 0;

    u32 wakeupIrqMask = enterSleep(ARM9_SLEEP_GBA_STOP, wakeKeyCnt);

    if ((wakeupIrqMask & (1u << 12)) && (gbaIe & (1u << 12)))
    {
        vm_emulatedIfImeIe |= (1u << 12);
    }
}
