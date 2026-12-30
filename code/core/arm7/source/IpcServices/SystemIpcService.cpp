#include "common.h"
#include <libtwl/rtos/rtosIrq.h>
#include <libtwl/spi/spiPmic.h>
#include "SystemIpcService.h"

extern "C" {
void arm7_setMenuPaused(bool paused);
u32 arm7_getBacklightLevel(void);
u32 arm7_setBacklightLevel(u32 level);
bool arm7_prepareExitToLauncher(bool tryBootstub);
void arm7_finishExitToLauncher(bool useBootstub);
}

void SystemIpcService::OnMessageReceived(u32 data)
{
    if ((data & 0xF) == SYSTEM_IPC_CMD_SLEEP_ACK)
    {
        if (_sleepAckCallback)
        {
            _sleepAckCallback();
        }
        return;
    }

    ThreadIpcService::OnMessageReceived(data);
}

void SystemIpcService::HandleMessage(u32 data)
{
    switch (data & 0xF)
    {
        case SYSTEM_IPC_CMD_SET_TOP_BACKLIGHT:
        {
            u32 cpsr = rtos_disableIrqs();
            pmic_setTopBacklightEnable((data >> 4) & 1);
            rtos_restoreIrqs(cpsr);
            SendResponseMessage(0);
            break;
        }
        case SYSTEM_IPC_CMD_SET_BOTTOM_BACKLIGHT:
        {
            u32 cpsr = rtos_disableIrqs();
            pmic_setBottomBacklightEnable((data >> 4) & 1);
            rtos_restoreIrqs(cpsr);
            SendResponseMessage(0);
            break;
        }
        case SYSTEM_IPC_CMD_SETUP:
        {
            _systemShared = reinterpret_cast<system_shared_t*>((data >> 4) << 5);
            _systemShared->arm7ToArm9.arm7KeyXy = *(vu16*)0x04000136;
            SendResponseMessage(0);
            break;
        }
        case SYSTEM_IPC_CMD_SET_MENU_PAUSED:
        {
            arm7_setMenuPaused(((data >> 4) & 1) != 0);
            SendResponseMessage(0);
            break;
        }
        case SYSTEM_IPC_CMD_GET_BACKLIGHT_LEVEL:
        {
            SendResponseMessage(arm7_getBacklightLevel());
            break;
        }
        case SYSTEM_IPC_CMD_SET_BACKLIGHT_LEVEL:
        {
            SendResponseMessage(arm7_setBacklightLevel((data >> 4) & 0xF));
            break;
        }
        case SYSTEM_IPC_CMD_EXIT_TO_LAUNCHER:
        {
            bool useBootstub = arm7_prepareExitToLauncher(((data >> 4) & 1) != 0);
            SendResponseMessage(useBootstub ? 1 : 0);
            arm7_finishExitToLauncher(useBootstub);
            break;
        }
    }
}
