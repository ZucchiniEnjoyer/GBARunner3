#include "common.h"
#include <string.h>
#include <mini-printf.h>
#include <libtwl/gfx/gfx.h>
#include <libtwl/gfx/gfxOam.h>
#include <libtwl/mem/memVram.h>
#include "cp15.h"
#include "GbaHeader.h"
#include "GbaIoRegOffsets.h"
#include "Core/Environment.h"
#include "Emulator/IoRegisters.h"
#include "Fat/ff.h"
#include "Fat/FsIpc.h"
#include "Save/Save.h"
#include "SdCache/SdCache.h"
#include "Peripherals/Gpio/RomGpio.h"
#include "Peripherals/Sound/Dsp/GbaSoundDsp.h"
#include "Application/InputMapper.h"
#include "Application/GbaBorderService.h"
#include "Application/GbaDisplayConfigurationService.h"
#include "Application/Settings/AppSettingsService.h"
#include "SystemIpc.h"
#include "QuickMenuRenderer.h"
#include "QuickMenu.h"

#pragma GCC optimize("Os")

#define DS_REG_DISPSTAT             (*(vu16*)0x04000004)
#define DS_REG_VCOUNT               (*(vu16*)0x04000006)
#define DS_REG_KEYINPUT             (*(vu16*)0x04000130)
#define DS_REG_IF                   (*(vu32*)0x04000214)
#define DS_KEY_A                    (1u << 0)
#define DS_KEY_B                    (1u << 1)
#define DS_KEY_SELECT               (1u << 2)
#define DS_KEY_START                (1u << 3)
#define DS_KEY_RIGHT                (1u << 4)
#define DS_KEY_LEFT                 (1u << 5)
#define DS_KEY_UP                   (1u << 6)
#define DS_KEY_DOWN                 (1u << 7)
#define DS_KEY_R                    (1u << 8)
#define DS_KEY_L                    (1u << 9)
#define DS_KEY_HOTKEY_MENU          (DS_KEY_L | DS_KEY_R | DS_KEY_START)

#define MENU_SETTINGS_FILE_PATH     "/_gba/gbarunner3.json"
#define TOUCH_DEBOUNCE_FRAMES       4
#define LIVE_HUD_REFRESH_FRAMES     30

extern GbaHeader gRomHeader;
extern "C"
{
    extern volatile u32 vm_nestedIrqLevel;
    u32 qm_callOnMenuStack(u32 (*fn)(void));
    [[noreturn]] void qm_trampolineSoftReset(void);
}

enum QuickMenuAction : u32
{
    QM_ACTION_RESUME = 0,
    QM_ACTION_SOFT_RESET = 1
};

enum QuickMenuTab : u8
{
    TAB_MAIN = 0,
    TAB_VIDEO = 1,
    TAB_INPUT = 2,
    TAB_INFO = 3,
    TAB_COUNT = 4
};

enum ConfirmMode : u8
{
    CONFIRM_NONE = 0,
    CONFIRM_SOFT_RESET = 1,
    CONFIRM_EXIT = 2
};

enum InputPresetId : u8
{
    PRESET_DEFAULT = 0,
    PRESET_SNES = 1,
    PRESET_XY_LR = 2,
    PRESET_XY_TURBO = 3,
    PRESET_CUSTOM = 4
};

static QuickMenuRenderer sRenderer;
static volatile bool sInQuickMenu = false;
static bool sLiveHudActive = false;
static bool sTouchReleased = false;
static bool sHotkeyReleased = false;
static u8 sTouchUpFrames = 0;
static u8 sTouchHeldFrames = 0;
static u8 sHotkeyHeldFrames = 0;
static u8 sLiveHudFrameCounter = 0;

static u8 sTab = TAB_MAIN;
static u8 sCursor[TAB_COUNT] = { 0, 0, 0, 0 };
static ConfirmMode sConfirm = CONFIRM_NONE;
static char sToastMsg[33] = { 0 };
static u8 sToastPal = QM_PAL_GREEN;
static u8 sToastTimer = 0;

static bool sBacklightFiveLevel = true;
static u8 sBacklightLevel = 3;

static const char* const sColorProfileNames[] =
{
    "None", "AGB-001", "AGS-101", "OXY-001",
    "NTR-001", "USG-001", "PSP-01g", "NSW IPS",
    "NSW OLED", "VBA", "No$GBA", "mGBA"
};

static constexpr u32 kColorProfileCount = sizeof(sColorProfileNames) / sizeof(sColorProfileNames[0]);

static const char* const sBorderNames[] = { "None", "Default", "Game" };
static const char* const sPresetNames[] = { "Default", "SNES", "X=L Y=R", "X,Y Turbo", "Custom" };

static const char* const sButtonActionNames[] =
{
    "None", "A", "B", "Select", "Start",
    "Right", "Left", "Up", "Down", "R", "L",
    "Turbo A", "Turbo B", "Trb Sel", "Trb St",
    "Trb Rgt", "Trb Lft", "Trb Up", "Trb Dn",
    "Turbo R", "Turbo L"
};

static constexpr u32 kButtonActionCount = sizeof(sButtonActionNames) / sizeof(sButtonActionNames[0]);

static const DsPhysicalButton sEditableButtons[] =
{
    DS_BTN_X, DS_BTN_Y, DS_BTN_A, DS_BTN_B, DS_BTN_L, DS_BTN_R
};

static const char* const sEditableButtonLabels[] =
{
    "DS X Button", "DS Y Button", "DS A Button",
    "DS B Button", "DS L Button", "DS R Button"
};

static void waitForVBlankPoll(void)
{
    while (DS_REG_VCOUNT >= 192);
    while (DS_REG_VCOUNT < 192);
}

static void setToast(const char* msg, u8 pal)
{
    strncpy(sToastMsg, msg, sizeof(sToastMsg) - 1);
    sToastMsg[sizeof(sToastMsg) - 1] = '\0';
    sToastPal = pal;
    sToastTimer = 150; // ~2.5 seconds
}

static InputPresetId detectInputPreset(const InputSettings& inp)
{
    auto matches = [&](const InputSettings& ref) -> bool
    {
        for (u32 i = 0; i < DS_BTN_COUNT; ++i)
        {
            if (inp.buttonMap[i] != ref.buttonMap[i])
                return false;
        }
        return true;
    };

    InputSettings def;
    if (matches(def))
        return PRESET_DEFAULT;

    InputSettings snes;
    snes.buttonMap[DS_BTN_B] = GbaButtonAction::A;
    snes.buttonMap[DS_BTN_Y] = GbaButtonAction::B;
    snes.buttonMap[DS_BTN_A] = GbaButtonAction::A;
    snes.buttonMap[DS_BTN_X] = GbaButtonAction::B;
    if (matches(snes))
        return PRESET_SNES;

    InputSettings xylr;
    xylr.buttonMap[DS_BTN_X] = GbaButtonAction::L;
    xylr.buttonMap[DS_BTN_Y] = GbaButtonAction::R;
    if (matches(xylr))
        return PRESET_XY_LR;

    InputSettings xyt;
    xyt.buttonMap[DS_BTN_X] = GbaButtonAction::TurboA;
    xyt.buttonMap[DS_BTN_Y] = GbaButtonAction::TurboB;
    if (matches(xyt))
        return PRESET_XY_TURBO;

    return PRESET_CUSTOM;
}

