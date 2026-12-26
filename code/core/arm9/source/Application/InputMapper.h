#pragma once
#include "Application/Settings/InputSettings.h"

#ifdef __cplusplus
extern "C" {
#endif

extern u8 emu_inputRemapActive;
extern u8 emu_turboActiveNow;
extern u16 emu_arm7KeyXy;
extern u32 emu_frameCounter;
extern u32 emu_turboHalfPeriod;
extern u32 emu_turboCounter;
extern u16 emu_inputNormalMap[DS_BTN_COUNT];
extern u16 emu_inputTurboMap[DS_BTN_COUNT];
extern u16 emu_keyCntReverseMap[10];

u16 input_translateGbaKeyCntToDs(u16 gbaKeyCnt);

#ifdef __cplusplus
}

void input_applySettings(const InputSettings& settings);
#endif
