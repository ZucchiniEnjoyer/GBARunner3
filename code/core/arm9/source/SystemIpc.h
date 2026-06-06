#pragma once

#include "SystemIpcCommand.h"

extern "C" system_shared_t gSystemShared;

void sysipc_init(void);
void sysipc_setTopBacklight(bool enabled);
void sysipc_setBottomBacklight(bool enabled);
