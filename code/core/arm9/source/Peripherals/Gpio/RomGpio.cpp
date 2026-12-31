#include "common.h"
#include <string.h>
#include "cp15.h"
#include "SystemIpc.h"
#include "MemoryEmulator/MemoryLoadStore.h"
#include "MemoryEmulator/RomDefs.h"
#include "SdCache/SdCache.h"
#include "RomGpio.h"

#pragma GCC optimize("Os")

#define RIO_REG_DATA            0xC4
#define RIO_REG_DIRECTION       0xC6
#define RIO_REG_CONTROL         0xC8

#define RTC_COMMAND_MAGIC       0x06
#define RTC_COMMAND_MAGIC_MASK  0x0F
#define RTC_COMMAND_CMD_MASK    0x70
#define RTC_COMMAND_CMD_SHIFT   4
#define RTC_COMMAND_READ        0x80

#define RTC_CMD_RESET           0
#define RTC_CMD_DATETIME        2
#define RTC_CMD_FORCE_IRQ       3
#define RTC_CMD_CONTROL         4
#define RTC_CMD_TIME            6

#define RTC_CONTROL_24HOUR      0x40
#define RTC_CONTROL_WRITABLE    0x7E

#define GAMECODE_4CC(a, b, c, d) \
    ((u32)(a) | ((u32)(b) << 8) | ((u32)(c) << 16) | ((u32)(d) << 24))

u8 gRomGpioReadEnabled = 0;

static bool sRtcEnabled = false;
static u16 sGpioData = 0;
static u16 sGpioDirection = 0;
static u16 sGpioControl = 0;

static u16 sRtcTransferState = 0;
static u16 sRtcBits = 0;
static u16 sRtcBitCount = 0;
static u16 sRtcCommand = 0;
static u16 sRtcCommandActive = 0;
static u16 sRtcBytesLeft = 0;
static u16 sRtcWriteIndex = 0;
static u16 sRtcControl = RTC_CONTROL_24HOUR;

static u8 sRtcReadBuf[7];
static u8 sRtcWriteBuf[7];
static s64 sRtcOffsetSeconds = 0;

static const u32 sKnownRtcGameCodes[] =
{
    // Boktai: The Sun is in Your Hand
    GAMECODE_4CC('U', '3', 'I', 'J'),
    GAMECODE_4CC('U', '3', 'I', 'E'),
    GAMECODE_4CC('U', '3', 'I', 'P'),
    // Boktai 2: Solar Boy Django
    GAMECODE_4CC('U', '3', '2', 'J'),
    GAMECODE_4CC('U', '3', '2', 'E'),
    GAMECODE_4CC('U', '3', '2', 'P'),
    // Shin Bokura no Taiyou: Gyakushuu no Sabata
    GAMECODE_4CC('U', '3', '3', 'J'),
    // Pokemon Ruby
    GAMECODE_4CC('A', 'X', 'V', 'J'),
    GAMECODE_4CC('A', 'X', 'V', 'E'),
    GAMECODE_4CC('A', 'X', 'V', 'P'),
    GAMECODE_4CC('A', 'X', 'V', 'I'),
    GAMECODE_4CC('A', 'X', 'V', 'S'),
    GAMECODE_4CC('A', 'X', 'V', 'D'),
    GAMECODE_4CC('A', 'X', 'V', 'F'),
    // Pokemon Sapphire
    GAMECODE_4CC('A', 'X', 'P', 'J'),
    GAMECODE_4CC('A', 'X', 'P', 'E'),
    GAMECODE_4CC('A', 'X', 'P', 'P'),
    GAMECODE_4CC('A', 'X', 'P', 'I'),
    GAMECODE_4CC('A', 'X', 'P', 'S'),
    GAMECODE_4CC('A', 'X', 'P', 'D'),
    GAMECODE_4CC('A', 'X', 'P', 'F'),
    // Pokemon Emerald
    GAMECODE_4CC('B', 'P', 'E', 'J'),
    GAMECODE_4CC('B', 'P', 'E', 'E'),
    GAMECODE_4CC('B', 'P', 'E', 'P'),
    GAMECODE_4CC('B', 'P', 'E', 'I'),
    GAMECODE_4CC('B', 'P', 'E', 'S'),
    GAMECODE_4CC('B', 'P', 'E', 'D'),
    GAMECODE_4CC('B', 'P', 'E', 'F'),
    // RockMan EXE 4.5 - Real Operation
    GAMECODE_4CC('B', 'R', '4', 'J'),
    // Sennen Kazoku
    GAMECODE_4CC('B', 'K', 'A', 'J'),
};

