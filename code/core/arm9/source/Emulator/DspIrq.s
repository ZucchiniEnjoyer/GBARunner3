.section ".itcm", "ax"
.altmacro

#include "AsmMacros.inc"

arm_func emu_dspIrq
    ldr sp,= dtcmIrqStackEnd
    push {r0-r3,r12}
#ifndef GBAR3_TEST
    ldr r12,= gbas_dspIrqHandler
    blx r12
#endif
    pop {r0-r3,r12}
    b emu_dspIrqReturn
