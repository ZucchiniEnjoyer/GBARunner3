#include "common.h"
#include <stdarg.h>
#include <string.h>
#include <mini-printf.h>
#include <libtwl/gfx/gfx.h>
#include <libtwl/gfx/gfxBackground.h>
#include <libtwl/gfx/gfxPalette.h>
#include <libtwl/mem/memVram.h>
#include "GbaIoRegOffsets.h"
#include "Emulator/IoRegisters.h"
#include "GbaColorCorrection/ColorLut.h"
#include "MenuFont.h"
#include "QuickMenuRenderer.h"

#pragma GCC optimize("Os")

extern "C" u16 gShadowPalette[512];

// Mode A (Main Engine, Center & Mask ON):
// VRAM B is mapped at 0x06040000..0x0605FFFF (MEM_VRAM_AB_MAIN_BG_40000).
// DISPCNT CharBaseStep=5 (0x06050000), ScreenBaseStep=5 (0x06050000).
// BG0CNT CharBlock=3 -> 0x0605C000 (96 tiles * 32B = 3072B).
// BG0CNT ScreenBlock=26 -> 0x0605D000 (32x32 map = 2048B).
// Total contiguous VRAM B footprint = 0x0605C000..0x0605D7FF (6144 bytes),
// cleanly backed up & restored so even GBA Mode 4/5 games lose zero pixels.
static constexpr u32 MAIN_TILE_ADDR = 0x0605C000u;
static constexpr u32 MAIN_MAP_ADDR  = 0x0605D000u;
static constexpr u32 MAIN_VRAM_BACKUP_WORDS = (0x1800u / 4u);

// Mode B (Sub Engine, Center & Mask OFF):
// VRAM C (128 KB) is completely free and mapped to Sub BG (0x06200000).
static constexpr u32 SUB_TILE_ADDR  = 0x06200000u;
static constexpr u32 SUB_MAP_ADDR   = 0x06204000u;

[[gnu::section(".ewram.bss"), gnu::aligned(4)]]
static u32 sVramBBackup[MAIN_VRAM_BACKUP_WORDS];

[[gnu::section(".ewram.bss"), gnu::aligned(4)]]
static u16 sPalBackup[128];

static constexpr u16 rgb5(u32 r, u32 g, u32 b)
{
    return static_cast<u16>((r & 31u) | ((g & 31u) << 5) | ((b & 31u) << 10));
}

void QuickMenuRenderer::LoadPalettes(vu16* dstPal) const
{
    static constexpr u16 kBgDark   = rgb5(3, 4, 8);
    static constexpr u16 kBgBanner = rgb5(5, 10, 20);
    static constexpr u16 kBgSel    = rgb5(6, 14, 26);

    static constexpr u16 kPalColors[8][2] =
    {
        // { fg (index 1), bg (index 2) }
        { rgb5(31, 31, 31), kBgDark   }, // 0: Normal white
        { rgb5(12, 28, 31), kBgDark   }, // 1: Cyan accent
        { rgb5(31, 30, 14), kBgSel    }, // 2: Selected yellow on highlight
        { rgb5(17, 19, 22), kBgDark   }, // 3: Dim gray
        { rgb5(12, 30, 15), kBgDark   }, // 4: Green OK/ON
        { rgb5(31, 13, 12), kBgDark   }, // 5: Warning red
        { rgb5(31, 31, 31), kBgBanner }, // 6: Banner white on blue
        { rgb5(31, 31, 31), kBgSel    }, // 7: Selected value white on highlight
    };

    dstPal[0] = kBgDark;
    for (u32 bank = 0; bank < 8; ++bank)
    {
        dstPal[bank * 16 + 1] = kPalColors[bank][0];
        dstPal[bank * 16 + 2] = kPalColors[bank][1];
    }
}

