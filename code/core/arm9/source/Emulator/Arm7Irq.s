.section ".itcm", "ax"
.altmacro

#include "AsmMacros.inc"

arm_func emu_arm7Irq
    ldr sp,= dtcmIrqStackEnd
    push {r0-r3,r12}
#ifndef GBAR3_TEST
    ldr r0,= gSystemShared
    mcr p15, 0, r0, c7, c6, 1 // invalidate cache line
    ldr r1, [r0]
    cmp r1, #0
    beq 1f
    ldr r12,= sysipc_handleArm7IrqSleep
    blx r12
1:
    mov r0, #1
    // This is replaced by a nop when not active
.global emu_soundDma1JumpInstruction
emu_soundDma1JumpInstruction:
    bl dma_dmaSound

    mov r0, #2
    // This is replaced by a nop when not active
.global emu_soundDma2JumpInstruction
emu_soundDma2JumpInstruction:
    bl dma_dmaSound
#endif
    pop {r0-r3,r12}
    b emu_arm7IrqReturn