static void applyPresetById(InputPresetId id, InputSettings& inp)
{
    InputSettings def;
    for (u32 i = 0; i < DS_BTN_COUNT; ++i)
    {
        inp.buttonMap[i] = def.buttonMap[i];
    }

    switch (id)
    {
        case PRESET_SNES:
            inp.buttonMap[DS_BTN_B] = GbaButtonAction::A;
            inp.buttonMap[DS_BTN_Y] = GbaButtonAction::B;
            inp.buttonMap[DS_BTN_A] = GbaButtonAction::A;
            inp.buttonMap[DS_BTN_X] = GbaButtonAction::B;
            break;
        case PRESET_XY_LR:
            inp.buttonMap[DS_BTN_X] = GbaButtonAction::L;
            inp.buttonMap[DS_BTN_Y] = GbaButtonAction::R;
            break;
        case PRESET_XY_TURBO:
            inp.buttonMap[DS_BTN_X] = GbaButtonAction::TurboA;
            inp.buttonMap[DS_BTN_Y] = GbaButtonAction::TurboB;
            break;
        default:
            break;
    }

    input_applySettings(inp);
}

static void formatBatteryString(char* out, u32 outSize, u8& outPal)
{
    dc_invalidateLine(&gSystemShared.arm7ToArm9);
    u16 batt = gSystemShared.arm7ToArm9.arm7Battery;
    bool isDsi = (batt & BATTERY_FLAG_DSI_MODE) != 0;
    bool charging = (batt & BATTERY_FLAG_CHARGING) != 0;
    u32 lvl = batt & BATTERY_LEVEL_MASK;

    if (charging)
    {
        mini_snprintf(out, outSize, "[CHG] Charging");
        outPal = QM_PAL_CYAN;
        return;
    }

    if (isDsi)
    {
        u32 bars = 0;
        if (lvl >= 0xEu) bars = 4;
        else if (lvl >= 0xAu) bars = 3;
        else if (lvl >= 0x6u) bars = 2;
        else if (lvl >= 0x2u) bars = 1;

        char barStr[5] = { ' ', ' ', ' ', ' ', '\0' };
        for (u32 i = 0; i < bars; ++i)
            barStr[i] = '\x7F';
        mini_snprintf(out, outSize, "[%s] %u/4", barStr, bars);
        outPal = (bars <= 1) ? QM_PAL_WARN : (bars == 2 ? QM_PAL_NORMAL : QM_PAL_GREEN);
    }
    else
    {
        bool low = (lvl <= 0x3u);
        mini_snprintf(out, outSize, low ? "Low" : "OK");
        outPal = low ? QM_PAL_WARN : QM_PAL_GREEN;
    }
}

static void formatShortRtcTime(char* out, u32 outSize)
{
    u8 dt[7];
    if (rtc_getCurrentDateTimeBcd(dt))
    {
        mini_snprintf(out, outSize, "%02X:%02X", dt[4] & 0x3Fu, dt[5]);
    }
    else
    {
        mini_snprintf(out, outSize, "--:--");
    }
}

