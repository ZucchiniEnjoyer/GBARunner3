#pragma once
#include "Enums/GbaButtonAction.h"

#define INPUT_SETTINGS_TURBO_SPEED_MIN  1
#define INPUT_SETTINGS_TURBO_SPEED_MAX  30

enum DsPhysicalButton : u32
{
    DS_BTN_A = 0,
    DS_BTN_B = 1,
    DS_BTN_SELECT = 2,
    DS_BTN_START = 3,
    DS_BTN_RIGHT = 4,
    DS_BTN_LEFT = 5,
    DS_BTN_UP = 6,
    DS_BTN_DOWN = 7,
    DS_BTN_R = 8,
    DS_BTN_L = 9,
    DS_BTN_X = 10,
    DS_BTN_Y = 11,
    DS_BTN_COUNT = 12
};

class InputSettings
{
public:
    /// @brief Action bound to each physical DS button (A..L, X, Y).
    GbaButtonAction buttonMap[DS_BTN_COUNT] =
    {
        GbaButtonAction::A,
        GbaButtonAction::B,
        GbaButtonAction::Select,
        GbaButtonAction::Start,
        GbaButtonAction::Right,
        GbaButtonAction::Left,
        GbaButtonAction::Up,
        GbaButtonAction::Down,
        GbaButtonAction::R,
        GbaButtonAction::L,
        GbaButtonAction::None,
        GbaButtonAction::None
    };

    /// @brief Half-period in VBlank frames for turbo buttons (e.g. 2 = 15Hz, 3 = 10Hz, 4 = 7.5Hz).
    u16 turboSpeed = 3;

    /// @brief When true, tapping the touch screen opens the Quick Menu.
    bool16 touchOpensMenu = true;
};
