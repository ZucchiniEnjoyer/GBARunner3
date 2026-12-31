#include "common.h"
#include <libtwl/mem/memSwap.h>
#include <algorithm>
#include <memory>
#include "ArduinoJson.h"
#include "../AppSettings.h"
#include "JsonAppSettingsSerializer.h"

#pragma GCC optimize("Os")

#define KEY_DISPLAY_SETTINGS                        "displaySettings"
#define KEY_DISPLAY_SETTINGS_GBA_SCREEN             "gbaScreen"
#define KEY_DISPLAY_SETTINGS_GBA_COLOR_CORRECTION   "gbaColorCorrection"
#define KEY_DISPLAY_SETTINGS_GBA_DISPLAY_GAMMA      "gbaDisplayGamma"
#define KEY_DISPLAY_SETTINGS_GBA_SCREEN_BRIGHTNESS  "gbaScreenBrightness"
#define KEY_DISPLAY_SETTINGS_ENABLE_CENTER_AND_MASK "enableCenterAndMask"
#define KEY_DISPLAY_SETTINGS_CENTER_OFFSET_X        "centerOffsetX"
#define KEY_DISPLAY_SETTINGS_CENTER_OFFSET_Y        "centerOffsetY"
#define KEY_DISPLAY_SETTINGS_MASK_WIDTH             "maskWidth"
#define KEY_DISPLAY_SETTINGS_MASK_HEIGHT            "maskHeight"
#define KEY_DISPLAY_SETTINGS_BORDER_IMAGE           "borderImage"
#define KEY_DISPLAY_SETTINGS_ENABLE_LIVE_HUD        "enableLiveHud"

#define KEY_RUN_SETTINGS                                    "runSettings"
#define KEY_RUN_SETTINGS_ENABLE_JIT                         "enableJit"
#define KEY_RUN_SETTINGS_JIT_PATCH_ADDRESSES                "jitPatchAddresses"
#define KEY_RUN_SETTINGS_ENABLE_ROM_ICACHE                  "enableRomICache"
#define KEY_RUN_SETTINGS_ENABLE_WRAM_ICACHE                 "enableWramICache"
#define KEY_RUN_SETTINGS_ENABLE_IWRAM_DCACHE                "enableIWramDCache"
#define KEY_RUN_SETTINGS_ENABLE_EWRAM_DCACHE                "enableEWramDCache"
#define KEY_RUN_SETTINGS_ARM9_CLOCK_SPEED                   "forceDSModeArm9Clock"
#define KEY_RUN_SETTINGS_SELF_MODIFYING_PATCH_ADDRESSES     "selfModifyingPatchAddresses"
#define KEY_RUN_SETTINGS_SKIP_BIOS_INTRO                    "skipBiosIntro"
#define KEY_RUN_SETTINGS_USE_DSI_EXTENDED_RAM_CACHE         "useDsiExtendedRamCache"
#define KEY_RUN_SETTINGS_PRELOAD_ROM_TO_DSI_RAM             "preloadRomToDsiRam"
#define KEY_RUN_SETTINGS_USE_DSI_DSP_AUDIO                  "useDsiDspAudio"

#define KEY_GAME_SETTINGS                           "gameSettings"
#define KEY_GAME_SETTINGS_SAVE_TYPE                 "saveType"
#define KEY_GAME_SETTINGS_RTC                       "rtc"

#define KEY_INPUT_SETTINGS                          "inputSettings"
#define KEY_INPUT_SETTINGS_PRESET                   "preset"
#define KEY_INPUT_SETTINGS_TURBO_SPEED              "turboSpeed"
#define KEY_INPUT_SETTINGS_TOUCH_OPENS_MENU         "touchOpensMenu"
#define KEY_INPUT_SETTINGS_BTN_A                    "a"
#define KEY_INPUT_SETTINGS_BTN_B                    "b"
#define KEY_INPUT_SETTINGS_BTN_SELECT               "select"
#define KEY_INPUT_SETTINGS_BTN_START                "start"
#define KEY_INPUT_SETTINGS_BTN_RIGHT                "right"
#define KEY_INPUT_SETTINGS_BTN_LEFT                 "left"
#define KEY_INPUT_SETTINGS_BTN_UP                   "up"
#define KEY_INPUT_SETTINGS_BTN_DOWN                 "down"
#define KEY_INPUT_SETTINGS_BTN_R                    "r"
#define KEY_INPUT_SETTINGS_BTN_L                    "l"
#define KEY_INPUT_SETTINGS_BTN_X                    "x"
#define KEY_INPUT_SETTINGS_BTN_Y                    "y"