void QuickMenuRenderer::BeginMenu(QuickMenuRenderTarget target)
{
    _target = target;
    _active = true;

    if (target == QuickMenuRenderTarget::MainEngine)
    {
        _savedDispCnt = REG_DISPCNT;
        _savedBg0Cnt = REG_BG0CNT;
        _savedBldCnt = *(vu16*)0x04000050;
        _savedMasterBright = REG_MASTER_BRIGHT;

        // Blank Main screen briefly while swapping VRAM/palette
        REG_MASTER_BRIGHT = 0x8000 | 16;

        // Backup 6 KB of VRAM B and 128 palette entries
        const vu32* vramSrc = reinterpret_cast<const vu32*>(MAIN_TILE_ADDR);
        for (u32 i = 0; i < MAIN_VRAM_BACKUP_WORDS; ++i)
        {
            sVramBBackup[i] = vramSrc[i];
        }
        for (u32 i = 0; i < 128; ++i)
        {
            sPalBackup[i] = GFX_PLTT_BG_MAIN[i];
        }

        LoadPalettes(GFX_PLTT_BG_MAIN);
        qm_uploadFontTo4bpp(reinterpret_cast<vu32*>(MAIN_TILE_ADDR));
        _tileMap = reinterpret_cast<vu16*>(MAIN_MAP_ADDR);

        *(vu16*)0x04000050 = 0; // REG_BLDCNT
        *(vu16*)0x04000054 = 0; // REG_BLDY
        *(vu16*)0x04000010 = 0; // REG_BG0HOFS
        *(vu16*)0x04000012 = 0; // REG_BG0VOFS
        REG_BG0CNT = (3u << 2) | (26u << 8);
        REG_DISPCNT = 0x10100u | (5u << 24) | (5u << 27);

        Clear(QM_PAL_NORMAL);
        REG_MASTER_BRIGHT = 0;
    }
    else
    {
        BeginSubHud();
        Clear(QM_PAL_NORMAL);
    }
}

void QuickMenuRenderer::EndMenu(bool refreshFullGbaPalette)
{
    if (!_active)
        return;

    if (_target == QuickMenuRenderTarget::MainEngine)
    {
        REG_MASTER_BRIGHT = 0x8000 | 16;

        // Restore 6 KB of VRAM B
        vu32* vramDst = reinterpret_cast<vu32*>(MAIN_TILE_ADDR);
        for (u32 i = 0; i < MAIN_VRAM_BACKUP_WORDS; ++i)
        {
            vramDst[i] = sVramBBackup[i];
        }

        if (refreshFullGbaPalette)
        {
            for (u32 i = 0; i < 256; ++i)
            {
                GFX_PLTT_BG_MAIN[i] = gColorLut[gShadowPalette[i] & 0x7FFFu];
                GFX_PLTT_OBJ_MAIN[i] = gColorLut[gShadowPalette[256 + i] & 0x7FFFu];
            }
        }
        else
        {
            for (u32 i = 0; i < 128; ++i)
            {
                GFX_PLTT_BG_MAIN[i] = sPalBackup[i];
            }
        }

        *(vu16*)0x04000010 = *(const u16*)&emu_ioRegisters[GBA_REG_OFFS_BG0HOFS];
        *(vu16*)0x04000012 = *(const u16*)&emu_ioRegisters[GBA_REG_OFFS_BG0VOFS];
        REG_BG0CNT = _savedBg0Cnt;
        *(vu16*)0x04000050 = _savedBldCnt;
        *(vu16*)0x04000054 = *(const u16*)&emu_ioRegisters[GBA_REG_OFFS_BLDY];
        REG_DISPCNT = _savedDispCnt;
        REG_MASTER_BRIGHT = _savedMasterBright;
    }
    else
    {
        if (refreshFullGbaPalette)
        {
            for (u32 i = 0; i < 256; ++i)
            {
                GFX_PLTT_BG_MAIN[i] = gColorLut[gShadowPalette[i] & 0x7FFFu];
                GFX_PLTT_OBJ_MAIN[i] = gColorLut[gShadowPalette[256 + i] & 0x7FFFu];
            }
        }
    }

    _active = false;
}

