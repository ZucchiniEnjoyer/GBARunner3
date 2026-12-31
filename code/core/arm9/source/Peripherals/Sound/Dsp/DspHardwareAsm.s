.altmacro

#include "AsmMacros.inc"

.text

arm_func dsp_spinWait
    nop
    nop
    nop
    nop
    nop
    nop
    nop
    nop
    bx lr

.section ".itcm", "ax"

arm_func emu_gbaSoundLoadSoundCntX_dsp
    push {r0-r3,lr}
    ldr r12,= gbas_dspReadSoundCntX
    blx r12
    mov r9, r0
    pop {r0-r3,pc}

arm_func gbas_writeFifoA32_dsp
    mov r11, #0
    b gbas_writeFifo32_dsp_common

arm_func gbas_writeFifoB32_dsp
    mov r11, #1
gbas_writeFifo32_dsp_common:
    push {r0-r3,lr}
    mov r0, r11
    mov r1, r9
    ldr r12,= gbas_dspWriteFifo32
    blx r12
    pop {r0-r3,pc}
