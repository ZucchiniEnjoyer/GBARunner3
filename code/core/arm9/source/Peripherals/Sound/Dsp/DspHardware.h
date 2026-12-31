#pragma once
#include "common.h"

// DSi SCFG registers on ARM9
#define DSP_REG_SCFG_CLK            (*(vu16*)0x04004004)
#define DSP_REG_SCFG_RST            (*(vu16*)0x04004006)
#define DSP_REG_SCFG_EXT            (*(vu32*)0x04004008)

#define DSP_SCFG_CLK_DSP            (1u << 1)
#define DSP_SCFG_CLK_NWRAM          (1u << 7)

#define DSP_SCFG_RST_APPLY          0u
#define DSP_SCFG_RST_RELEASE        1u

#define DSP_SCFG_EXT_INTERRUPT      (1u << 8)
#define DSP_SCFG_EXT_DSP            (1u << 18)
#define DSP_SCFG_EXT_MBK_RAM        (1u << 25)

// DSi NWRAM MBK registers on ARM9
#define DSP_REG_MBK2                ((vu8*)0x04004044)  // WRAM_B slots 0..7 (MBK2 + MBK3)
#define DSP_REG_MBK4                ((vu8*)0x0400404C)  // WRAM_C slots 0..7 (MBK4 + MBK5)
#define DSP_REG_MBK6                (*(vu32*)0x04004054)
#define DSP_REG_MBK7                (*(vu32*)0x04004058)
#define DSP_REG_MBK8                (*(vu32*)0x0400405C)
#define DSP_REG_MBK9                (*(vu32*)0x04004060)

#define DSP_NWRAM_BASE              0x03000000u
// Safe staging addresses inside 0x03000000..0x03FFFFFF that avoid GBA IWRAM (0x03000000..0x03007FFF)
#define DSP_NWRAM_B_STAGE_ADDR      0x03100000u
#define DSP_NWRAM_C_STAGE_ADDR      0x03140000u
#define DSP_NWRAM_BC_BANK_SIZE      (256u * 1024u)
#define DSP_NWRAM_BC_SLOT_SIZE      0x8000u
#define DSP_NWRAM_BC_SLOT_SHIFT     15u
#define DSP_NWRAM_BC_SLOT_COUNT     8u

#define DSP_NWRAM_BC_SLOT_ENABLE    0x80u
#define DSP_NWRAM_BC_SLOT_OFFSET(i) (static_cast<u8>((i) << 2))
#define DSP_NWRAM_B_MASTER_ARM9     0u
#define DSP_NWRAM_B_MASTER_DSP_CODE 2u
#define DSP_NWRAM_C_MASTER_ARM9     0u
#define DSP_NWRAM_C_MASTER_DSP_DATA 2u

// DSi DSP Host Interface registers on ARM9 (0x04004300)
#define DSP_REG_PDATA               (*(vu16*)0x04004300)
#define DSP_REG_PADR                (*(vu16*)0x04004304)
#define DSP_REG_PCFG                (*(vu16*)0x04004308)
#define DSP_REG_PSTS                (*(vu16*)0x0400430C)
#define DSP_REG_PSEM                (*(vu16*)0x04004310)
#define DSP_REG_PMASK               (*(vu16*)0x04004314)
#define DSP_REG_PCLEAR              (*(vu16*)0x04004318)
#define DSP_REG_SEM                 (*(vu16*)0x0400431C)
#define DSP_REG_CMD0                (*(vu16*)0x04004320)
#define DSP_REG_REP0                (*(vu16*)0x04004324)
#define DSP_REG_CMD1                (*(vu16*)0x04004328)
#define DSP_REG_REP1                (*(vu16*)0x0400432C)
#define DSP_REG_CMD2                (*(vu16*)0x04004330)
#define DSP_REG_REP2                (*(vu16*)0x04004334)

