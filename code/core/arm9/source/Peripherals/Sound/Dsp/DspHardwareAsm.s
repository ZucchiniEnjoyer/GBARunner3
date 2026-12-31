.section ".itcm", "ax"
.altmacro

#include "AsmMacros.inc"

arm_func dsp_spinWait
    nop
    nop
    bx lr