static void drawDiagnosticsBlock(QuickMenuRenderer& r, int startRow, bool isLiveHud)
{
    const auto& app = gAppSettingsService.GetAppSettings();

    char title[13];
    memcpy(title, gRomHeader.gameTitle, 12);
    title[12] = '\0';
    for (int i = 11; i >= 0 && (title[i] == ' ' || title[i] == '\0'); --i)
        title[i] = '\0';

    char code[5];
    code[0] = static_cast<char>(gRomHeader.gameCode & 0xFF);
    code[1] = static_cast<char>((gRomHeader.gameCode >> 8) & 0xFF);
    code[2] = static_cast<char>((gRomHeader.gameCode >> 16) & 0xFF);
    code[3] = static_cast<char>((gRomHeader.gameCode >> 24) & 0xFF);
    code[4] = '\0';

    int y = startRow;

    r.FillRow(y, QM_PAL_NORMAL);
    r.DrawText(1, y, "Game:", QM_PAL_CYAN);
    r.DrawTextFmt(7, y, QM_PAL_NORMAL, "%s [%s v%02X]", title, code, gRomHeader.softwareVersion);
    y++;

    r.FillRow(y, QM_PAL_NORMAL);
    r.DrawText(1, y, "Mode:", QM_PAL_CYAN);
    if (Environment::IsDsiMode())
    {
        const char* clk = app.runSettings.forceDSModeArm9ClockSpeed ? "67MHz" : "134MHz";
        const char* ram = Environment::HasExtendedDsiRam() ? "16MB" : "4MB";
        r.DrawTextFmt(7, y, QM_PAL_GREEN, "DSi %s (%s RAM)", clk, ram);
    }
    else
    {
        r.DrawText(7, y, "NDS 67MHz (4MB RAM)", QM_PAL_NORMAL);
    }
    y++;

    r.FillRow(y, QM_PAL_NORMAL);
    r.DrawText(1, y, "Audio:", QM_PAL_CYAN);
    r.DrawText(8, y, gbas_dspGetStatusString(), gGbaSoundUseDsp ? QM_PAL_GREEN : QM_PAL_NORMAL);
    y++;

    if (!isLiveHud && Environment::IsDsiMode())
    {
        char dspDbg[28];
        gbas_dspFormatDebugInfo(dspDbg, sizeof(dspDbg));
        r.FillRow(y, QM_PAL_NORMAL);
        r.DrawText(1, y, "DSP:", QM_PAL_CYAN);
        r.DrawText(8, y, dspDbg, QM_PAL_DIM);
        y++;
    }

    r.FillRow(y, QM_PAL_NORMAL);
    r.DrawText(1, y, "Cache:", QM_PAL_CYAN);
    r.DrawText(8, y, gSdcUsingExtendedRam ? "10MB DSi Extended" : "1MB Standard",
        gSdcUsingExtendedRam ? QM_PAL_GREEN : QM_PAL_NORMAL);
    y++;

    u32 totalBlk = gSdcTotalBlockCount > 0 ? gSdcTotalBlockCount : 1;
    u32 pct = (gSdcUsedBlockCount * 100u) / totalBlk;
    r.FillRow(y, QM_PAL_NORMAL);
    r.DrawText(1, y, "Used:", QM_PAL_CYAN);
    r.DrawTextFmt(8, y, QM_PAL_NORMAL, "%u/%u (%u%%)", gSdcUsedBlockCount, gSdcTotalBlockCount, pct);
    y++;

    r.FillRow(y, QM_PAL_NORMAL);
    r.DrawText(1, y, "Preld:", QM_PAL_CYAN);
    r.DrawTextFmt(8, y, QM_PAL_NORMAL, "%u blk  Miss:%u", gSdcPreloadedBlockCount, gSdcMissCount);
    y++;

    u8 dt[7];
    r.FillRow(y, QM_PAL_NORMAL);
    r.DrawText(1, y, "Clock:", QM_PAL_CYAN);
    if (rtc_getCurrentDateTimeBcd(dt))
    {
        r.DrawTextFmt(8, y, QM_PAL_NORMAL, "20%02X-%02X-%02X %02X:%02X:%02X",
            dt[0], dt[1], dt[2], dt[4] & 0x3Fu, dt[5], dt[6]);
    }
    else
    {
        r.DrawText(8, y, "Unavailable", QM_PAL_DIM);
    }
    y++;

    r.FillRow(y, QM_PAL_NORMAL);
    r.DrawText(1, y, "RTC:", QM_PAL_CYAN);
    if (rtc_isEnabled())
    {
        s64 off = rtc_getOffsetSeconds();
        char sign = off < 0 ? '-' : '+';
        u32 absOff = static_cast<u32>(off < 0 ? -off : off);
        r.DrawTextFmt(8, y, QM_PAL_GREEN, "Active (Off %c%us)", sign, absOff);
    }
    else
    {
        r.DrawText(8, y, "Disabled (No GPIO)", QM_PAL_DIM);
    }
    y++;

    char battBuf[24];
    u8 battPal = QM_PAL_NORMAL;
    formatBatteryString(battBuf, sizeof(battBuf), battPal);
    r.FillRow(y, QM_PAL_NORMAL);
    r.DrawText(1, y, "Batt:", QM_PAL_CYAN);
    r.DrawText(8, y, battBuf, battPal);
    y++;

    r.FillRow(y, QM_PAL_NORMAL);
    r.DrawText(1, y, "Save:", QM_PAL_CYAN);
    if (gGbaSaveShared.saveDataSize > 0)
    {
        dc_invalidateLine(&gGbaSaveShared);
        bool clean = (gGbaSaveShared.saveState == GBA_SAVE_STATE_CLEAN);
        r.DrawTextFmt(8, y, clean ? QM_PAL_GREEN : QM_PAL_WARN, "%uKB SRAM (%s)",
            gGbaSaveShared.saveDataSize / 1024u, clean ? "Clean" : "Dirty");
    }
    else
    {
        r.DrawText(8, y, "Direct / Flash / EEP", QM_PAL_NORMAL);
    }
    y++;

    r.FillRow(y, QM_PAL_NORMAL);
    r.DrawText(1, y, "Frame:", QM_PAL_CYAN);
    if (isLiveHud)
    {
        r.DrawTextFmt(8, y, QM_PAL_DIM, "%u", emu_frameCounter);
    }
    else
    {
        u32 maxLvl = sBacklightFiveLevel ? 5u : 4u;
        r.DrawTextFmt(8, y, QM_PAL_NORMAL, "%u  Bkl:%u/%u", emu_frameCounter,
            static_cast<u32>(sBacklightLevel) + 1u, maxLvl);
    }
}

static void drawLiveHud(void)
{
    sRenderer.FillRow(0, QM_PAL_BANNER);
    sRenderer.DrawText(1, 0, "GBARunner3 HUD", QM_PAL_BANNER);
    char clk[8];
    formatShortRtcTime(clk, sizeof(clk));
    sRenderer.DrawTextRight(31, 0, clk, QM_PAL_BANNER);

    sRenderer.DrawHLine(1, QM_PAL_DIM);
    drawDiagnosticsBlock(sRenderer, 3, true);
    sRenderer.DrawHLine(21, QM_PAL_DIM);
    sRenderer.FillRow(22, QM_PAL_NORMAL);
    sRenderer.DrawText(1, 22, "L+R+Start or Tap: Quick Menu", QM_PAL_DIM);
    sRenderer.FillRow(23, QM_PAL_NORMAL);
}

static u32 liveHudRefreshOnMenuStack(void)
{
    drawLiveHud();
    return 0;
}

static void drawMenuRow(int y, bool selected, const char* label, const char* value, u8 valPal = QM_PAL_NORMAL)
{
    u8 rowPal = selected ? QM_PAL_SELECTED : QM_PAL_NORMAL;
    u8 vPal = selected ? QM_PAL_SEL_VAL : valPal;
    sRenderer.FillRow(y, rowPal);
    sRenderer.DrawChar(0, y, selected ? '>' : ' ', rowPal);
    sRenderer.DrawText(2, y, label, rowPal);
    if (value && value[0] != '\0')
    {
        sRenderer.DrawTextRight(31, y, value, vPal);
    }
}

static u8 getItemCountForTab(u8 tab)
{
    switch (tab)
    {
        case TAB_MAIN:  return 12;
        case TAB_VIDEO: return 9;
        case TAB_INPUT: return 10;
        case TAB_INFO:  return 0;
        default:        return 0;
    }
}

