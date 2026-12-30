#pragma once
#include "Enums/GbaSaveType.h"
#include "Enums/GbaRtcSetting.h"

class GameSettings
{
public:
    /// @brief Specifies the save type to use.
    GbaSaveType saveType = GbaSaveType::Auto;

    /// @brief Specifies whether GBA cartridge RTC (ROM GPIO S-3511A) should be enabled.
    GbaRtcSetting rtc = GbaRtcSetting::Auto;
};
