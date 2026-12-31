#include "teak/teak.h"
#include "gbaAudio.h"
#include "ipc.h"

// Non-zero initializer ensures gDspIpc stays in .data (not .bss) at fixed word 0x0500
dsp_ipc_t gDspIpc __attribute__((section(".data.ipc"))) =
{
    .magic = DSP_IPC_MAGIC
};

void ipc_init(void)
{
    gDspIpc.magic = DSP_IPC_MAGIC;
    gDspIpc.readPtr = 0;
    gDspIpc.writePtr = 0;
    gDspIpc.soundCntX = 0;
    gDspIpc.dmaReq[0] = 0;
    gDspIpc.dmaReq[1] = 0;
    gDspIpc.fifoReadIdx[0] = 0;
    gDspIpc.fifoReadIdx[1] = 0;
    gDspIpc.fifoWriteIdx[0] = 0;
    gDspIpc.fifoWriteIdx[1] = 0;
    gDspIpc.statusFlags = DSP_STATUS_RUNNING | DSP_STATUS_PAUSED;
    gDspIpc.sampleCountLo = 0;

    // Enable APBP CMD1 IRQ only (CMD0 and CMD2 disabled)
    REG_APBP_CONTROL = APBP_CONTROL_IRQ_CMD0_DISABLE | APBP_CONTROL_IRQ_CMD2_DISABLE;
    REG_APBP_PSEM = 0;
    apbp_clearSemaphore(0xFFFFu);

    // Route APBP IRQ (edge-triggered) to INT0
    REG_ICU_IRQ_MODE |= ICU_IRQ_MASK_APBP;
    REG_ICU_IRQ_POLARITY &= ~ICU_IRQ_MASK_APBP;
    REG_ICU_IRQ_DISABLE &= ~ICU_IRQ_MASK_APBP;
    REG_ICU_IRQ_ACK = ICU_IRQ_MASK_APBP;
    REG_ICU_IRQ_INT0 = ICU_IRQ_MASK_APBP;
    cpu_enableInt0();

    // Enable IRQs BEFORE sending boot handshake so INT0 is immediately armed when ARM9 proceeds
    cpu_enableIrqs();

    // Boot handshake: send gDspIpc DSP word address, magic, and protocol version
    apbp_sendData(0, (u16)(uintptr_t)&gDspIpc);
    apbp_sendData(1, DSP_IPC_MAGIC);
    apbp_sendData(2, DSP_IPC_PROTO_VERSION);
}

void onIpcCommandReceived(void)
{
    u16 processed = 0;

    while (processed < DSP_IPC_CMD_QUEUE_LEN)
    {
        // Read CMD1 so ARM9 sees CMD1_UNREAD clear before checking writePtr
        if (REG_APBP_STAT & APBP_STAT_CMD1_NEW)
        {
            (void)REG_APBP_CMD1;
        }

        if (gDspIpc.readPtr == gDspIpc.writePtr)
            break;

        u16 rIdx = gDspIpc.readPtr & DSP_IPC_CMD_QUEUE_MASK;
        u16 cmdLo = gDspIpc.cmds[rIdx].cmdLo;
        u16 cmdHi = gDspIpc.cmds[rIdx].cmdHi;
        u16 argLo = gDspIpc.cmds[rIdx].argLo;
        u16 argHi = gDspIpc.cmds[rIdx].argHi;

        gDspIpc.readPtr = (rIdx + 1u) & DSP_IPC_CMD_QUEUE_MASK;

        gbaa_handleCommand(cmdLo, cmdHi, argLo, argHi);

        if (cmdHi & DSP_CMD_FLAG_SYNC_HI)
        {
            // Never spin indefinitely inside INT0 (which masks INT1 audio):
            // wait briefly if previous REP0 is still unread, then reply anyway.
            for (u16 spin = 0; spin < 8192u && (REG_APBP_STAT & APBP_STAT_REP0_UNREAD); ++spin)
            {
            }
            REG_APBP_REP0 = 1;
        }

        processed++;
    }
}