static u32 bcdToDec(u8 bcd, u32 maxVal)
{
    u32 hi = (bcd >> 4) & 0xF;
    u32 lo = bcd & 0xF;
    if (hi > 9 || lo > 9)
        return 0;
    u32 val = hi * 10 + lo;
    return val > maxVal ? maxVal : val;
}

static u8 decToBcd(u32 val)
{
    return static_cast<u8>(((val / 10) << 4) | (val % 10));
}

static u32 daysInMonth(u32 year, u32 month)
{
    static const u8 sDays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (month < 1 || month > 12)
        return 30;
    if (month == 2 && (year % 4) == 0)
        return 29;
    return sDays[month - 1];
}

static s64 bcdDateTimeToSeconds(const u8 dt[7])
{
    u32 year = bcdToDec(dt[0], 99);
    u32 month = bcdToDec(dt[1], 12);
    if (month < 1) month = 1;
    u32 day = bcdToDec(dt[2], 31);
    if (day < 1) day = 1;
    u32 maxDay = daysInMonth(year, month);
    if (day > maxDay) day = maxDay;

    u32 hour = bcdToDec(dt[4] & 0x3F, 23);
    u32 minute = bcdToDec(dt[5], 59);
    u32 second = bcdToDec(dt[6], 59);

    u32 days = 0;
    for (u32 y = 0; y < year; ++y)
    {
        days += (y % 4 == 0) ? 366 : 365;
    }
    for (u32 m = 1; m < month; ++m)
    {
        days += daysInMonth(year, m);
    }
    days += (day - 1);

    return (static_cast<s64>(days) * 86400LL)
         + (static_cast<s64>(hour) * 3600LL)
         + (static_cast<s64>(minute) * 60LL)
         + static_cast<s64>(second);
}

static void secondsToBcdDateTime(s64 totalSeconds, u8 outDt[7])
{
    // 2000-01-01 00:00:00 .. 2099-12-31 23:59:59 (36525 days)
    constexpr s64 kMaxSeconds = 36525LL * 86400LL - 1LL;
    if (totalSeconds < 0)
        totalSeconds = 0;
    else if (totalSeconds > kMaxSeconds)
        totalSeconds = kMaxSeconds;

    u32 clampedSeconds = static_cast<u32>(totalSeconds);
    u32 days = clampedSeconds / 86400u;
    u32 rem = clampedSeconds % 86400u;

    // 2000-01-01 was Saturday (6, with Sunday = 0)
    u32 weekDay = (days + 6) % 7;

    u32 year = 0;
    while (year < 99)
    {
        u32 yd = (year % 4 == 0) ? 366 : 365;
        if (days < yd)
            break;
        days -= yd;
        ++year;
    }

    u32 month = 1;
    while (month < 12)
    {
        u32 md = daysInMonth(year, month);
        if (days < md)
            break;
        days -= md;
        ++month;
    }
    u32 day = days + 1;

    u32 hour = rem / 3600;
    rem %= 3600;
    u32 minute = rem / 60;
    u32 second = rem % 60;

    outDt[0] = decToBcd(year);
    outDt[1] = decToBcd(month);
    outDt[2] = decToBcd(day);
    outDt[3] = static_cast<u8>(weekDay);
    outDt[4] = decToBcd(hour);
    outDt[5] = decToBcd(minute);
    outDt[6] = decToBcd(second);
}

static bool readRawDsRtcBcd(u8 outDt[7])
{
    for (u32 attempt = 0; attempt < 16; ++attempt)
    {
        dc_invalidateLine(&gSystemShared.arm7ToArm9);
        u32 seq1 = gSystemShared.arm7ToArm9.rtcSeq;
        if (seq1 & 1u)
            continue;
        if (!gSystemShared.arm7ToArm9.rtcValid)
            return false;

        for (u32 i = 0; i < 7; ++i)
        {
            outDt[i] = gSystemShared.arm7ToArm9.rtcDateTime[i];
        }

        dc_invalidateLine(&gSystemShared.arm7ToArm9);
        u32 seq2 = gSystemShared.arm7ToArm9.rtcSeq;
        if (seq1 == seq2)
            return true;
    }
    return false;
}