static void renderMenu(void)
{
    const auto& app = gAppSettingsService.GetAppSettings();
    const auto& disp = app.displaySettings;
    const auto& inp = app.inputSettings;

    sRenderer.Clear(QM_PAL_NORMAL);

    // Row 0: Title Banner + Clock
    sRenderer.FillRow(0, QM_PAL_BANNER);
    sRenderer.DrawText(1, 0, "GBARunner3 Menu", QM_PAL_BANNER);
    char clk[8];
    formatShortRtcTime(clk, sizeof(clk));
    sRenderer.DrawTextRight(31, 0, clk, QM_PAL_BANNER);

    // Row 1: Tab strip
    static const char* const kTabNames[TAB_COUNT] = { "MAIN", "VIDEO", "INPUT", "INFO" };
    static const int kTabX[TAB_COUNT] = { 1, 8, 16, 24 };
    sRenderer.FillRow(1, QM_PAL_NORMAL);
    for (u8 t = 0; t < TAB_COUNT; ++t)
    {
        if (t == sTab)
        {
            sRenderer.DrawTextFmt(kTabX[t], 1, QM_PAL_SELECTED, "[%s]", kTabNames[t]);
        }
        else
        {
            sRenderer.DrawTextFmt(kTabX[t] + 1, 1, QM_PAL_DIM, "%s", kTabNames[t]);
        }
    }

    sRenderer.DrawHLine(2, QM_PAL_DIM);

    char val[24];
    u8 cur = sCursor[sTab];

    if (sTab == TAB_MAIN)
    {
        int y = 4;
        drawMenuRow(y++, cur == 0, "Resume Game", "[A/B]", QM_PAL_GREEN);

        mini_snprintf(val, sizeof(val), "< %u/%u >",
            static_cast<u32>(sBacklightLevel) + 1u, sBacklightFiveLevel ? 5u : 4u);
        drawMenuRow(y++, cur == 1, "Backlight", val, QM_PAL_CYAN);

        drawMenuRow(y++, cur == 2, "GBA Screen",
            disp.gbaScreen == GbaScreen::Top ? "< Top >" : "< Bottom >", QM_PAL_NORMAL);

        u32 cpIdx = static_cast<u32>(disp.gbaColorCorrection);
        if (cpIdx >= kColorProfileCount) cpIdx = 0;
        mini_snprintf(val, sizeof(val), "< %s >", sColorProfileNames[cpIdx]);
        drawMenuRow(y++, cur == 3, "Color Profile", val, QM_PAL_NORMAL);

        drawMenuRow(y++, cur == 4, "Center & Mask",
            disp.enableCenterAndMask ? "< On >" : "< Off >",
            disp.enableCenterAndMask ? QM_PAL_GREEN : QM_PAL_DIM);

        const char* hudStr = disp.enableCenterAndMask ? "(Center Off)" : (disp.enableLiveHud ? "< On >" : "< Off >");
        u8 hudPal = disp.enableCenterAndMask ? QM_PAL_DIM : (disp.enableLiveHud ? QM_PAL_GREEN : QM_PAL_DIM);
        drawMenuRow(y++, cur == 5, "Live HUD", hudStr, hudPal);

        InputPresetId preset = detectInputPreset(inp);
        mini_snprintf(val, sizeof(val), "< %s >", sPresetNames[preset]);
        drawMenuRow(y++, cur == 6, "Input Preset", val, QM_PAL_NORMAL);

        const char* dspStr = Environment::IsDsiMode()
            ? (app.runSettings.useDsiDspAudio ? "< On >" : "< Off >")
            : "(NDS Only)";
        u8 dspPal = Environment::IsDsiMode()
            ? (app.runSettings.useDsiDspAudio ? QM_PAL_GREEN : QM_PAL_DIM)
            : QM_PAL_DIM;
        drawMenuRow(y++, cur == 7, "DSi DSP Audio", dspStr, dspPal);

        drawMenuRow(y++, cur == 8, "Save Settings", "[A]", QM_PAL_CYAN);
        drawMenuRow(y++, cur == 9, "Save States", "(Stage 6)", QM_PAL_DIM);

        drawMenuRow(y++, cur == 10, "Soft Reset GBA",
            sConfirm == CONFIRM_SOFT_RESET ? "CONFIRM [A]" : "[A]",
            sConfirm == CONFIRM_SOFT_RESET ? QM_PAL_WARN : QM_PAL_DIM);

        drawMenuRow(y++, cur == 11, "Exit to Launcher",
            sConfirm == CONFIRM_EXIT ? "CONFIRM [A]" : "[A]",
            sConfirm == CONFIRM_EXIT ? QM_PAL_WARN : QM_PAL_DIM);
    }
    else if (sTab == TAB_VIDEO)
    {
        int y = 4;
        mini_snprintf(val, sizeof(val), "< %u/%u >",
            static_cast<u32>(sBacklightLevel) + 1u, sBacklightFiveLevel ? 5u : 4u);
        drawMenuRow(y++, cur == 0, "Backlight", val, QM_PAL_CYAN);

        drawMenuRow(y++, cur == 1, "GBA Screen",
            disp.gbaScreen == GbaScreen::Top ? "< Top >" : "< Bottom >", QM_PAL_NORMAL);

        u32 cpIdx = static_cast<u32>(disp.gbaColorCorrection);
        if (cpIdx >= kColorProfileCount) cpIdx = 0;
        mini_snprintf(val, sizeof(val), "< %s >", sColorProfileNames[cpIdx]);
        drawMenuRow(y++, cur == 2, "Color Profile", val, QM_PAL_NORMAL);

        mini_snprintf(val, sizeof(val), "< %u >", disp.gbaDisplayGamma);
        drawMenuRow(y++, cur == 3, "Display Gamma", val, QM_PAL_NORMAL);

        mini_snprintf(val, sizeof(val), "< %u/16 >", disp.gbaScreenBrightness);
        drawMenuRow(y++, cur == 4, "GBA Brightness", val, QM_PAL_NORMAL);

        drawMenuRow(y++, cur == 5, "Center & Mask",
            disp.enableCenterAndMask ? "< On >" : "< Off >",
            disp.enableCenterAndMask ? QM_PAL_GREEN : QM_PAL_DIM);

        u32 bIdx = static_cast<u32>(disp.borderImage);
        if (bIdx > 2) bIdx = 0;
        mini_snprintf(val, sizeof(val), "< %s >", sBorderNames[bIdx]);
        drawMenuRow(y++, cur == 6, "Border Image", val, QM_PAL_NORMAL);

        const char* hudStr = disp.enableCenterAndMask ? "(Center Off)" : (disp.enableLiveHud ? "< On >" : "< Off >");
        u8 hudPal = disp.enableCenterAndMask ? QM_PAL_DIM : (disp.enableLiveHud ? QM_PAL_GREEN : QM_PAL_DIM);
        drawMenuRow(y++, cur == 7, "Live HUD (Sub)", hudStr, hudPal);

        drawMenuRow(y++, cur == 8, "Save Settings", "[A]", QM_PAL_CYAN);
    }
    else if (sTab == TAB_INPUT)
    {
        int y = 4;
        InputPresetId preset = detectInputPreset(inp);
        mini_snprintf(val, sizeof(val), "< %s >", sPresetNames[preset]);
        drawMenuRow(y++, cur == 0, "Preset", val, QM_PAL_CYAN);

        for (u32 i = 0; i < 6; ++i)
        {
            u32 actIdx = static_cast<u32>(inp.buttonMap[sEditableButtons[i]]);
            if (actIdx >= kButtonActionCount) actIdx = 0;
            mini_snprintf(val, sizeof(val), "< %s >", sButtonActionNames[actIdx]);
            drawMenuRow(y++, cur == (i + 1), sEditableButtonLabels[i], val,
                actIdx == 0 ? QM_PAL_DIM : QM_PAL_NORMAL);
        }

        u32 hz = inp.turboSpeed > 0 ? (30u / inp.turboSpeed) : 30u;
        if (hz == 0) hz = 1;
        mini_snprintf(val, sizeof(val), "< %u (~%uHz) >", inp.turboSpeed, hz);
        drawMenuRow(y++, cur == 7, "Turbo Speed", val, QM_PAL_NORMAL);

        drawMenuRow(y++, cur == 8, "Touch -> Menu",
            inp.touchOpensMenu ? "< On >" : "< Off >",
            inp.touchOpensMenu ? QM_PAL_GREEN : QM_PAL_DIM);

        drawMenuRow(y++, cur == 9, "Save Settings", "[A]", QM_PAL_CYAN);
    }
    else
    {
        drawDiagnosticsBlock(sRenderer, 4, false);
    }

    // Bottom status bar
    sRenderer.DrawHLine(21, QM_PAL_DIM);
    sRenderer.FillRow(22, QM_PAL_NORMAL);
    if (sToastTimer > 0 && sToastMsg[0] != '\0')
    {
        sRenderer.DrawText(1, 22, sToastMsg, sToastPal);
    }
    else
    {
        char battBuf[24];
        u8 battPal = QM_PAL_DIM;
        formatBatteryString(battBuf, sizeof(battBuf), battPal);
        sRenderer.DrawText(1, 22, "Batt:", QM_PAL_DIM);
        sRenderer.DrawText(7, 22, battBuf, battPal);
    }

    sRenderer.FillRow(23, QM_PAL_BANNER);
    sRenderer.DrawText(1, 23, "A:OK B:Back L/R:Tab <>:Edit", QM_PAL_BANNER);
}