// PCFG bits
#define DSP_PCFG_RESET              (1u << 0)
#define DSP_PCFG_AUTOINC            (1u << 1)
#define DSP_PCFG_RLEN_SHIFT         2u
#define DSP_PCFG_RLEN_MASK          (3u << DSP_PCFG_RLEN_SHIFT)
#define DSP_PCFG_RLEN_1             (0u << DSP_PCFG_RLEN_SHIFT)
#define DSP_PCFG_RLEN_8             (1u << DSP_PCFG_RLEN_SHIFT)
#define DSP_PCFG_RLEN_16            (2u << DSP_PCFG_RLEN_SHIFT)
#define DSP_PCFG_RLEN_FREE          (3u << DSP_PCFG_RLEN_SHIFT)
#define DSP_PCFG_RSTART             (1u << 4)
#define DSP_PCFG_IE_REP_SHIFT       9u
#define DSP_PCFG_IE_REP0            (1u << 9)
#define DSP_PCFG_IE_REP1            (1u << 10)
#define DSP_PCFG_IE_REP2            (1u << 11)
#define DSP_PCFG_MEMSEL_SHIFT       12u
#define DSP_PCFG_MEMSEL_MASK        (0xFu << DSP_PCFG_MEMSEL_SHIFT)
#define DSP_PCFG_MEMSEL_DATA        (0u << DSP_PCFG_MEMSEL_SHIFT)
#define DSP_PCFG_MEMSEL_MMIO        (1u << DSP_PCFG_MEMSEL_SHIFT)
#define DSP_PCFG_MEMSEL_PROG        (5u << DSP_PCFG_MEMSEL_SHIFT)

// PSTS bits (verified against GBARunner2 & BlocksDS libnds)
#define DSP_PSTS_RD_XFER_BUSY       (1u << 0)
#define DSP_PSTS_WR_XFER_BUSY       (1u << 1)
#define DSP_PSTS_PERI_RESET         (1u << 2)
#define DSP_PSTS_RD_FIFO_FULL       (1u << 5)
#define DSP_PSTS_RD_FIFO_READY      (1u << 6)
#define DSP_PSTS_WR_FIFO_FULL       (1u << 7)
#define DSP_PSTS_WR_FIFO_EMPTY      (1u << 8)
#define DSP_PSTS_SEM_FLAG           (1u << 9)
#define DSP_PSTS_REP_NEW_SHIFT      10u
#define DSP_PSTS_REP0_NEW           (1u << 10)
#define DSP_PSTS_REP1_NEW           (1u << 11)
#define DSP_PSTS_REP2_NEW           (1u << 12)
#define DSP_PSTS_CMD_UNREAD_SHIFT   13u
#define DSP_PSTS_CMD0_UNREAD        (1u << 13)
#define DSP_PSTS_CMD1_UNREAD        (1u << 14)
#define DSP_PSTS_CMD2_UNREAD        (1u << 15)

#define DS_IRQ_DSP                  (1u << 24)

enum class DspLoadError : u8
{
    Ok = 0,
    NotDsiMode,
    DisabledBySettings,
    NoFirmware,
    NwramUnavailable,
    NwramVerifyFailed,
    BadTlfHeader,
    HandshakeTimeout,
    HandshakeBadMagic,
    SyncCmdTimeout
};

extern "C" void dsp_spinWait(void);

DspLoadError dsp_loadAndBootTlf(const void* tlfData, u32 tlfSize);
void dsp_powerOff(void);

bool dsp_waitWriteFifoDrained(u32 maxSpins);
bool dsp_fifoWriteData(const u16* src, u16 dstWordAddr, u32 wordCount);
bool dsp_fifoReadData(u16 srcWordAddr, u16* dst, u32 wordCount);
u16 dsp_read16(u16 wordAddr);
void dsp_write16(u16 wordAddr, u16 val);
u32 dsp_getFifoErrorCount(void);
void dsp_resetFifoErrorCount(void);

bool dsp_sendDataTimeout(int id, u16 data, u32 maxSpins);
bool dsp_receiveDataTimeout(int id, u16* outData, u32 maxSpins);