extern "C" bool rtc_getCurrentDateTimeBcd(u8 outDateTime[7])
{
    u8 rawDs[7];
    if (!readRawDsRtcBcd(rawDs))
    {
        outDateTime[0] = 0x00; // 2000
        outDateTime[1] = 0x01; // Jan
        outDateTime[2] = 0x01; // 01
        outDateTime[3] = 0x06; // Sat
        outDateTime[4] = 0x00; // 00:00:00
        outDateTime[5] = 0x00;
        outDateTime[6] = 0x00;
        return false;
    }

    if (sRtcOffsetSeconds == 0)
    {
        memcpy(outDateTime, rawDs, 7);
    }
    else
    {
        s64 dsSec = bcdDateTimeToSeconds(rawDs);
        secondsToBcdDateTime(dsSec + sRtcOffsetSeconds, outDateTime);
    }
    return true;
}

extern "C" s64 rtc_getOffsetSeconds(void)
{
    return sRtcOffsetSeconds;
}

extern "C" void rtc_setOffsetSeconds(s64 offsetSeconds)
{
    sRtcOffsetSeconds = offsetSeconds;
}

extern "C" bool rtc_isEnabled(void)
{
    return sRtcEnabled;
}

extern "C" void gpio_resetState(void)
{
    sGpioData = 0;
    sGpioDirection = 0;
    sGpioControl = 0;
    gRomGpioReadEnabled = 0;

    sRtcTransferState = 0;
    sRtcBits = 0;
    sRtcBitCount = 0;
    sRtcCommand = 0;
    sRtcCommandActive = 0;
    sRtcBytesLeft = 0;
    sRtcWriteIndex = 0;
    sRtcControl = RTC_CONTROL_24HOUR;
}

static void refreshDateTimeForRead(void)
{
    rtc_getCurrentDateTimeBcd(sRtcReadBuf);

    // Format hour byte according to S-3511A 24h vs 12h control bit
    u32 hour24 = bcdToDec(sRtcReadBuf[4] & 0x3F, 23);
    if (sRtcControl & RTC_CONTROL_24HOUR)
    {
        sRtcReadBuf[4] = decToBcd(hour24) | (hour24 >= 12 ? 0x80u : 0u);
    }
    else
    {
        u32 hour12 = hour24 % 12;
        sRtcReadBuf[4] = decToBcd(hour12) | (hour24 >= 12 ? 0x80u : 0u);
    }
}

static u8 normalizeWrittenHourTo24Bcd(u8 rawHourByte)
{
    u32 h = bcdToDec(rawHourByte & 0x3F, 23);
    if (!(sRtcControl & RTC_CONTROL_24HOUR))
    {
        h %= 12;
        if (rawHourByte & 0x80u)
            h += 12;
    }
    return decToBcd(h);
}

static void applyWrittenDateTime(const u8 written[7])
{
    u8 rawDs[7];
    if (!readRawDsRtcBcd(rawDs))
        return;

    u8 norm[7];
    memcpy(norm, written, 7);
    norm[4] = normalizeWrittenHourTo24Bcd(written[4]);

    sRtcOffsetSeconds = bcdDateTimeToSeconds(norm) - bcdDateTimeToSeconds(rawDs);
}

static void applyWrittenTime(const u8 writtenTime[3])
{
    u8 rawDs[7];
    if (!readRawDsRtcBcd(rawDs))
        return;

    u8 current[7];
    rtc_getCurrentDateTimeBcd(current);
    current[4] = normalizeWrittenHourTo24Bcd(writtenTime[0]);
    current[5] = writtenTime[1];
    current[6] = writtenTime[2];

    sRtcOffsetSeconds = bcdDateTimeToSeconds(current) - bcdDateTimeToSeconds(rawDs);
}