static void adjustBacklight(int delta)
{
    int maxLvl = sBacklightFiveLevel ? 4 : 3;
    int next = static_cast<int>(sBacklightLevel) + delta;
    if (next < 0) next = 0;
    if (next > maxLvl) next = maxLvl;
    if (next != static_cast<int>(sBacklightLevel))
    {
        u32 resp = sysipc_setBacklightLevel(static_cast<u32>(next));
        sBacklightLevel = static_cast<u8>(resp & 0xFFu);
    }
}

static void adjustColorProfile(DisplaySettings& disp, int delta)
{
    int idx = static_cast<int>(disp.gbaColorCorrection) + delta;
    if (idx < 0) idx = static_cast<int>(kColorProfileCount) - 1;
    if (idx >= static_cast<int>(kColorProfileCount)) idx = 0;
    disp.gbaColorCorrection = static_cast<GbaColorCorrection>(idx);
}

static void adjustPreset(InputSettings& inp, int delta)
{
    InputPresetId cur = detectInputPreset(inp);
    int idx = static_cast<int>(cur);
    if (cur == PRESET_CUSTOM)
    {
        idx = (delta >= 0) ? PRESET_DEFAULT : PRESET_XY_TURBO;
    }
    else
    {
        idx += delta;
        if (idx < 0) idx = PRESET_XY_TURBO;
        if (idx > PRESET_XY_TURBO) idx = PRESET_DEFAULT;
    }
    applyPresetById(static_cast<InputPresetId>(idx), inp);
}

static void adjustButtonMapping(InputSettings& inp, DsPhysicalButton btn, int delta)
{
    int idx = static_cast<int>(inp.buttonMap[btn]) + delta;
    if (idx < 0) idx = static_cast<int>(kButtonActionCount) - 1;
    if (idx >= static_cast<int>(kButtonActionCount)) idx = 0;
    inp.buttonMap[btn] = static_cast<GbaButtonAction>(idx);
    input_applySettings(inp);
}

static void doSaveSettings(void)
{
    if (gAppSettingsService.TrySaveAppSettings(MENU_SETTINGS_FILE_PATH))
    {
        setToast("Saved to /_gba/gbarunner3.json", QM_PAL_GREEN);
    }
    else
    {
        setToast("Failed to save settings!", QM_PAL_WARN);
    }
}

