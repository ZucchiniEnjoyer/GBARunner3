#include "common.h"
#include <libtwl/spi/spiPmic.h>
#include "SystemIpcService.h"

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
            pmic_setTopBacklightEnable((data >> 4) & 1);
            SendResponseMessage(0);
            break;
        }
        case SYSTEM_IPC_CMD_SET_BOTTOM_BACKLIGHT:
        {
            pmic_setBottomBacklightEnable((data >> 4) & 1);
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
    }
}
