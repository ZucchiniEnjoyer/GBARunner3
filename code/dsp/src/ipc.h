#pragma once

#include "GbaSoundDspProtocol.h"

typedef struct
{
    vu16 cmdLo;
    vu16 cmdHi;
    vu16 argLo;
    vu16 argHi;
} dsp_ipc_cmd_t;

typedef struct
{
    vu16 magic;
    vu16 readPtr;
    vu16 writePtr;
    vu16 soundCntX;
    vu16 dmaReq[2];
    vu16 fifoReadIdx[2];
    vu16 fifoWriteIdx[2];
    vu16 statusFlags;
    vu16 sampleCountLo;
    vu16 fifoA[16];
    vu16 fifoB[16];
    dsp_ipc_cmd_t cmds[DSP_IPC_CMD_QUEUE_LEN];
} dsp_ipc_t;

extern dsp_ipc_t gDspIpc;

void ipc_init(void);
void onIpcCommandReceived(void);
