#pragma once
#include "Application/Settings/Enums/GbaRtcSetting.h"

#ifdef __cplusplus
extern "C" {
#endif

extern u8 gRomGpioReadEnabled;

void memu_load8RomGpio(void);
void memu_load16RomGpio(void);
void memu_load32RomGpio(void);
void memu_store8RomGpio(void);
void memu_store16RomGpio(void);
void memu_store32RomGpio(void);

u32 gpio_read8(u32 address);
u32 gpio_read16(u32 address);
u32 gpio_read32(u32 address);
void gpio_write8(u32 address, u32 value);
void gpio_write16(u32 address, u32 value);
void gpio_write32(u32 address, u32 value);

bool rtc_getCurrentDateTimeBcd(u8 outDateTime[7]);
s64 rtc_getOffsetSeconds(void);
void rtc_setOffsetSeconds(s64 offsetSeconds);
bool rtc_isEnabled(void);
void gpio_resetState(void);

#ifdef __cplusplus
}

void gpio_initRtc(GbaRtcSetting setting, u32 gameCode, bool siiRtcTagFoundInRom);
#endif
