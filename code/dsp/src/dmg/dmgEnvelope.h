#pragma once

typedef struct
{
    u16 length;
    u16 duty;
    u16 stepTime;
    u16 initVolume;
    u16 curVolume;
    u16 direction;
    u16 dead;
    u16 nextStep;
} dmga_envelope_t;

u16 dmga_resetEnvelope(dmga_envelope_t* env);
u16 dmga_writeEnvelope(dmga_envelope_t* env, u16 value);
void dmga_updateEnvelope(dmga_envelope_t* env);