#define ENUM_STRING_GBA_SCREEN_TOP                  "top"
#define ENUM_STRING_GBA_SCREEN_BOTTOM               "bottom"

#define ENUM_STRING_GBA_COLOR_CORRECTION_NONE       "none"
#define ENUM_STRING_GBA_COLOR_CORRECTION_AGB_001    "agb001"
#define ENUM_STRING_GBA_COLOR_CORRECTION_AGS_101    "ags101"
#define ENUM_STRING_GBA_COLOR_CORRECTION_OXY_001    "oxy001"
#define ENUM_STRING_GBA_COLOR_CORRECTION_NTR_001    "ntr001"
#define ENUM_STRING_GBA_COLOR_CORRECTION_USG_001    "usg001"
#define ENUM_STRING_GBA_COLOR_CORRECTION_PSP_01G    "psp01g"
#define ENUM_STRING_GBA_COLOR_CORRECTION_NSO_IPS    "nswIps"
#define ENUM_STRING_GBA_COLOR_CORRECTION_NSO_OLED   "nswOle"
#define ENUM_STRING_GBA_COLOR_CORRECTION_VBA        "vbaEmu"
#define ENUM_STRING_GBA_COLOR_CORRECTION_NOCASH     "noCash"
#define ENUM_STRING_GBA_COLOR_CORRECTION_MGBA       "mGba01"

#define ENUM_STRING_GBA_BORDER_IMAGE_NONE           "none"
#define ENUM_STRING_GBA_BORDER_IMAGE_DEFAULT        "default"
#define ENUM_STRING_GBA_BORDER_IMAGE_GAME           "game"

#define ENUM_STRING_GBA_SAVE_TYPE_AUTO              "auto"
#define ENUM_STRING_GBA_SAVE_TYPE_NONE              "none"

#define ENUM_STRING_GBA_RTC_AUTO                    "auto"
#define ENUM_STRING_GBA_RTC_ENABLED                 "enabled"
#define ENUM_STRING_GBA_RTC_DISABLED                "disabled"

static bool tryParseGbaScreen(const char* gbaScreenString, GbaScreen& gbaScreen)
{
    if (!gbaScreenString)
        return false;

    if (!strcasecmp(gbaScreenString, ENUM_STRING_GBA_SCREEN_TOP))
        gbaScreen = GbaScreen::Top;
    else if (!strcasecmp(gbaScreenString, ENUM_STRING_GBA_SCREEN_BOTTOM))
        gbaScreen = GbaScreen::Bottom;
    else
        return false;

    return true;
}

static bool tryParseGbaColorCorrection(const char* gbaColorCorrectionString, GbaColorCorrection& gbaColorCorrection)
{
    if (!gbaColorCorrectionString)
        return false;

    if (!strcasecmp(gbaColorCorrectionString, ENUM_STRING_GBA_COLOR_CORRECTION_NONE))
        gbaColorCorrection = GbaColorCorrection::None;
    else if (!strcasecmp(gbaColorCorrectionString, ENUM_STRING_GBA_COLOR_CORRECTION_AGB_001))
        gbaColorCorrection = GbaColorCorrection::Agb001;
    else if (!strcasecmp(gbaColorCorrectionString, ENUM_STRING_GBA_COLOR_CORRECTION_AGS_101))
        gbaColorCorrection = GbaColorCorrection::Ags101;
    else if (!strcasecmp(gbaColorCorrectionString, ENUM_STRING_GBA_COLOR_CORRECTION_OXY_001))
        gbaColorCorrection = GbaColorCorrection::Oxy001;
    else if (!strcasecmp(gbaColorCorrectionString, ENUM_STRING_GBA_COLOR_CORRECTION_NTR_001))
        gbaColorCorrection = GbaColorCorrection::Ntr001;
    else if (!strcasecmp(gbaColorCorrectionString, ENUM_STRING_GBA_COLOR_CORRECTION_USG_001))
        gbaColorCorrection = GbaColorCorrection::Usg001;
    else if (!strcasecmp(gbaColorCorrectionString, ENUM_STRING_GBA_COLOR_CORRECTION_PSP_01G))
        gbaColorCorrection = GbaColorCorrection::Psp01g;
    else if (!strcasecmp(gbaColorCorrectionString, ENUM_STRING_GBA_COLOR_CORRECTION_NSO_IPS))
        gbaColorCorrection = GbaColorCorrection::NswIps;
    else if (!strcasecmp(gbaColorCorrectionString, ENUM_STRING_GBA_COLOR_CORRECTION_NSO_OLED))
        gbaColorCorrection = GbaColorCorrection::NswOle;
    else if (!strcasecmp(gbaColorCorrectionString, ENUM_STRING_GBA_COLOR_CORRECTION_VBA))
        gbaColorCorrection = GbaColorCorrection::VbaEmu;
    else if (!strcasecmp(gbaColorCorrectionString, ENUM_STRING_GBA_COLOR_CORRECTION_NOCASH))
        gbaColorCorrection = GbaColorCorrection::NoCash;
    else if (!strcasecmp(gbaColorCorrectionString, ENUM_STRING_GBA_COLOR_CORRECTION_MGBA))
        gbaColorCorrection = GbaColorCorrection::mGba01;
    else
        return false;

    return true;
}