// Returns: 0 = continue menu, 1 = resume, 2 = soft reset, 3 = exit to launcher
static u32 handleItemEdit(int delta, bool isActivate, bool origCenterAndMask)
{
    auto& app = gAppSettingsService.GetAppSettings();
    auto& disp = app.displaySettings;
    auto& inp = app.inputSettings;
    u8 cur = sCursor[sTab];

    if (sTab == TAB_MAIN)
    {
        switch (cur)
        {
            case 0: // Resume
                if (isActivate) return 1;
                break;
            case 1: // Backlight
                adjustBacklight(delta != 0 ? delta : 1);
                break;
            case 2: // GBA Screen
                disp.gbaScreen = (disp.gbaScreen == GbaScreen::Top) ? GbaScreen::Bottom : GbaScreen::Top;
                break;
            case 3: // Color Profile
                adjustColorProfile(disp, delta != 0 ? delta : 1);
                break;
            case 4: // Center & Mask
                disp.enableCenterAndMask = !disp.enableCenterAndMask;
                break;
            case 5: // Live HUD
                if (disp.enableCenterAndMask)
                {
                    setToast("Turn Center & Mask Off first", QM_PAL_DIM);
                }
                else
                {
                    disp.enableLiveHud = !disp.enableLiveHud;
                }
                break;
            case 6: // Input Preset
                adjustPreset(inp, delta != 0 ? delta : 1);
                break;
            case 7: // DSi DSP Audio
                if (Environment::IsDsiMode())
                {
                    app.runSettings.useDsiDspAudio = !app.runSettings.useDsiDspAudio;
                    setToast("Apply via Soft Reset GBA", QM_PAL_CYAN);
                }
                else
                {
                    setToast("DSP Audio requires DSi mode", QM_PAL_DIM);
                }
                break;
            case 8: // Save Settings
                if (isActivate) doSaveSettings();
                break;
            case 9: // Save States
                if (isActivate) setToast("Save States coming in Stage 6", QM_PAL_CYAN);
                break;
            case 10: // Soft Reset GBA
                if (isActivate)
                {
                    if (sConfirm == CONFIRM_SOFT_RESET)
                        return 2;
                    sConfirm = CONFIRM_SOFT_RESET;
                    setToast("Press A again to Soft Reset!", QM_PAL_WARN);
                }
                break;
            case 11: // Exit to Launcher
                if (isActivate)
                {
                    if (sConfirm == CONFIRM_EXIT)
                        return 3;
                    sConfirm = CONFIRM_EXIT;
                    setToast("Press A again to Exit!", QM_PAL_WARN);
                }
                break;
        }
    }
    else if (sTab == TAB_VIDEO)
    {
        switch (cur)
        {
            case 0: // Backlight
                adjustBacklight(delta != 0 ? delta : 1);
                break;
            case 1: // GBA Screen
                disp.gbaScreen = (disp.gbaScreen == GbaScreen::Top) ? GbaScreen::Bottom : GbaScreen::Top;
                break;
            case 2: // Color Profile
                adjustColorProfile(disp, delta != 0 ? delta : 1);
                break;
            case 3: // Gamma
            {
                int g = static_cast<int>(disp.gbaDisplayGamma) + (delta != 0 ? delta : 1);
                if (g < DISPLAY_SETTINGS_GBA_DISPLAY_GAMMA_MIN) g = DISPLAY_SETTINGS_GBA_DISPLAY_GAMMA_MAX;
                if (g > DISPLAY_SETTINGS_GBA_DISPLAY_GAMMA_MAX) g = DISPLAY_SETTINGS_GBA_DISPLAY_GAMMA_MIN;
                disp.gbaDisplayGamma = static_cast<u16>(g);
                break;
            }
            case 4: // GBA Brightness
            {
                int b = static_cast<int>(disp.gbaScreenBrightness) + (delta != 0 ? delta : 1);
                if (b < DISPLAY_SETTINGS_GBA_SCREEN_BRIGHTNESS_MIN) b = DISPLAY_SETTINGS_GBA_SCREEN_BRIGHTNESS_MAX;
                if (b > DISPLAY_SETTINGS_GBA_SCREEN_BRIGHTNESS_MAX) b = DISPLAY_SETTINGS_GBA_SCREEN_BRIGHTNESS_MIN;
                disp.gbaScreenBrightness = static_cast<u16>(b);
                if (origCenterAndMask)
                {
                    REG_MASTER_BRIGHT_SUB = 0x8000 | (16 - disp.gbaScreenBrightness);
                }
                else
                {
                    REG_MASTER_BRIGHT = 0x8000 | (16 - disp.gbaScreenBrightness);
                }
                break;
            }
            case 5: // Center & Mask
                disp.enableCenterAndMask = !disp.enableCenterAndMask;
                break;
            case 6: // Border Image
            {
                int bi = static_cast<int>(disp.borderImage) + (delta != 0 ? delta : 1);
                if (bi < 0) bi = 2;
                if (bi > 2) bi = 0;
                disp.borderImage = static_cast<GbaBorderImage>(bi);
                break;
            }
            case 7: // Live HUD
                if (disp.enableCenterAndMask)
                {
                    setToast("Turn Center & Mask Off first", QM_PAL_DIM);
                }
                else
                {
                    disp.enableLiveHud = !disp.enableLiveHud;
                }
                break;
            case 8: // Save Settings
                if (isActivate) doSaveSettings();
                break;
        }
    }
    else if (sTab == TAB_INPUT)
    {
        if (cur == 0)
        {
            adjustPreset(inp, delta != 0 ? delta : 1);
        }
        else if (cur >= 1 && cur <= 6)
        {
            adjustButtonMapping(inp, sEditableButtons[cur - 1], delta != 0 ? delta : 1);
        }
        else if (cur == 7)
        {
            int sp = static_cast<int>(inp.turboSpeed) + (delta != 0 ? delta : 1);
            if (sp < INPUT_SETTINGS_TURBO_SPEED_MIN) sp = INPUT_SETTINGS_TURBO_SPEED_MAX;
            if (sp > INPUT_SETTINGS_TURBO_SPEED_MAX) sp = INPUT_SETTINGS_TURBO_SPEED_MIN;
            inp.turboSpeed = static_cast<u16>(sp);
            input_applySettings(inp);
        }
        else if (cur == 8)
        {
            inp.touchOpensMenu = !inp.touchOpensMenu;
        }
        else if (cur == 9)
        {
            if (isActivate) doSaveSettings();
        }
    }

    return 0;
}

static void clearSubOamAndCaptureVram(void)
{
    mem_setVramCMapping(MEM_VRAM_C_LCDC);
    mem_setVramDMapping(MEM_VRAM_D_LCDC);
    for (u32 i = 0; i < 128; ++i)
    {
        GFX_OAM_SUB[i * 4 + 0] = 0x0200; // disable OAM entry
        GFX_OAM_SUB[i * 4 + 1] = 0;
        GFX_OAM_SUB[i * 4 + 2] = 0;
    }
    memset((void*)0x06840000, 0, 128 * 1024);
    memset((void*)0x06860000, 0, 128 * 1024);
}

static void configureLiveHudForCurrentSettings(void)
{
    const auto& disp = gAppSettingsService.GetAppSettings().displaySettings;
    if (!disp.enableCenterAndMask && disp.enableLiveHud)
    {
        emu_captureEnabled = 0;
        REG_DISPCAPCNT = 0;
        sRenderer.BeginSubHud();
        drawLiveHud();
        if (disp.gbaScreen == GbaScreen::Top)
            sysipc_setBottomBacklight(true);
        else
            sysipc_setTopBacklight(true);
        sLiveHudActive = true;
        sLiveHudFrameCounter = LIVE_HUD_REFRESH_FRAMES;
    }
    else
    {
        if (sLiveHudActive)
        {
            sRenderer.EndSubHud();
            sLiveHudActive = false;
        }
        if (disp.gbaScreen == GbaScreen::Top)
            sysipc_setBottomBacklight(false);
        else
            sysipc_setTopBacklight(false);
        emu_captureEnabled = disp.enableCenterAndMask ? 1 : 0;
    }
}

