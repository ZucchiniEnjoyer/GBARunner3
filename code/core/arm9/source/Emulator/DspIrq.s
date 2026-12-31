.section ".itcm", "ax"
.altmacro

#include "AsmMacros.inc"

#ifndef GBAR3_TEST
arm_func emu_dspIrq
    ldr sp,= dtcmIrqStackEnd
    push {r0-r3,r12,lr}
    ldr r12,= gbas_dspIrqHandler
    blx r12
    pop {r0-r3,r12,lr}
    b emu_dspIrqReturn
#endif