static bool tryParseGbaBorderImage(const char* gbaBorderImageString, GbaBorderImage& gbaBorderImage)
{
    if (!gbaBorderImageString)
        return false;

    if (!strcasecmp(gbaBorderImageString, ENUM_STRING_GBA_BORDER_IMAGE_NONE))
        gbaBorderImage = GbaBorderImage::None;
    else if (!strcasecmp(gbaBorderImageString, ENUM_STRING_GBA_BORDER_IMAGE_DEFAULT))
        gbaBorderImage = GbaBorderImage::Default;
    else if (!strcasecmp(gbaBorderImageString, ENUM_STRING_GBA_BORDER_IMAGE_GAME))
        gbaBorderImage = GbaBorderImage::Game;
    else
        return false;

    return true;
}

static bool tryParseGbaSaveType(const char* gbaSaveTypeString, GbaSaveType& gbaSaveType)
{
    if (!gbaSaveTypeString)
        return false;

    if (!strcasecmp(gbaSaveTypeString, ENUM_STRING_GBA_SAVE_TYPE_AUTO))
        gbaSaveType = GbaSaveType::Auto;
    else if (!strcasecmp(gbaSaveTypeString, ENUM_STRING_GBA_SAVE_TYPE_NONE))
        gbaSaveType = GbaSaveType::None;
    else
        return false;

    return true;
}

static bool tryParseGbaRtcSetting(const char* rtcString, GbaRtcSetting& rtcSetting)
{
    if (!rtcString)
        return false;

    if (!strcasecmp(rtcString, ENUM_STRING_GBA_RTC_AUTO))
        rtcSetting = GbaRtcSetting::Auto;
    else if (!strcasecmp(rtcString, ENUM_STRING_GBA_RTC_ENABLED))
        rtcSetting = GbaRtcSetting::Enabled;
    else if (!strcasecmp(rtcString, ENUM_STRING_GBA_RTC_DISABLED))
        rtcSetting = GbaRtcSetting::Disabled;
    else
        return false;

    return true;
}

static void readBoolSetting(const JsonVariantConst& jsonValue, bool16& setting)
{
    setting = jsonValue | static_cast<bool>(setting);
}

static void readDisplaySettings(const JsonObjectConst& json, DisplaySettings& displaySettings)
{
    if (json.isNull())
        return;

    tryParseGbaScreen(json[KEY_DISPLAY_SETTINGS_GBA_SCREEN], displaySettings.gbaScreen);
    tryParseGbaColorCorrection(json[KEY_DISPLAY_SETTINGS_GBA_COLOR_CORRECTION], displaySettings.gbaColorCorrection);
    if (json[KEY_DISPLAY_SETTINGS_GBA_DISPLAY_GAMMA].is<int>())
    {
        displaySettings.gbaDisplayGamma = std::clamp(json[KEY_DISPLAY_SETTINGS_GBA_DISPLAY_GAMMA].as<int>(),
            DISPLAY_SETTINGS_GBA_DISPLAY_GAMMA_MIN, DISPLAY_SETTINGS_GBA_DISPLAY_GAMMA_MAX);
    }
    if (json[KEY_DISPLAY_SETTINGS_GBA_SCREEN_BRIGHTNESS].is<int>())
    {
        displaySettings.gbaScreenBrightness = std::clamp(json[KEY_DISPLAY_SETTINGS_GBA_SCREEN_BRIGHTNESS].as<int>(),
            DISPLAY_SETTINGS_GBA_SCREEN_BRIGHTNESS_MIN, DISPLAY_SETTINGS_GBA_SCREEN_BRIGHTNESS_MAX);
    }

    readBoolSetting(json[KEY_DISPLAY_SETTINGS_ENABLE_CENTER_AND_MASK], displaySettings.enableCenterAndMask);
    displaySettings.centerOffsetX
        = json[KEY_DISPLAY_SETTINGS_CENTER_OFFSET_X] | displaySettings.centerOffsetX;
    displaySettings.centerOffsetY
        = json[KEY_DISPLAY_SETTINGS_CENTER_OFFSET_Y] | displaySettings.centerOffsetY;
    displaySettings.maskWidth
        = json[KEY_DISPLAY_SETTINGS_MASK_WIDTH] | displaySettings.maskWidth;
    displaySettings.maskHeight
        = json[KEY_DISPLAY_SETTINGS_MASK_HEIGHT] | displaySettings.maskHeight;
    tryParseGbaBorderImage(json[KEY_DISPLAY_SETTINGS_BORDER_IMAGE], displaySettings.borderImage);
    readBoolSetting(json[KEY_DISPLAY_SETTINGS_ENABLE_LIVE_HUD], displaySettings.enableLiveHud);
}

