#pragma once

#ifdef __cplusplus
extern "C" {
#endif

extern u8 emu_captureEnabled;

void qm_init(void);
void qm_vblankPoll(void);

#ifdef __cplusplus
}
#endif