void QuickMenuRenderer::BeginSubHud()
{
    mem_setVramCMapping(MEM_VRAM_C_SUB_BG_00000);
    LoadPalettes(GFX_PLTT_BG_SUB);
    qm_uploadFontTo4bpp(reinterpret_cast<vu32*>(SUB_TILE_ADDR));
    _tileMap = reinterpret_cast<vu16*>(SUB_MAP_ADDR);

    *(vu16*)0x04001050 = 0; // REG_BLDCNT_SUB
    *(vu16*)0x04001054 = 0; // REG_BLDY_SUB
    *(vu16*)0x04001010 = 0; // REG_BG0HOFS_SUB
    *(vu16*)0x04001012 = 0; // REG_BG0VOFS_SUB
    REG_BG0CNT_SUB = (0u << 2) | (8u << 8);
    REG_DISPCNT_SUB = 0x10100u;
    REG_MASTER_BRIGHT_SUB = 0;
}

void QuickMenuRenderer::EndSubHud()
{
    REG_MASTER_BRIGHT_SUB = 0x8000 | 16;
    REG_DISPCNT_SUB = 0x10000u;
}

void QuickMenuRenderer::Clear(u8 pal)
{
    if (!_tileMap)
        return;

    u16 entry = static_cast<u16>((pal & 0xFu) << 12); // tile 0 = space
    for (int i = 0; i < COLS * ROWS; ++i)
    {
        _tileMap[i] = entry;
    }
}

void QuickMenuRenderer::FillRow(int y, u8 pal, char ch)
{
    if (!_tileMap || y < 0 || y >= ROWS)
        return;

    u32 tile = (ch >= QM_FONT_FIRST_CHAR && ch <= QM_FONT_LAST_CHAR)
        ? static_cast<u32>(ch - QM_FONT_FIRST_CHAR)
        : (ch == '\x7F' ? QM_FONT_BLOCK_TILE : 0u);
    u16 entry = static_cast<u16>(tile | ((pal & 0xFu) << 12));
    vu16* row = _tileMap + y * COLS;
    for (int x = 0; x < COLS; ++x)
    {
        row[x] = entry;
    }
}

void QuickMenuRenderer::DrawChar(int x, int y, char ch, u8 pal)
{
    if (!_tileMap || x < 0 || x >= COLS || y < 0 || y >= ROWS)
        return;

    u32 tile = (ch >= QM_FONT_FIRST_CHAR && ch <= QM_FONT_LAST_CHAR)
        ? static_cast<u32>(ch - QM_FONT_FIRST_CHAR)
        : (ch == '\x7F' ? QM_FONT_BLOCK_TILE : 0u);
    _tileMap[y * COLS + x] = static_cast<u16>(tile | ((pal & 0xFu) << 12));
}

void QuickMenuRenderer::DrawText(int x, int y, const char* text, u8 pal)
{
    if (!_tileMap || !text || y < 0 || y >= ROWS)
        return;

    while (*text && x < COLS)
    {
        if (x >= 0)
        {
            DrawChar(x, y, *text, pal);
        }
        ++x;
        ++text;
    }
}

void QuickMenuRenderer::DrawTextRight(int rightX, int y, const char* text, u8 pal)
{
    if (!text)
        return;

    int len = static_cast<int>(strlen(text));
    DrawText(rightX - len, y, text, pal);
}

void QuickMenuRenderer::DrawTextFmt(int x, int y, u8 pal, const char* fmt, ...)
{
    char buf[40];
    va_list args;
    va_start(args, fmt);
    mini_vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    DrawText(x, y, buf, pal);
}

void QuickMenuRenderer::DrawHLine(int y, u8 pal)
{
    FillRow(y, pal, '-');
}