static u32 parseHexString(const char* hexString)
{
    if (hexString == nullptr || hexString[0] == 0)
    {
        return 0;
    }

    if (hexString[0] == '0' && hexString[1] == 'x')
    {
        hexString += 2;
    }

    u32 value = 0;
    char c;
    while ((c = *hexString++) != 0)
    {
        // https://stackoverflow.com/a/57112610
        c = ((c & 0xF) + (c >> 6)) | ((c >> 3) & 8);
        value = (value << 4) | (c & 0xF);
    }

    return value;
}

static bool tryParseJitPatchAddresses(const JsonArrayConst& jitPatchAddresses, RunSettings& runSettings)
{
    if (jitPatchAddresses.isNull())
        return false;

    runSettings.jitPatchAddresses = std::make_unique<u32[]>(jitPatchAddresses.size());
    int i = 0;
    for (const char* addressString : jitPatchAddresses)
    {
        runSettings.jitPatchAddresses[i++] = parseHexString(addressString);
    }

    runSettings.jitPatchAddressCount = i;
    return true;
}

static bool tryParseSelfModifyingPatchAddresses(const JsonArrayConst& selfModifyingPatchAddresses, RunSettings& runSettings)
{
    if (selfModifyingPatchAddresses.isNull())
        return false;

    runSettings.selfModifyingPatchAddresses = std::make_unique<u32[]>(selfModifyingPatchAddresses.size());
    int i = 0;
    for (const char* addressString : selfModifyingPatchAddresses)
    {
        runSettings.selfModifyingPatchAddresses[i++] = parseHexString(addressString);
    }

    runSettings.selfModifyingPatchAddressCount = i;
    return true;
}

static void readRunSettings(const JsonObjectConst& json, RunSettings& runSettings)
{
    if (json.isNull())
        return;
    tryParseJitPatchAddresses(json[KEY_RUN_SETTINGS_JIT_PATCH_ADDRESSES], runSettings);
    readBoolSetting(json[KEY_RUN_SETTINGS_ENABLE_JIT], runSettings.enableJit);
    readBoolSetting(json[KEY_RUN_SETTINGS_ENABLE_ROM_ICACHE], runSettings.enableRomInstructionCache);
    readBoolSetting(json[KEY_RUN_SETTINGS_ENABLE_WRAM_ICACHE], runSettings.enableWramInstructionCache);
    readBoolSetting(json[KEY_RUN_SETTINGS_ENABLE_IWRAM_DCACHE], runSettings.enableIWramDataCache);
    readBoolSetting(json[KEY_RUN_SETTINGS_ENABLE_EWRAM_DCACHE], runSettings.enableEWramDataCache);
    readBoolSetting(json[KEY_RUN_SETTINGS_ARM9_CLOCK_SPEED], runSettings.forceDSModeArm9ClockSpeed);
    tryParseSelfModifyingPatchAddresses(json[KEY_RUN_SETTINGS_SELF_MODIFYING_PATCH_ADDRESSES], runSettings);
    readBoolSetting(json[KEY_RUN_SETTINGS_SKIP_BIOS_INTRO], runSettings.skipBiosIntro);
    readBoolSetting(json[KEY_RUN_SETTINGS_USE_DSI_EXTENDED_RAM_CACHE], runSettings.useDsiExtendedRamCache);
    readBoolSetting(json[KEY_RUN_SETTINGS_PRELOAD_ROM_TO_DSI_RAM], runSettings.preloadRomToDsiRam);
    readBoolSetting(json[KEY_RUN_SETTINGS_USE_DSI_DSP_AUDIO], runSettings.useDsiDspAudio);
}

static void readGameSettings(const JsonObjectConst& json, GameSettings& gameSettings)
{
    if (json.isNull())
        return;

    tryParseGbaSaveType(json[KEY_GAME_SETTINGS_SAVE_TYPE], gameSettings.saveType);
    tryParseGbaRtcSetting(json[KEY_GAME_SETTINGS_RTC], gameSettings.rtc);
}

