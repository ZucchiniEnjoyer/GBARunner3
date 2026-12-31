#include "AsmMacros.inc"

.section ".data", "aw"
.balign 4

.global emu_captureEnabled
emu_captureEnabled:
    .byte 1
    .balign 4

.section ".ewram.bss", "aw"
.balign 8

.global gQuickMenuStack
gQuickMenuStack:
    .space 4096
.global gQuickMenuStackEnd
gQuickMenuStackEnd:

.text
.arm

// u32 qm_callOnMenuStack(u32 (*fn)(void))
// Switches from the tiny 288-byte DTCM IRQ stack to our 4 KB EWRAM menu stack.
arm_func qm_callOnMenuStack
    mov r12, sp
    ldr sp,= gQuickMenuStackEnd
    push {r12, lr}
    blx r0
    pop {r12, lr}
    mov sp, r12
    bx lr

// [[noreturn]] void qm_trampolineSoftReset(void)
// Exits IRQ mode cleanly back to SYS mode with fresh stacks and restarts GBA VM.
arm_func qm_trampolineSoftReset
    msr cpsr_c, #0xD2           // IRQ mode, I=1 F=1
    ldr sp,= 0x03008000
    msr cpsr_c, #0xD1           // FIQ mode, I=1 F=1
    ldr sp,= dtcmStackEnd
    msr cpsr_c, #0xD3           // SVC mode, I=1 F=1
    ldr sp,= dtcmStackEnd
    msr cpsr_c, #0xDF           // SYS mode, I=1 F=1
    ldr sp,= dtcmStackEnd
    b gbaRunnerSoftReset

.pool
.end