static u32 runQuickMenuOnMenuStack(void)
{
    // 1. Ensure SD/FS is idle and flush any dirty SRAM save to SD before menu actions
    fs_waitForCompletionOfCurrentTransaction(false);
    dc_invalidateLine(&gGbaSaveShared);
    if (gGbaSaveShared.saveState != GBA_SAVE_STATE_CLEAN)
    {
        sav_writeSaveToFile();
    }

    // 2. Freeze GBA hardware timers TM0..TM3 at their exact live counter ticks
    u16 savedTmCntH[4];
    u16 savedTmCurVal[4];
    for (u32 i = 0; i < 4; ++i)
    {
        savedTmCntH[i] = *(vu16*)(0x04000102u + i * 4u);
        savedTmCurVal[i] = *(vu16*)(0x04000100u + i * 4u);
        *(vu16*)(0x04000102u + i * 4u) = savedTmCntH[i] & ~0x80u;
    }

    // 3. Pause display capture & HBlank IRQ
    u8 prevCaptureEnabled = emu_captureEnabled;
    emu_captureEnabled = 0;
    u16 savedDispStat = DS_REG_DISPSTAT;
    DS_REG_DISPSTAT = savedDispStat & ~(1u << 4);

    // 4. Pause DSP and ARM7 audio & framerate adjustment cleanly
    if (gGbaSoundUseDsp)
    {
        gbas_dspSetPaused(true);
    }
    sysipc_setMenuPaused(true);

    // 5. Query hardware backlight level
    u32 bklResp = sysipc_getBacklightLevel();
    sBacklightFiveLevel = ((bklResp >> 8) & 1u) != 0;
    sBacklightLevel = static_cast<u8>(bklResp & 0xFFu);

    // 6. Snapshot display settings to detect live changes on exit
    const DisplaySettings origDisp = gAppSettingsService.GetAppSettings().displaySettings;
    QuickMenuRenderTarget target = origDisp.enableCenterAndMask
        ? QuickMenuRenderTarget::MainEngine
        : QuickMenuRenderTarget::SubEngine;

    waitForVBlankPoll();
    sRenderer.BeginMenu(target);

    // Turn ON secondary screen backlight so Quick Menu is visible
    if (origDisp.gbaScreen == GbaScreen::Top)
        sysipc_setBottomBacklight(true);
    else
        sysipc_setTopBacklight(true);

    sConfirm = CONFIRM_NONE;
    sToastTimer = 0;
    sToastMsg[0] = '\0';

    renderMenu();

    // Wait for initial trigger keys / touch release (prevents accidental first-frame input)
    for (u32 wait = 0; wait < 90; ++wait)
    {
        waitForVBlankPoll();
        dc_invalidateLine(&gSystemShared.arm7ToArm9);
        u16 held = static_cast<u16>(~DS_REG_KEYINPUT & 0x03FFu);
        bool penDown = (gSystemShared.arm7ToArm9.arm7KeyXy & (1u << 6)) == 0;
        if ((held & (DS_KEY_HOTKEY_MENU | DS_KEY_A | DS_KEY_B)) == 0 && !penDown)
            break;
    }

    u16 prevKeys = static_cast<u16>(~DS_REG_KEYINPUT & 0x03FFu);
    u16 repeatMask = 0;
    u8 repeatTimer = 0;
    u8 refreshTick = 0;
    u32 exitAction = 0; // 1 = resume, 2 = soft reset, 3 = exit to launcher

    while (exitAction == 0)
    {
        waitForVBlankPoll();

        // Allow lid-close hardware sleep even while Quick Menu is open
        dc_invalidateLine(&gSystemShared.arm7ToArm9);
        if (gSystemShared.arm7ToArm9.arm7Cmd == SLEEP_CMD_ENTER_LID)
        {
            sysipc_handleArm7IrqSleep();
            prevKeys = static_cast<u16>(~DS_REG_KEYINPUT & 0x03FFu);
            renderMenu();
            continue;
        }

        u16 curKeys = static_cast<u16>(~DS_REG_KEYINPUT & 0x03FFu);
        u16 pressed = static_cast<u16>(curKeys & ~prevKeys);
        prevKeys = curKeys;

        // Key repeat for D-Pad
        u16 dpad = curKeys & (DS_KEY_UP | DS_KEY_DOWN | DS_KEY_LEFT | DS_KEY_RIGHT);
        if (dpad != 0 && dpad == repeatMask)
        {
            if (repeatTimer > 0)
            {
                --repeatTimer;
            }
            else
            {
                pressed |= dpad;
                repeatTimer = 4;
            }
        }
        else
        {
            repeatMask = dpad;
            repeatTimer = 18;
        }

        bool dirty = false;
        if (sToastTimer > 0)
        {
            if (--sToastTimer == 0)
            {
                sToastMsg[0] = '\0';
                dirty = true;
            }
        }

        if (++refreshTick >= 30)
        {
            refreshTick = 0;
            dirty = true;
        }

        if (pressed & DS_KEY_L)
        {
            sTab = (sTab == 0) ? (TAB_COUNT - 1) : static_cast<u8>(sTab - 1);
            sConfirm = CONFIRM_NONE;
            dirty = true;
        }
        else if (pressed & DS_KEY_R)
        {
            sTab = static_cast<u8>((sTab + 1) % TAB_COUNT);
            sConfirm = CONFIRM_NONE;
            dirty = true;
        }
        else if (pressed & DS_KEY_B)
        {
            if (sConfirm != CONFIRM_NONE)
            {
                sConfirm = CONFIRM_NONE;
                sToastMsg[0] = '\0';
                sToastTimer = 0;
                dirty = true;
            }
            else
            {
                exitAction = 1;
            }
        }
        else if (pressed & DS_KEY_START)
        {
            exitAction = 1;
        }
        else
        {
            u8 itemCount = getItemCountForTab(sTab);
            if (itemCount > 0)
            {
                if (pressed & DS_KEY_UP)
                {
                    sCursor[sTab] = (sCursor[sTab] == 0) ? static_cast<u8>(itemCount - 1) : static_cast<u8>(sCursor[sTab] - 1);
                    sConfirm = CONFIRM_NONE;
                    dirty = true;
                }
                else if (pressed & DS_KEY_DOWN)
                {
                    sCursor[sTab] = static_cast<u8>((sCursor[sTab] + 1) % itemCount);
                    sConfirm = CONFIRM_NONE;
                    dirty = true;
                }
                else if (pressed & DS_KEY_LEFT)
                {
                    sConfirm = CONFIRM_NONE;
                    exitAction = handleItemEdit(-1, false, origDisp.enableCenterAndMask);
                    dirty = true;
                }
                else if (pressed & DS_KEY_RIGHT)
                {
                    sConfirm = CONFIRM_NONE;
                    exitAction = handleItemEdit(+1, false, origDisp.enableCenterAndMask);
                    dirty = true;
                }
                else if (pressed & DS_KEY_A)
                {
                    exitAction = handleItemEdit(0, true, origDisp.enableCenterAndMask);
                    dirty = true;
                }
            }
        }

        if (dirty && exitAction == 0)
        {
            renderMenu();
        }
    }

    // Handle Exit to Launcher (never returns)
    if (exitAction == 3)
    {
        sRenderer.Clear(QM_PAL_NORMAL);
        sRenderer.DrawText(4, 11, "Returning to Launcher...", QM_PAL_CYAN);
        if (!Environment::IsIsNitroEmulator() && gSaveFile.obj.fs != nullptr)
        {
            f_sync(&gSaveFile);
        }
        sysipc_exitToLauncher();
    }

    // Wait for A/B/Start release so closing menu doesn't inject presses into GBA game
    for (u32 wait = 0; wait < 60; ++wait)
    {
        waitForVBlankPoll();
        u16 held = static_cast<u16>(~DS_REG_KEYINPUT & 0x03FFu);
        if ((held & (DS_KEY_A | DS_KEY_B | DS_KEY_START)) == 0)
            break;
    }

    // Handle Soft Reset GBA
    if (exitAction == 2)
    {
        sRenderer.EndMenu(false);
        sLiveHudActive = false;
        return QM_ACTION_SOFT_RESET;
    }

    // Handle Resume Game: apply any live display changes cleanly
    const DisplaySettings& curDisp = gAppSettingsService.GetAppSettings().displaySettings;
    bool colorChanged = (curDisp.gbaColorCorrection != origDisp.gbaColorCorrection) ||
                        (curDisp.gbaDisplayGamma != origDisp.gbaDisplayGamma);
    bool layoutChanged = (curDisp.gbaScreen != origDisp.gbaScreen) ||
                         (curDisp.enableCenterAndMask != origDisp.enableCenterAndMask) ||
                         (curDisp.borderImage != origDisp.borderImage);
    bool brightChanged = (curDisp.gbaScreenBrightness != origDisp.gbaScreenBrightness);
    bool hudChanged = (curDisp.enableLiveHud != origDisp.enableLiveHud);

    if (colorChanged)
    {
        gGbaDisplayConfigurationService.ApplyColorCorrection(curDisp);
    }

    waitForVBlankPoll();
    sRenderer.EndMenu(colorChanged);

    if (layoutChanged)
    {
        if (curDisp.enableCenterAndMask)
        {
            sLiveHudActive = false;
            clearSubOamAndCaptureVram();
            gGbaDisplayConfigurationService.ApplyDisplaySettings(curDisp);
            gGbaBorderService.SetupBorder(curDisp.borderImage, gRomHeader.gameCode);
            emu_captureEnabled = 1;
        }
        else
        {
            emu_captureEnabled = 0;
            REG_DISPCAPCNT = 0;
            REG_DISPCNT_SUB = 0x10000;
            gGbaDisplayConfigurationService.ApplyDisplaySettings(curDisp);
            configureLiveHudForCurrentSettings();
        }
    }
    else
    {
        if (brightChanged)
        {
            gGbaDisplayConfigurationService.ApplyBrightness(curDisp);
        }

        if (!curDisp.enableCenterAndMask && (hudChanged || curDisp.enableLiveHud))
        {
            configureLiveHudForCurrentSettings();
        }
        else
        {
            if (curDisp.gbaScreen == GbaScreen::Top)
                sysipc_setBottomBacklight(false);
            else
                sysipc_setTopBacklight(false);
            emu_captureEnabled = prevCaptureEnabled;
        }
    }

    // Restore HBlank IRQ & clear stale interrupt flags from menu time
    DS_REG_DISPSTAT = savedDispStat;
    DS_REG_IF = ~0u;

    // Restore GBA hardware timers TM3..TM0 with exact saved live counters and GBA reload values
    for (int i = 3; i >= 0; --i)
    {
        u32 idx = static_cast<u32>(i);
        u16 gbaReload = *(const u16*)&emu_ioRegisters[GBA_REG_OFFS_TM0CNT_L + idx * 4u];
        u16 dsReload = (savedTmCntH[idx] & 4u) ? gbaReload : static_cast<u16>(gbaReload << 1);
        if (savedTmCntH[idx] & 0x80u)
        {
            *(vu16*)(0x04000100u + idx * 4u) = savedTmCurVal[idx];
            *(vu16*)(0x04000102u + idx * 4u) = savedTmCntH[idx];
            *(vu16*)(0x04000100u + idx * 4u) = dsReload;
        }
        else
        {
            *(vu16*)(0x04000100u + idx * 4u) = dsReload;
            *(vu16*)(0x04000102u + idx * 4u) = savedTmCntH[idx];
        }
    }

    // Resume ARM7 audio / framerate adjustment and Teak DSP audio
    sysipc_setMenuPaused(false);
    if (gGbaSoundUseDsp)
    {
        gbas_dspSetPaused(false);
    }
    return QM_ACTION_RESUME;
}