static bool tryParseGbaButtonAction(const char* actionString, GbaButtonAction& action)
{
    if (!actionString)
        return false;

    if (!strcasecmp(actionString, "none"))
        action = GbaButtonAction::None;
    else if (!strcasecmp(actionString, "a"))
        action = GbaButtonAction::A;
    else if (!strcasecmp(actionString, "b"))
        action = GbaButtonAction::B;
    else if (!strcasecmp(actionString, "select"))
        action = GbaButtonAction::Select;
    else if (!strcasecmp(actionString, "start"))
        action = GbaButtonAction::Start;
    else if (!strcasecmp(actionString, "right"))
        action = GbaButtonAction::Right;
    else if (!strcasecmp(actionString, "left"))
        action = GbaButtonAction::Left;
    else if (!strcasecmp(actionString, "up"))
        action = GbaButtonAction::Up;
    else if (!strcasecmp(actionString, "down"))
        action = GbaButtonAction::Down;
    else if (!strcasecmp(actionString, "r"))
        action = GbaButtonAction::R;
    else if (!strcasecmp(actionString, "l"))
        action = GbaButtonAction::L;
    else if (!strcasecmp(actionString, "turboA"))
        action = GbaButtonAction::TurboA;
    else if (!strcasecmp(actionString, "turboB"))
        action = GbaButtonAction::TurboB;
    else if (!strcasecmp(actionString, "turboSelect"))
        action = GbaButtonAction::TurboSelect;
    else if (!strcasecmp(actionString, "turboStart"))
        action = GbaButtonAction::TurboStart;
    else if (!strcasecmp(actionString, "turboRight"))
        action = GbaButtonAction::TurboRight;
    else if (!strcasecmp(actionString, "turboLeft"))
        action = GbaButtonAction::TurboLeft;
    else if (!strcasecmp(actionString, "turboUp"))
        action = GbaButtonAction::TurboUp;
    else if (!strcasecmp(actionString, "turboDown"))
        action = GbaButtonAction::TurboDown;
    else if (!strcasecmp(actionString, "turboR"))
        action = GbaButtonAction::TurboR;
    else if (!strcasecmp(actionString, "turboL"))
        action = GbaButtonAction::TurboL;
    else
        return false;

    return true;
}

static void resetInputButtonMap(InputSettings& inputSettings)
{
    InputSettings defaults;
    for (u32 i = 0; i < DS_BTN_COUNT; ++i)
    {
        inputSettings.buttonMap[i] = defaults.buttonMap[i];
    }
}

static void applyInputPreset(const char* presetString, InputSettings& inputSettings)
{
    if (!presetString)
        return;

    if (!strcasecmp(presetString, "default"))
    {
        resetInputButtonMap(inputSettings);
    }
    else if (!strcasecmp(presetString, "snes"))
    {
        resetInputButtonMap(inputSettings);
        inputSettings.buttonMap[DS_BTN_B] = GbaButtonAction::A;
        inputSettings.buttonMap[DS_BTN_Y] = GbaButtonAction::B;
        inputSettings.buttonMap[DS_BTN_A] = GbaButtonAction::A;
        inputSettings.buttonMap[DS_BTN_X] = GbaButtonAction::B;
    }
    else if (!strcasecmp(presetString, "xyShoulder"))
    {
        resetInputButtonMap(inputSettings);
        inputSettings.buttonMap[DS_BTN_X] = GbaButtonAction::L;
        inputSettings.buttonMap[DS_BTN_Y] = GbaButtonAction::R;
    }
    else if (!strcasecmp(presetString, "xyTurbo"))
    {
        resetInputButtonMap(inputSettings);
        inputSettings.buttonMap[DS_BTN_X] = GbaButtonAction::TurboA;
        inputSettings.buttonMap[DS_BTN_Y] = GbaButtonAction::TurboB;
    }
}

