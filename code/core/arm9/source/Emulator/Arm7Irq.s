.section ".itcm", "ax"
.altmacro

#include "AsmMacros.inc"

arm_func emu_arm7Irq
    ldr sp,= dtcmIrqStackEnd
    push {r0-r3,r12}

    // Check if sleepModeActive is set
    ldr r0,= gSystemShared
    mcr p15, 0, r0, c7, c6, 1 // invalidate cache line
    ldr r1, [r0]
    cmp r1, #0
    beq no_sleep

    // Save current REG_IE (0x04000210)
    ldr r1,= 0x04000210
    ldr r2, [r1]

    // Set REG_IE to only allow ARM7 Sync interrupt (bit 16)
    mov r3, #(1 << 16)
    str r3, [r1]

sleep_loop:
    // Halt CPU (WFI)
    mov r3, #0
    mcr p15, 0, r3, c7, c0, 4

    // Check if sleepModeActive is still set
    mcr p15, 0, r0, c7, c6, 1 // invalidate cache line
    ldr r1, [r0]
    cmp r1, #0
    bne sleep_loop

    // Restore original REG_IE
    ldr r1,= 0x04000210
    str r2, [r1]

no_sleep:
#ifndef GBAR3_TEST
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
