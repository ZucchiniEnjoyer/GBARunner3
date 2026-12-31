#pragma once

void dmga_setSampleRate47kHz(u16 is47kHz);
void dmga_init(void);
void dmga_sample(s16* pSamp);
void dmga_writeReg(u16 reg, u16 val);
void dmga_setMixVolume(u16 mixVolume);
u16 dmga_isMasterEnabled(void);