static void readInputSettings(const JsonObjectConst& json, InputSettings& inputSettings)
{
    if (json.isNull())
        return;

    applyInputPreset(json[KEY_INPUT_SETTINGS_PRESET], inputSettings);

    tryParseGbaButtonAction(json[KEY_INPUT_SETTINGS_BTN_A], inputSettings.buttonMap[DS_BTN_A]);
    tryParseGbaButtonAction(json[KEY_INPUT_SETTINGS_BTN_B], inputSettings.buttonMap[DS_BTN_B]);
    tryParseGbaButtonAction(json[KEY_INPUT_SETTINGS_BTN_SELECT], inputSettings.buttonMap[DS_BTN_SELECT]);
    tryParseGbaButtonAction(json[KEY_INPUT_SETTINGS_BTN_START], inputSettings.buttonMap[DS_BTN_START]);
    tryParseGbaButtonAction(json[KEY_INPUT_SETTINGS_BTN_RIGHT], inputSettings.buttonMap[DS_BTN_RIGHT]);
    tryParseGbaButtonAction(json[KEY_INPUT_SETTINGS_BTN_LEFT], inputSettings.buttonMap[DS_BTN_LEFT]);
    tryParseGbaButtonAction(json[KEY_INPUT_SETTINGS_BTN_UP], inputSettings.buttonMap[DS_BTN_UP]);
    tryParseGbaButtonAction(json[KEY_INPUT_SETTINGS_BTN_DOWN], inputSettings.buttonMap[DS_BTN_DOWN]);
    tryParseGbaButtonAction(json[KEY_INPUT_SETTINGS_BTN_R], inputSettings.buttonMap[DS_BTN_R]);
    tryParseGbaButtonAction(json[KEY_INPUT_SETTINGS_BTN_L], inputSettings.buttonMap[DS_BTN_L]);
    tryParseGbaButtonAction(json[KEY_INPUT_SETTINGS_BTN_X], inputSettings.buttonMap[DS_BTN_X]);
    tryParseGbaButtonAction(json[KEY_INPUT_SETTINGS_BTN_Y], inputSettings.buttonMap[DS_BTN_Y]);

    if (json[KEY_INPUT_SETTINGS_TURBO_SPEED].is<int>())
    {
        inputSettings.turboSpeed = std::clamp(json[KEY_INPUT_SETTINGS_TURBO_SPEED].as<int>(),
            INPUT_SETTINGS_TURBO_SPEED_MIN, INPUT_SETTINGS_TURBO_SPEED_MAX);
    }

    readBoolSetting(json[KEY_INPUT_SETTINGS_TOUCH_OPENS_MENU], inputSettings.touchOpensMenu);
}

static const char* gbaScreenToString(GbaScreen screen)
{
    return screen == GbaScreen::Bottom ? ENUM_STRING_GBA_SCREEN_BOTTOM : ENUM_STRING_GBA_SCREEN_TOP;
}

static const char* gbaColorCorrectionToString(GbaColorCorrection cc)
{
    switch (cc)
    {
        case GbaColorCorrection::Agb001: return ENUM_STRING_GBA_COLOR_CORRECTION_AGB_001;
        case GbaColorCorrection::Ags101: return ENUM_STRING_GBA_COLOR_CORRECTION_AGS_101;
        case GbaColorCorrection::Oxy001: return ENUM_STRING_GBA_COLOR_CORRECTION_OXY_001;
        case GbaColorCorrection::Ntr001: return ENUM_STRING_GBA_COLOR_CORRECTION_NTR_001;
        case GbaColorCorrection::Usg001: return ENUM_STRING_GBA_COLOR_CORRECTION_USG_001;
        case GbaColorCorrection::Psp01g: return ENUM_STRING_GBA_COLOR_CORRECTION_PSP_01G;
        case GbaColorCorrection::NswIps: return ENUM_STRING_GBA_COLOR_CORRECTION_NSO_IPS;
        case GbaColorCorrection::NswOle: return ENUM_STRING_GBA_COLOR_CORRECTION_NSO_OLED;
        case GbaColorCorrection::VbaEmu: return ENUM_STRING_GBA_COLOR_CORRECTION_VBA;
        case GbaColorCorrection::NoCash: return ENUM_STRING_GBA_COLOR_CORRECTION_NOCASH;
        case GbaColorCorrection::mGba01: return ENUM_STRING_GBA_COLOR_CORRECTION_MGBA;
        case GbaColorCorrection::None:
        default:                         return ENUM_STRING_GBA_COLOR_CORRECTION_NONE;
    }
}

static const char* gbaBorderImageToString(GbaBorderImage border)
{
    switch (border)
    {
        case GbaBorderImage::Default: return ENUM_STRING_GBA_BORDER_IMAGE_DEFAULT;
        case GbaBorderImage::Game:    return ENUM_STRING_GBA_BORDER_IMAGE_GAME;
        case GbaBorderImage::None:
        default:                      return ENUM_STRING_GBA_BORDER_IMAGE_NONE;
    }
}

