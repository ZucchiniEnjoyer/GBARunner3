#include "teak.h"
#include "dma.h"

void dma_init(void)
{
    // Wait for AHBM bus queue to be idle before touching DMA channel 0
    for (u16 spin = 0; spin < 65535u && (REG_AHBM_STATUS & AHBM_STATUS_QUEUE_BUSY); ++spin)
    {
    }

    // Channel 0 is automatically used by DSi hardware for ARM9 DSP_PDATA (0x04004300)
    // FIFO transfers. Applying these settings (matching libteak & GBARunner2) prevents
    // DMA channel 0 pipe lockups under sustained transfer load on real DSi silicon.
    u16 oldSel = REG_DMA_CHAN_SEL;
    REG_DMA_CHAN_SEL = 0;
    REG_DMA_START &= (u16)~1u;
    REG_DMA_CHAN_UNK_81DC &= (u16)~0xFu;
    REG_DMA_CHAN_UNK_81DC |= 0x10u;
    REG_DMA_START |= 1u;
    REG_DMA_CHAN_SEL = oldSel;
}
