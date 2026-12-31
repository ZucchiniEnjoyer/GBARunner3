.section ".itcm", "ax"
.altmacro

#include "AsmMacros.inc"
#include "GbaIoRegOffsets.h"

arm_func emu_gbaSoundStore8
    mov r11, #1
gbaSoundStore:
    push {r0-r3,lr}
    mov r0, r8
    mov r1, r9
    mov r2, r11
    bl gbas_writeSoundRegister
    pop {r0-r3,pc}

arm_func emu_gbaSoundStore16
    mov r11, #2
    b gbaSoundStore

arm_func emu_gbaSoundStore32
    mov r11, #4
    b gbaSoundStore

arm_func emu_gbaSoundLoadSoundCntX
    ldr r10,= gGbaSoundUseDsp
    ldr r10, [r10]
    cmp r10, #0
    bne emu_gbaSoundLoadSoundCntX_dsp
    ldr r10,= gGbaSoundShared
    mov r11, #0
    mcr p15, 0, r11, c7, c10, 4 // drain write buffer
    mcr p15, 0, r10, c7, c6, 1 // invalidate range
    ldrh r9, [r10]
    tst r9, #0xFF00
        moveq r9, #0 // when master enable off
        andne r9, r9, #0xF // when master enable on
        orrne r9, r9, #0x80
    bx lr

emu_gbaSoundLoadSoundCntX_dsp:
    push {r0-r3,lr}
    ldr r12,= gbas_dspReadSoundCntX
    blx r12
    mov r9, r0
    pop {r0-r3,pc}

arm_func gbas_writeFifoA32
    ldr r10,= gGbaSoundUseDsp
    ldr r10, [r10]
    cmp r10, #0
    bne gbas_writeFifoA32_dsp
    ldr r10,= gGbaSoundShared + 4 // r10 = &gGbaSoundShared.directChannels[0];
    // interlock
    ldrh r11, [r10, #34] // writeOffset
    // interlock x2
    str r9, [r10, r11, lsl #2]
    add r11, r11, #1
    and r11, r11, #7
    strh r11, [r10, #34] // writeOffset = (writeOffset + 1) & 7
    bx lr

gbas_writeFifoA32_dsp:
    push {r0-r3,lr}
    mov r0, #0
    mov r1, r9
    ldr r12,= gbas_dspWriteFifo32
    blx r12
    pop {r0-r3,pc}

arm_func gbas_writeFifoB32
    ldr r10,= gGbaSoundUseDsp
    ldr r10, [r10]
    cmp r10, #0
    bne gbas_writeFifoB32_dsp
    ldr r10,= gGbaSoundShared + 44 // r10 = &gGbaSoundShared.directChannels[1];
    // interlock
    ldrh r11, [r10, #34] // writeOffset
    // interlock x2
    str r9, [r10, r11, lsl #2]
    add r11, r11, #1
    and r11, r11, #7
    strh r11, [r10, #34] // writeOffset = (writeOffset + 1) & 7
    bx lr

gbas_writeFifoB32_dsp:
    push {r0-r3,lr}
    mov r0, #1
    mov r1, r9
    ldr r12,= gbas_dspWriteFifo32
    blx r12
    pop {r0-r3,pc}