static const char* gbaButtonActionToString(GbaButtonAction action)
{
    switch (action)
    {
        case GbaButtonAction::A:           return "a";
        case GbaButtonAction::B:           return "b";
        case GbaButtonAction::Select:      return "select";
        case GbaButtonAction::Start:       return "start";
        case GbaButtonAction::Right:       return "right";
        case GbaButtonAction::Left:        return "left";
        case GbaButtonAction::Up:          return "up";
        case GbaButtonAction::Down:        return "down";
        case GbaButtonAction::R:           return "r";
        case GbaButtonAction::L:           return "l";
        case GbaButtonAction::TurboA:      return "turboA";
        case GbaButtonAction::TurboB:      return "turboB";
        case GbaButtonAction::TurboSelect: return "turboSelect";
        case GbaButtonAction::TurboStart:  return "turboStart";
        case GbaButtonAction::TurboRight:  return "turboRight";
        case GbaButtonAction::TurboLeft:   return "turboLeft";
        case GbaButtonAction::TurboUp:     return "turboUp";
        case GbaButtonAction::TurboDown:   return "turboDown";
        case GbaButtonAction::TurboR:      return "turboR";
        case GbaButtonAction::TurboL:      return "turboL";
        case GbaButtonAction::None:
        default:                           return "none";
    }
}

static void writeMenuEditableSettings(JsonDocument& json, const AppSettings& appSettings)
{
    const auto& disp = appSettings.displaySettings;
    JsonObject dispObj = json[KEY_DISPLAY_SETTINGS].is<JsonObject>()
        ? json[KEY_DISPLAY_SETTINGS].as<JsonObject>()
        : json.createNestedObject(KEY_DISPLAY_SETTINGS);

    dispObj[KEY_DISPLAY_SETTINGS_GBA_SCREEN] = gbaScreenToString(disp.gbaScreen);
    dispObj[KEY_DISPLAY_SETTINGS_GBA_COLOR_CORRECTION] = gbaColorCorrectionToString(disp.gbaColorCorrection);
    dispObj[KEY_DISPLAY_SETTINGS_GBA_DISPLAY_GAMMA] = static_cast<int>(disp.gbaDisplayGamma);
    dispObj[KEY_DISPLAY_SETTINGS_GBA_SCREEN_BRIGHTNESS] = static_cast<int>(disp.gbaScreenBrightness);
    dispObj[KEY_DISPLAY_SETTINGS_ENABLE_CENTER_AND_MASK] = static_cast<bool>(disp.enableCenterAndMask);
    dispObj[KEY_DISPLAY_SETTINGS_CENTER_OFFSET_X] = static_cast<int>(disp.centerOffsetX);
    dispObj[KEY_DISPLAY_SETTINGS_CENTER_OFFSET_Y] = static_cast<int>(disp.centerOffsetY);
    dispObj[KEY_DISPLAY_SETTINGS_MASK_WIDTH] = static_cast<int>(disp.maskWidth);
    dispObj[KEY_DISPLAY_SETTINGS_MASK_HEIGHT] = static_cast<int>(disp.maskHeight);
    dispObj[KEY_DISPLAY_SETTINGS_BORDER_IMAGE] = gbaBorderImageToString(disp.borderImage);
    dispObj[KEY_DISPLAY_SETTINGS_ENABLE_LIVE_HUD] = static_cast<bool>(disp.enableLiveHud);

    const auto& inp = appSettings.inputSettings;
    JsonObject inpObj = json[KEY_INPUT_SETTINGS].is<JsonObject>()
        ? json[KEY_INPUT_SETTINGS].as<JsonObject>()
        : json.createNestedObject(KEY_INPUT_SETTINGS);

    inpObj.remove(KEY_INPUT_SETTINGS_PRESET);
    inpObj[KEY_INPUT_SETTINGS_BTN_A] = gbaButtonActionToString(inp.buttonMap[DS_BTN_A]);
    inpObj[KEY_INPUT_SETTINGS_BTN_B] = gbaButtonActionToString(inp.buttonMap[DS_BTN_B]);
    inpObj[KEY_INPUT_SETTINGS_BTN_SELECT] = gbaButtonActionToString(inp.buttonMap[DS_BTN_SELECT]);
    inpObj[KEY_INPUT_SETTINGS_BTN_START] = gbaButtonActionToString(inp.buttonMap[DS_BTN_START]);
    inpObj[KEY_INPUT_SETTINGS_BTN_RIGHT] = gbaButtonActionToString(inp.buttonMap[DS_BTN_RIGHT]);
    inpObj[KEY_INPUT_SETTINGS_BTN_LEFT] = gbaButtonActionToString(inp.buttonMap[DS_BTN_LEFT]);
    inpObj[KEY_INPUT_SETTINGS_BTN_UP] = gbaButtonActionToString(inp.buttonMap[DS_BTN_UP]);
    inpObj[KEY_INPUT_SETTINGS_BTN_DOWN] = gbaButtonActionToString(inp.buttonMap[DS_BTN_DOWN]);
    inpObj[KEY_INPUT_SETTINGS_BTN_R] = gbaButtonActionToString(inp.buttonMap[DS_BTN_R]);
    inpObj[KEY_INPUT_SETTINGS_BTN_L] = gbaButtonActionToString(inp.buttonMap[DS_BTN_L]);
    inpObj[KEY_INPUT_SETTINGS_BTN_X] = gbaButtonActionToString(inp.buttonMap[DS_BTN_X]);
    inpObj[KEY_INPUT_SETTINGS_BTN_Y] = gbaButtonActionToString(inp.buttonMap[DS_BTN_Y]);
    inpObj[KEY_INPUT_SETTINGS_TURBO_SPEED] = static_cast<int>(inp.turboSpeed);
    inpObj[KEY_INPUT_SETTINGS_TOUCH_OPENS_MENU] = static_cast<bool>(inp.touchOpensMenu);

    JsonObject runObj = json[KEY_RUN_SETTINGS].is<JsonObject>()
        ? json[KEY_RUN_SETTINGS].as<JsonObject>()
        : json.createNestedObject(KEY_RUN_SETTINGS);
    runObj[KEY_RUN_SETTINGS_USE_DSI_DSP_AUDIO] = static_cast<bool>(appSettings.runSettings.useDsiDspAudio);
}

