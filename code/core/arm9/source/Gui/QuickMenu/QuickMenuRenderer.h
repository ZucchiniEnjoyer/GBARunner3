#pragma once

enum class QuickMenuRenderTarget : u8
{
    MainEngine,
    SubEngine
};

enum QuickMenuPalette : u8
{
    QM_PAL_NORMAL   = 0,
    QM_PAL_CYAN     = 1,
    QM_PAL_SELECTED = 2,
    QM_PAL_DIM      = 3,
    QM_PAL_GREEN    = 4,
    QM_PAL_WARN     = 5,
    QM_PAL_BANNER   = 6,
    QM_PAL_SEL_VAL  = 7
};

class QuickMenuRenderer
{
    QuickMenuRenderTarget _target = QuickMenuRenderTarget::MainEngine;
    bool _active = false;
    vu16* _tileMap = nullptr;

    u32 _savedDispCnt = 0;
    u16 _savedBg0Cnt = 0;
    u16 _savedBldCnt = 0;
    u16 _savedMasterBright = 0;

    void LoadPalettes(vu16* dstPal) const;

public:
    static constexpr int COLS = 32;
    static constexpr int ROWS = 24;

    void BeginMenu(QuickMenuRenderTarget target);
    void EndMenu(bool refreshFullGbaPalette);

    // Lightweight Sub-Engine HUD setup (when enableCenterAndMask == false)
    void BeginSubHud();
    void EndSubHud();

    void Clear(u8 pal = QM_PAL_NORMAL);
    void FillRow(int y, u8 pal, char ch = ' ');
    void DrawChar(int x, int y, char ch, u8 pal);
    void DrawText(int x, int y, const char* text, u8 pal);
    void DrawTextRight(int rightX, int y, const char* text, u8 pal);
    void DrawTextFmt(int x, int y, u8 pal, const char* fmt, ...);
    void DrawHLine(int y, u8 pal);
};
