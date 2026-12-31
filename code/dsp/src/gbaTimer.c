#include "teak/teak.h"
#include "gbaTimer.h"

// Exact GBA cycle ratios matching ARM7 FramerateAdjustment.c:
//   32.7285 kHz (NDS_CLK / 1024): 512 << 16 = 33554432 GBA ticks/sample
//   47.6051 kHz (NDS_CLK / 704):  352 << 16 = 23068672 GBA ticks/sample
static u32 sGbaTicksPerSample = 33554432UL;

extern u16 gbat_updateTimerAsm(vu16* pCounterHi, u16 reload, u32 gbaTicks);

void gbat_setSampleRate47kHz(u16 is47kHz)
{
    sGbaTicksPerSample = is47kHz ? 23068672UL : 33554432UL;
}

void gbat_initTimer(gbat_t* timer)
{
    timer->isStarted = 0;
    timer->curNrOverflows = 0;
    timer->reload = 0;
    timer->control = 0;
    timer->counterHi = 0;
    timer->counterLo = 0;
}

static void updateTimerInternal(gbat_t* timer, u16 guardUltrasonic)
{
    u16 control = timer->control;
    if (!(control & GBAT_CONTROL_ENABLED))
    {
        timer->isStarted = 0;
        timer->curNrOverflows = 0;
        return;
    }

    if (!timer->isStarted)
    {
        timer->counterLo = 0;
        timer->counterHi = timer->reload;
        timer->isStarted = 1;
        timer->curNrOverflows = 0;
        return;
    }

    if (control & GBAT_CONTROL_SLAVE)
    {
        timer->curNrOverflows = 0;
        return;
    }

    u16 prescale = control & GBAT_CONTROL_PRESCALE_MASK;
    if (guardUltrasonic && prescale == GBAT_CONTROL_PRESCALE_1 && timer->reload > 0xFF90u)
    {
        // >150 kHz timer is not a valid DirectSound audio clock (e.g. game cycle counter)
        timer->curNrOverflows = 0;
        return;
    }

    u32 ticks = sGbaTicksPerSample;
    switch (prescale)
    {
        case GBAT_CONTROL_PRESCALE_64:
            ticks >>= 6;
            break;
        case GBAT_CONTROL_PRESCALE_256:
            ticks >>= 8;
            break;
        case GBAT_CONTROL_PRESCALE_1024:
            ticks >>= 10;
            break;
        default:
            break;
    }

    timer->curNrOverflows = gbat_updateTimerAsm(&timer->counterHi, timer->reload, ticks);
}

void gbat_updateTimer(gbat_t* timer)
{
    updateTimerInternal(timer, 0);
}

void gbat_updateDirectSoundTimer(gbat_t* timer)
{
    updateTimerInternal(timer, 1);
}
