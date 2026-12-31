#pragma once
#include "common.h"
#include <memory>

class RunSettings
{
public:
    /// @brief Specifies whether the JIT should be enabled. It must be enabled by default.
    bool16 enableJit = true;

    /// @brief Specifies the rom addresses of instructions that should be patched by the JIT.
    std::unique_ptr<u32[]> jitPatchAddresses;

    /// @brief Specifies the number of instructions that should be patched by the JIT.
    u32 jitPatchAddressCount = 0;

    /// @brief Specifies whether the instruction cache should be enabled on iwram and ewram.
    bool16 enableWramInstructionCache = true;

    /// @brief Specifies whether the instruction cache should be enabled on the part of the rom loaded in main memory.
    bool16 enableRomInstructionCache = true;

    /// @brief Specifies whether the data cache should be enabled on ewram.
    bool16 enableEWramDataCache = true;

    /// @brief Specifies whether the data cache should be enabled on iwram.
    bool16 enableIWramDataCache = false;

    /// @brief Specifies whether the Arm9 CPU clockspeed is forced to 67MHz in DSi mode.
    bool16 forceDSModeArm9ClockSpeed = false;

    /// @brief Specifies the rom addresses of instructions that perform a self-modifying write and that should be patched.
    std::unique_ptr<u32[]> selfModifyingPatchAddresses;

    /// @brief Specifies the number of self-modifying write instructions that should be patched.
    u32 selfModifyingPatchAddressCount = 0;

    /// @brief Specifies whether the bios boot animation should be skipped.
    bool16 skipBiosIntro = false;

    /// @brief Specifies whether DSi 16MB extended RAM should be used for an expanded 10MB SD cache.
    bool16 useDsiExtendedRamCache = true;

    /// @brief Specifies whether ROM blocks should be sequentially preloaded into the DSi extended SD cache at startup.
    bool16 preloadRomToDsiRam = true;

    /// @brief Specifies whether DSi Teak DSP hardware audio offload should be used when running in DSi mode.
    bool16 useDsiDspAudio = true;
};
