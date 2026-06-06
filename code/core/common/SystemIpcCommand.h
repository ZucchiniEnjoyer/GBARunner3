#pragma once

typedef enum
{
    SYSTEM_IPC_CMD_SET_TOP_BACKLIGHT,
    SYSTEM_IPC_CMD_SET_BOTTOM_BACKLIGHT,
    SYSTEM_IPC_CMD_SETUP_SLEEP
} SystemIpcCommand;

typedef struct
{
    volatile u32 sleepModeActive;
} system_shared_t;

