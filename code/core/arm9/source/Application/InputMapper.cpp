#include "common.h"
#include <algorithm>
#include "GbaIoRegOffsets.h"
#include "Emulator/IoRegisters.h"
#include "InputMapper.h"

#pragma GCC optimize("Os")

static u16 actionToNormalMask(GbaButtonAction action)
{
    u32 raw = static_cast<u32>(action);
    if (raw >= static_cast<u32>(GbaButtonAction::A) && raw <= static_cast<u32>(GbaButtonAction::L))
    {
        return static_cast<u16>(1u << (raw - static_cast<u32>(GbaButtonAction::A)));
    }
    return 0;
}

static u16 actionToTurboMask(GbaButtonAction action)
{
    u32 raw = static_cast<u32>(action);
    if (raw >= static_cast<u32>(GbaButtonAction::TurboA) && raw <= static_cast<u32>(GbaButtonAction::TurboL))
    {
        return static_cast<u16>(1u << (raw - static_cast<u32>(GbaButtonAction::TurboA)));
    }
    return 0;
}

void input_applySettings(const InputSettings& settings)
{
    bool isDefault = true;

    for (u32 dsBtn = 0; dsBtn < DS_BTN_COUNT; ++dsBtn)
    {
        GbaButtonAction action = settings.buttonMap[dsBtn];
        u16 normalMask = actionToNormalMask(action);
        u16 turboMask = actionToTurboMask(action);
        emu_inputNormalMap[dsBtn] = normalMask;
        emu_inputTurboMap[dsBtn] = turboMask;

        if (dsBtn < 10)
        {
            if (normalMask != (1u << dsBtn) || turboMask != 0)
            {
                isDefault = false;
            }
        }
        else
        {
            if (normalMask != 0 || turboMask != 0)
            {
                isDefault = false;
            }
        }
    }

    // Build reverse map from each GBA button bit [0..9] to a single DS physical button bit [0..9]
    // for REG_KEYCNT (keypad IRQ & GBA Stop sleep wakeup).
    for (u32 gbaBit = 0; gbaBit < 10; ++gbaBit)
    {
        u16 gbaMask = static_cast<u16>(1u << gbaBit);
        if (emu_inputNormalMap[gbaBit] & gbaMask)
        {
            emu_keyCntReverseMap[gbaBit] = gbaMask;
            continue;
        }

        u16 dsMapped = 0;
        for (u32 dsBit = 0; dsBit < 10; ++dsBit)
        {
            if (emu_inputNormalMap[dsBit] & gbaMask)
            {
                dsMapped = static_cast<u16>(1u << dsBit);
                break;
            }
        }
        emu_keyCntReverseMap[gbaBit] = dsMapped;
    }

    u32 halfPeriod = std::clamp<u32>(settings.turboSpeed, INPUT_SETTINGS_TURBO_SPEED_MIN, INPUT_SETTINGS_TURBO_SPEED_MAX);
    emu_turboHalfPeriod = halfPeriod;
    emu_turboCounter = halfPeriod;
    emu_turboActiveNow = 1;
    emu_inputRemapActive = isDefault ? 0 : 1;

    // Re-sync DS hardware REG_KEYCNT with current emulated GBA KEYCNT (important for live updates)
    u16 currentGbaKeyCnt = *(const u16*)&emu_ioRegisters[GBA_REG_OFFS_KEYCNT];
    *(vu16*)0x04000132 = input_translateGbaKeyCntToDs(currentGbaKeyCnt);
}

extern "C" u16 input_translateGbaKeyCntToDs(u16 gbaKeyCnt)
{
    gbaKeyCnt &= 0xC3FFu;
    if (!emu_inputRemapActive)
    {
        return gbaKeyCnt;
    }

    u16 gbaMask = gbaKeyCnt & 0x03FFu;
    u16 dsMask = 0;
    for (u32 bit = 0; bit < 10; ++bit)
    {
        if (gbaMask & (1u << bit))
        {
            dsMask |= emu_keyCntReverseMap[bit];
        }
    }

    // If none of the required GBA buttons are mapped to DS bits 0..9 (e.g. X/Y only),
    // fall back to the original mask so physical buttons can still wake/trigger IRQ.
    if (gbaMask != 0 && dsMask == 0)
    {
        dsMask = gbaMask;
    }

    return static_cast<u16>((gbaKeyCnt & 0xC000u) | dsMask);
}