static void processRtcByte(void)
{
    if (!sRtcCommandActive)
    {
        if ((sRtcBits & RTC_COMMAND_MAGIC_MASK) == RTC_COMMAND_MAGIC)
        {
            sRtcCommand = sRtcBits;
            sRtcWriteIndex = 0;
            switch ((sRtcCommand & RTC_COMMAND_CMD_MASK) >> RTC_COMMAND_CMD_SHIFT)
            {
                case RTC_CMD_RESET:
                    sRtcControl = 0;
                    sRtcBytesLeft = 0;
                    break;
                case RTC_CMD_DATETIME:
                    if (sRtcCommand & RTC_COMMAND_READ)
                        refreshDateTimeForRead();
                    sRtcBytesLeft = 7;
                    break;
                case RTC_CMD_FORCE_IRQ:
                    sRtcBytesLeft = 0;
                    break;
                case RTC_CMD_CONTROL:
                    sRtcBytesLeft = 1;
                    break;
                case RTC_CMD_TIME:
                    if (sRtcCommand & RTC_COMMAND_READ)
                        refreshDateTimeForRead();
                    sRtcBytesLeft = 3;
                    break;
                default:
                    sRtcBytesLeft = 0;
                    break;
            }
            sRtcCommandActive = (sRtcBytesLeft > 0) ? 1 : 0;
        }
    }
    else
    {
        if (sRtcBytesLeft > 0)
            --sRtcBytesLeft;

        switch ((sRtcCommand & RTC_COMMAND_CMD_MASK) >> RTC_COMMAND_CMD_SHIFT)
        {
            case RTC_CMD_CONTROL:
                sRtcControl = sRtcBits & RTC_CONTROL_WRITABLE;
                break;
            case RTC_CMD_DATETIME:
                if (sRtcWriteIndex < 7)
                    sRtcWriteBuf[sRtcWriteIndex++] = static_cast<u8>(sRtcBits);
                if (sRtcBytesLeft == 0)
                    applyWrittenDateTime(sRtcWriteBuf);
                break;
            case RTC_CMD_TIME:
                if (sRtcWriteIndex < 3)
                    sRtcWriteBuf[sRtcWriteIndex++] = static_cast<u8>(sRtcBits);
                if (sRtcBytesLeft == 0)
                    applyWrittenTime(sRtcWriteBuf);
                break;
            default:
                break;
        }

        if (sRtcBytesLeft == 0)
        {
            sRtcCommandActive = 0;
            sRtcCommand = 0;
        }
    }

    sRtcBits = 0;
    sRtcBitCount = 0;
}

static u32 getRtcOutputBit(void)
{
    if (!sRtcCommandActive || sRtcBytesLeft == 0)
        return 0;

    u8 outByte = 0;
    switch ((sRtcCommand & RTC_COMMAND_CMD_MASK) >> RTC_COMMAND_CMD_SHIFT)
    {
        case RTC_CMD_DATETIME:
        case RTC_CMD_TIME:
            outByte = sRtcReadBuf[7 - sRtcBytesLeft];
            break;
        case RTC_CMD_CONTROL:
            outByte = static_cast<u8>(sRtcControl);
            break;
        default:
            break;
    }
    return (outByte >> sRtcBitCount) & 1u;
}

static void updateRtcPins(void)
{
    switch (sRtcTransferState)
    {
        case 0:
            if ((sGpioData & 5u) == 1u)
                sRtcTransferState = 1;
            break;
        case 1:
            if ((sGpioData & 5u) == 5u)
                sRtcTransferState = 2;
            else if ((sGpioData & 5u) != 1u)
                sRtcTransferState = 0;
            break;
        case 2:
            if (!(sGpioData & 1u))
            {
                sRtcBits = (sRtcBits & ~(1u << sRtcBitCount)) | (((sGpioData >> 1) & 1u) << sRtcBitCount);
            }
            else if (sGpioData & 4u)
            {
                if (sRtcCommand & RTC_COMMAND_READ)
                {
                    u16 rtcDriven = static_cast<u16>(5u | (getRtcOutputBit() << 1));
                    sGpioData = static_cast<u16>((sGpioData & sGpioDirection) | (rtcDriven & ~sGpioDirection));
                    if (++sRtcBitCount == 8)
                    {
                        sRtcBitCount = 0;
                        if (--sRtcBytesLeft == 0)
                        {
                            sRtcCommandActive = 0;
                            sRtcCommand = 0;
                        }
                    }
                }
                else if (++sRtcBitCount == 8)
                {
                    processRtcByte();
                }
            }
            else
            {
                sRtcBits = 0;
                sRtcBitCount = 0;
                sRtcCommandActive = 0;
                sRtcCommand = 0;
                sRtcBytesLeft = 0;
                sRtcTransferState = sGpioData & 1u;
                sGpioData = static_cast<u16>((sGpioData & sGpioDirection) | (1u & ~sGpioDirection));
            }
            break;
    }
}

static u16 readGpioHalfwordAligned(u32 alignedOffset)
{
    switch (alignedOffset)
    {
        case RIO_REG_DATA:
            return sGpioData;
        case RIO_REG_DIRECTION:
            return sGpioDirection;
        case RIO_REG_CONTROL:
            return sGpioControl;
        default:
            return 0;
    }
}

extern "C" u32 gpio_read8(u32 address)
{
    u32 offset = address - 0x08000000u;
    u16 val = readGpioHalfwordAligned(offset & ~1u);
    if (offset & 1u)
        val >>= 8;
    return val & 0xFFu;
}

