#pragma once

#include "SystemShared.h"

#ifdef __cplusplus
extern "C" {
#endif

extern system_shared_t gSystemShared;

void sysipc_init(void);
void sysipc_setTopBacklight(bool enabled);
void sysipc_setBottomBacklight(bool enabled);
void sysipc_setMenuPaused(bool paused);
u32 sysipc_getBacklightLevel(void);
u32 sysipc_setBacklightLevel(u32 level);
void sysipc_exitToLauncher(bool allowBootstub);
void sysipc_handleArm7IrqSleep(void);
void sysipc_enterGbaStopSleep(void);

#ifdef __cplusplus
}
#endif
