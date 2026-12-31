#pragma once

#define SLEEP_CMD_NONE          0
#define SLEEP_CMD_ENTER_LID     1
#define SLEEP_CMD_WAKE          2

#define ARM9_SLEEP_AWAKE        0
#define ARM9_SLEEP_HALTED_LID   1
#define ARM9_SLEEP_GBA_STOP     2

#define BATTERY_FLAG_DSI_MODE   (1u << 15)
#define BATTERY_FLAG_CHARGING   (1u << 7)
#define BATTERY_LEVEL_MASK      0x000Fu

typedef struct
{
    volatile u32 arm7Cmd;
    volatile u32 wakeupIrqMask;
    volatile u16 arm7KeyXy;
    volatile u16 arm7Battery;
    volatile u32 rtcSeq;
    volatile u8 rtcDateTime[7];
    volatile u8 rtcValid;
    u32 padding[2];
} __attribute__((aligned(32))) system_shared_arm7_to_arm9_t;

typedef struct
{
    volatile u32 arm9State;
    volatile u16 gbaWakeKeyCnt;
    volatile u16 reserved;
    u32 padding[6];
} __attribute__((aligned(32))) system_shared_arm9_to_arm7_t;

typedef struct
{
    system_shared_arm7_to_arm9_t arm7ToArm9;
    system_shared_arm9_to_arm7_t arm9ToArm7;
} __attribute__((aligned(32))) system_shared_t;
