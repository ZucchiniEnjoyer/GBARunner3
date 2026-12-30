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

// [[noreturn]] void qm_jumpToArm9Bootstub(void (*arm9Reboot)(void))
// Tears down ARM9 caches/MPU/TCMs, enables High Vectors (0xFFFF0000), and jumps to bootstub.
arm_func qm_jumpToArm9Bootstub
    msr cpsr_c, #0xDF           // SYS mode, IRQ & FIQ disabled
    mov r4, r0                  // preserve arm9Reboot pointer

    // Stop interrupts, DMAs, and timers on ARM9
    mov r1, #0x04000000
    mov r2, #0
    str r2, [r1, #0x208]        // REG_IME = 0
    str r2, [r1, #0x210]        // REG_IE = 0
    mvn r3, #0
    str r3, [r1, #0x214]        // REG_IF = ~0
    str r2, [r1, #0x0B8]        // DMA0CNT = 0
    str r2, [r1, #0x0C4]        // DMA1CNT = 0
    str r2, [r1, #0x0D0]        // DMA2CNT = 0
    str r2, [r1, #0x0DC]        // DMA3CNT = 0
    add r3, r1, #0x100
    strh r2, [r3, #0x02]        // TM0CNT_H = 0
    strh r2, [r3, #0x06]        // TM1CNT_H = 0
    strh r2, [r3, #0x0A]        // TM2CNT_H = 0
    strh r2, [r3, #0x0E]        // TM3CNT_H = 0

    // Restore NTR WRAM mapping to ARM7 (REG_WRAMCNT = 3) and reset EXMEMCNT RAM priority
    add r3, r1, #0x200
    mov r5, #3
    strb r5, [r3, #0x47]        // REG_WRAMCNT = MEM_NTR_WRAM_ARM7 (both banks)
    ldrh r5, [r3, #0x04]        // REG_EXMEMCNT
    bic r5, r5, #0x8000         // Main memory priority back to ARM9 default
    strh r5, [r3, #0x04]

    // Reset IPC_SYNC outgoing bits to 0 and enable/clear send FIFO for bootstub 0x0C04000C
    add r3, r1, #0x180
    strh r2, [r3, #0x00]        // REG_IPC_SYNC = 0
    ldr r5,= 0xC008
    strh r5, [r3, #0x04]        // REG_IPC_FIFO_CR = Enable | Clear Error | Clear Send FIFO

    // Blank screens and ensure LCD + 2D engines are powered for loader
    str r2, [r1, #0x000]        // REG_DISPCNT = 0
    strh r2, [r1, #0x06C]       // REG_MASTER_BRIGHT = 0
    add r3, r1, #0x1000
    str r2, [r3, #0x000]        // REG_DISPCNT_SUB = 0
    strh r2, [r3, #0x06C]       // REG_MASTER_BRIGHT_SUB = 0
    add r1, r1, #0x300
    ldr r3,= 0x820F
    strh r3, [r1, #0x04]        // REG_POWCNT = LCD + 2D A/B + Display Swap

    // Switch stack to safe Main RAM (GBA EWRAM) before disabling DTCM
    ldr sp,= 0x02008000

    // Clean and invalidate entire ARM946E-S 4KB Data Cache (4 ways x 32 sets)
    mov r1, #0
1:
    mov r2, #0
2:
    orr r3, r1, r2
    mcr p15, 0, r3, c7, c14, 2
    add r2, r2, #0x20
    cmp r2, #0x400
    bne 2b
    add r1, r1, #0x40000000
    cmp r1, #0
    bne 1b

    mov r2, #0
    mcr p15, 0, r2, c7, c10, 4  // drain write buffer
    mcr p15, 0, r2, c7, c5, 0   // invalidate I-Cache

    // Disable MPU, D-Cache, I-Cache, ITCM, DTCM; enable High Vectors (0xFFFF0000)
    ldr r0,= 0x00002078
    mcr p15, 0, r0, c1, c0, 0
    nop
    nop

    bx r4

.pool
.end
