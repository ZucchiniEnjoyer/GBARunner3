#pragma once

#define REG_AHBM_STATUS                 (*(vu16*)0x80E0)
#define AHBM_STATUS_QUEUE_BUSY          (1u << 2)

#define REG_DMA_START                   (*(vu16*)0x8184)
#define REG_DMA_CHAN_SEL                (*(vu16*)0x81BE)
#define REG_DMA_CHAN_UNK_81DC           (*(vu16*)0x81DC)

void dma_init(void);