extern "C" u32 gpio_read16(u32 address)
{
    u32 offset = address - 0x08000000u;
    u32 val = readGpioHalfwordAligned(offset & ~1u);
    if (offset & 1u)
        val = (val >> 8) | (val << 24);
    return val;
}

extern "C" u32 gpio_read32(u32 address)
{
    u32 offset = (address - 0x08000000u) & ~3u;
    u32 lo = readGpioHalfwordAligned(offset);
    u32 hi;
    if (offset + 2u <= RIO_REG_CONTROL)
    {
        hi = readGpioHalfwordAligned(offset + 2u);
    }
    else
    {
        const u8* block = static_cast<const u8*>(sdc_getRomBlock(0x08000000u + offset + 2u));
        hi = *(const u16*)(block + ((offset + 2u) & SDC_BLOCK_MASK));
    }
    u32 val = lo | (hi << 16);
    u32 rot = (address & 3u) * 8u;
    if (rot != 0)
        val = (val >> rot) | (val << (32u - rot));
    return val;
}

extern "C" void gpio_write16(u32 address, u32 value)
{
    u32 offset = (address - 0x08000000u) & ~1u;
    switch (offset)
    {
        case RIO_REG_DATA:
            sGpioData = static_cast<u16>((sGpioData & ~sGpioDirection) | (value & sGpioDirection));
            updateRtcPins();
            break;
        case RIO_REG_DIRECTION:
            sGpioDirection = static_cast<u16>(value & 0x0Fu);
            break;
        case RIO_REG_CONTROL:
            sGpioControl = static_cast<u16>(value & 0x01u);
            gRomGpioReadEnabled = static_cast<u8>(sGpioControl);
            break;
    }
}

extern "C" void gpio_write8(u32 address, u32 value)
{
    if ((address & 1u) == 0)
    {
        gpio_write16(address, value & 0xFFu);
    }
}

extern "C" void gpio_write32(u32 address, u32 value)
{
    u32 base = address & ~3u;
    gpio_write16(base, value & 0xFFFFu);
    if (base + 2u <= 0x080000C8u)
    {
        gpio_write16(base + 2u, value >> 16);
    }
}

static bool isKnownRtcGameCode(u32 gameCode)
{
    for (u32 code : sKnownRtcGameCodes)
    {
        if (code == gameCode)
            return true;
    }
    return false;
}

static bool scanLinearRomForSiiRtcTag(void)
{
    // "SIIRTC_V" in little-endian 32-bit words
    constexpr u32 kWord0 = 0x52494953u; // "SIIR"
    constexpr u32 kWord1 = 0x565F4354u; // "TC_V"
    const u32* rom = reinterpret_cast<const u32*>(ROM_LINEAR_DS_ADDRESS);
    u32 wordCount = (ROM_LINEAR_SIZE / 4u) - 1u;
    for (u32 i = 0; i < wordCount; ++i)
    {
        if (rom[i] == kWord0 && rom[i + 1] == kWord1)
            return true;
    }
    return false;
}

void gpio_initRtc(GbaRtcSetting setting, u32 gameCode, bool siiRtcTagFoundInRom)
{
    sGpioData = 0;
    sGpioDirection = 0;
    sGpioControl = 0;
    gRomGpioReadEnabled = 0;

    sRtcTransferState = 0;
    sRtcBits = 0;
    sRtcBitCount = 0;
    sRtcCommand = 0;
    sRtcCommandActive = 0;
    sRtcBytesLeft = 0;
    sRtcWriteIndex = 0;
    sRtcControl = RTC_CONTROL_24HOUR;
    sRtcOffsetSeconds = 0;

    bool enable = false;
    if (setting == GbaRtcSetting::Enabled)
    {
        enable = true;
    }
    else if (setting == GbaRtcSetting::Auto)
    {
        enable = siiRtcTagFoundInRom || isKnownRtcGameCode(gameCode) || scanLinearRomForSiiRtcTag();
    }

    sRtcEnabled = enable;
    if (!enable)
        return;

    memu_setLoad8Handler(8, memu_load8RomGpio);
    memu_setLoad16Handler(8, memu_load16RomGpio);
    memu_setLoad32Handler(8, memu_load32RomGpio);
    memu_setStore8Handler(8, memu_store8RomGpio);
    memu_setStore16Handler(8, memu_store16RomGpio);
    memu_setStore32Handler(8, memu_store32RomGpio);
}
