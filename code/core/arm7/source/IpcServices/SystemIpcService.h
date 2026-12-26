#pragma once
#include "ThreadIpcService.h"
#include "SystemIpcCommand.h"
#include "SystemShared.h"
#include "IpcChannels.h"

class SystemIpcService : public ThreadIpcService
{
    u32 _threadStack[128];
    system_shared_t* _systemShared = nullptr;
    void (*_sleepAckCallback)(void) = nullptr;

public:
    SystemIpcService()
        : ThreadIpcService(IPC_CHANNEL_SYSTEM, 4, _threadStack, sizeof(_threadStack)) { }

    void OnMessageReceived(u32 data) override;
    void HandleMessage(u32 data) override;

    system_shared_t* GetSystemShared() const { return _systemShared; }
    void SetSleepAckCallback(void (*callback)(void)) { _sleepAckCallback = callback; }
};
