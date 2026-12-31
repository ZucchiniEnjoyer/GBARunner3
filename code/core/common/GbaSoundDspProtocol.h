#pragma once

// Shared protocol constants between ARM9 (GBARunner3) and DSi Teak DSP firmware.
// Pure preprocessor constants so both GCC ARM9 C/C++ and llvm-teak C can include it cleanly.

#define DSP_IPC_MAGIC                   0x4742u // 'GB'
#define DSP_IPC_PROTO_VERSION           0x0001u

#define DSP_IPC_CMD_QUEUE_LEN           64u
#define DSP_IPC_CMD_QUEUE_MASK          63u

#define DSP_FIFO_WORDS                  8u      // 8 x 32-bit words = 16 halfwords (32 bytes)
#define DSP_FIFO_WORD_MASK              7u

// Word offsets (16-bit Teak words) from gDspIpc base address (sent in APBP REP0 at boot)
#define DSP_IPC_OFF_MAGIC               0u
#define DSP_IPC_OFF_READ_PTR            1u
#define DSP_IPC_OFF_WRITE_PTR           2u
#define DSP_IPC_OFF_SOUNDCNT_X          3u
#define DSP_IPC_OFF_DMA_REQ_A           4u
#define DSP_IPC_OFF_DMA_REQ_B           5u
#define DSP_IPC_OFF_FIFO_READ_A         6u
#define DSP_IPC_OFF_FIFO_READ_B         7u
#define DSP_IPC_OFF_FIFO_WRITE_A        8u
#define DSP_IPC_OFF_FIFO_WRITE_B        9u
#define DSP_IPC_OFF_STATUS_FLAGS        10u
#define DSP_IPC_OFF_SAMPLE_COUNT        11u
#define DSP_IPC_OFF_FIFO_A              12u     // 16 halfwords (12..27)
#define DSP_IPC_OFF_FIFO_B              28u     // 16 halfwords (28..43)
#define DSP_IPC_OFF_CMDS                44u     // 64 * 4 = 256 halfwords (44..299)

// Status flags in DSP_IPC_OFF_STATUS_FLAGS
#define DSP_STATUS_RUNNING              (1u << 0)
#define DSP_STATUS_PAUSED               (1u << 1)
#define DSP_STATUS_RATE_47KHZ           (1u << 2)

// DSP -> ARM9 semaphore bits (REG_APBP_PSEM -> REG_DSP_SEM)
#define DSP_SEM_DMA_A                   (1u << 0)
#define DSP_SEM_DMA_B                   (1u << 1)
#define DSP_SEM_DMA_MASK                (DSP_SEM_DMA_A | DSP_SEM_DMA_B)

// Command word layout:
//   cmdLo       = sub-parameter (e.g. GBA reg offset 0x60..0x9F or timer index 0..1)
//   cmdHi[7:0]  = sub-parameter (e.g. write length 1/2/4)
//   cmdHi[11:8] = opcode (DSP_CMD_*)
//   cmdHi[15]   = sync flag (DSP_CMD_FLAG_SYNC_HI) -> DSP sends REP0 = 1 after executing
#define DSP_CMD_OPCODE_SHIFT            24u
#define DSP_CMD_FLAG_SYNC               0x80000000u
#define DSP_CMD_FLAG_SYNC_HI            0x8000u

#define DSP_CMD_WRITE_REG               0u
#define DSP_CMD_SET_PAUSE               1u
#define DSP_CMD_SET_TIMER_RELOAD        2u
#define DSP_CMD_SET_TIMER_CONTROL       3u
#define DSP_CMD_SET_TIMER_32            4u
#define DSP_CMD_SET_SAMPLE_RATE         5u
#define DSP_CMD_RESET                   6u
#define DSP_CMD_WRITE_FIFO_MASKED       7u