extern "C" void qm_init(void)
{
    sInQuickMenu = false;
    sTouchReleased = false;
    sHotkeyReleased = false;
    sTouchUpFrames = 0;
    sTouchHeldFrames = 0;
    sHotkeyHeldFrames = 0;
    sLiveHudActive = false;
    sLiveHudFrameCounter = LIVE_HUD_REFRESH_FRAMES;

    const auto& disp = gAppSettingsService.GetAppSettings().displaySettings;
    emu_captureEnabled = disp.enableCenterAndMask ? 1 : 0;

    if (!disp.enableCenterAndMask && disp.enableLiveHud)
    {
        configureLiveHudForCurrentSettings();
    }
}

extern "C" void qm_vblankPoll(void)
{
    if (sInQuickMenu)
        return;

    bool wantMenu = false;

    // Physical hotkey: L + R + Start (requires clean release before triggering)
    if ((DS_REG_KEYINPUT & DS_KEY_HOTKEY_MENU) == 0)
    {
        if (sHotkeyReleased)
        {
            if (sHotkeyHeldFrames < 2)
                ++sHotkeyHeldFrames;
            if (sHotkeyHeldFrames >= 2)
                wantMenu = true;
        }
    }
    else
    {
        sHotkeyReleased = true;
        sHotkeyHeldFrames = 0;
    }

    // Touch screen trigger (requires clean pen-up edge first + debounced press)
    if (!wantMenu && gAppSettingsService.GetAppSettings().inputSettings.touchOpensMenu)
    {
        bool penDown = (emu_arm7KeyXy & (1u << 6)) == 0;
        if (!penDown)
        {
            sTouchHeldFrames = 0;
            if (sTouchUpFrames < 2)
                ++sTouchUpFrames;
            if (sTouchUpFrames >= 2)
                sTouchReleased = true;
        }
        else if (sTouchReleased)
        {
            sTouchUpFrames = 0;
            if (sTouchHeldFrames < TOUCH_DEBOUNCE_FRAMES)
                ++sTouchHeldFrames;
            if (sTouchHeldFrames >= TOUCH_DEBOUNCE_FRAMES)
                wantMenu = true;
        }
    }
    else
    {
        sTouchReleased = false;
        sTouchUpFrames = 0;
        sTouchHeldFrames = 0;
    }

    if (wantMenu)
    {
        // Defer entry by 1 frame if FatFs / SdCache / DMA3 nested IRQ is active
        if (vm_nestedIrqLevel != 0)
            return;

        sTouchReleased = false;
        sHotkeyReleased = false;
        sTouchUpFrames = 0;
        sTouchHeldFrames = 0;
        sHotkeyHeldFrames = 0;
        sInQuickMenu = true;
        u32 action = qm_callOnMenuStack(runQuickMenuOnMenuStack);
        sInQuickMenu = false;

        if (action == QM_ACTION_SOFT_RESET)
        {
            qm_trampolineSoftReset();
        }
        return;
    }

    // Optional 2 Hz Live Diagnostic HUD refresh on Sub Screen (Center & Mask OFF only)
    if (sLiveHudActive && vm_nestedIrqLevel == 0)
    {
        if (sLiveHudFrameCounter == 0)
        {
            sLiveHudFrameCounter = LIVE_HUD_REFRESH_FRAMES;
            qm_callOnMenuStack(liveHudRefreshOnMenuStack);
        }
        else
        {
            --sLiveHudFrameCounter;
        }
    }
}