static void readJson(const JsonDocument& json, AppSettings& appSettings)
{
    readDisplaySettings(json[KEY_DISPLAY_SETTINGS], appSettings.displaySettings);
    readRunSettings(json[KEY_RUN_SETTINGS], appSettings.runSettings);
    readGameSettings(json[KEY_GAME_SETTINGS], appSettings.gameSettings);
    readInputSettings(json[KEY_INPUT_SETTINGS], appSettings.inputSettings);
}

bool JsonAppSettingsSerializer::TryDeserialize(const TCHAR* filePath, AppSettings& appSettings)
{
    if (_settingsFile.Open(filePath, FA_READ | FA_OPEN_EXISTING) != FR_OK)
        return false;

    u32 fileSize = _settingsFile.GetSize();
    if (fileSize == 0)
        return false;

    std::unique_ptr<u8[]> fileData(new(cache_align) u8[fileSize]);

    u32 bytesRead = 0;
    if (_settingsFile.Read(fileData.get(), fileSize, bytesRead) != FR_OK ||
        bytesRead != fileSize ||
        _settingsFile.Close() != FR_OK)
    {
        return false;
    }

    auto result = deserializeJson(_jsonDocument, fileData.get(), fileSize);
    if (result != DeserializationError::Ok)
    {
        gLogger->Log(LogLevel::Debug, "Json deserialization error: %d\n", result);
        return false;
    }

    readJson(_jsonDocument, appSettings);

    return true;
}

bool JsonAppSettingsSerializer::TrySerialize(const TCHAR* filePath, const AppSettings& appSettings)
{
    _jsonDocument.clear();

    // Preserve any existing global settings (such as runSettings) if the file already exists
    if (_settingsFile.Open(filePath, FA_READ | FA_OPEN_EXISTING) == FR_OK)
    {
        u32 fileSize = _settingsFile.GetSize();
        if (fileSize > 0 && fileSize <= 4096)
        {
            std::unique_ptr<u8[]> existingData(new(cache_align) u8[fileSize]);
            u32 bytesRead = 0;
            if (_settingsFile.Read(existingData.get(), fileSize, bytesRead) == FR_OK && bytesRead == fileSize)
            {
                if (deserializeJson(_jsonDocument, existingData.get(), fileSize) != DeserializationError::Ok)
                {
                    _jsonDocument.clear();
                }
            }
        }
        _settingsFile.Close();
    }

    writeMenuEditableSettings(_jsonDocument, appSettings);
    if (_jsonDocument.overflowed())
    {
        _jsonDocument.clear();
        writeMenuEditableSettings(_jsonDocument, appSettings);
    }

    static constexpr u32 kOutBufSize = 2048;
    std::unique_ptr<char[]> outBuf(new(cache_align) char[kOutBufSize]);
    if (!outBuf)
        return false;

    size_t len = serializeJsonPretty(_jsonDocument, outBuf.get(), kOutBufSize);
    if (len == 0 || len >= kOutBufSize)
        return false;

    if (_settingsFile.Open(filePath, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
        return false;

    u32 bytesWritten = 0;
    FRESULT writeRes = _settingsFile.Write(outBuf.get(), static_cast<u32>(len), bytesWritten);
    FRESULT syncRes = _settingsFile.Sync();
    FRESULT closeRes = _settingsFile.Close();

    return writeRes == FR_OK && bytesWritten == static_cast<u32>(len) && syncRes == FR_OK && closeRes == FR_OK;
}
