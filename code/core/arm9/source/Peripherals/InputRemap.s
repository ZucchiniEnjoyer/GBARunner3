.section ".data", "aw"
.balign 4

.global emu_inputState
emu_inputState:
.global emu_inputRemapActive
emu_inputRemapActive:
    .byte 0
.global emu_turboActiveNow
emu_turboActiveNow:
    .byte 0
.global emu_arm7KeyXy
emu_arm7KeyXy:
    .hword 0x00FF
.global emu_frameCounter
emu_frameCounter:
    .word 0
.global emu_turboHalfPeriod
emu_turboHalfPeriod:
    .word 3
.global emu_turboCounter
emu_turboCounter:
    .word 3
.global emu_inputNormalMap
emu_inputNormalMap:
    .hword 0x0001, 0x0002, 0x0004, 0x0008, 0x0010, 0x0020, 0x0040, 0x0080, 0x0100, 0x0200, 0x0000, 0x0000
.global emu_inputTurboMap
emu_inputTurboMap:
    .space 24
.global emu_keyCntReverseMap
emu_keyCntReverseMap:
    .hword 0x0001, 0x0002, 0x0004, 0x0008, 0x0010, 0x0020, 0x0040, 0x0080, 0x0100, 0x0200

.section ".itcm", "ax"
.altmacro

#include "AsmMacros.inc"

// Entry: r8 = 0x04000130 (preserved)
// Returns: r9 = remapped 10-bit active-low GBA KEYINPUT
// Preserves: r0-r8, sp, lr
arm_func emu_regKeyInputLoad16Remapped
    push {r0, r1, r2}
    ldr r11,= emu_inputState
    ldrh r10, [r8]                  // DS REG_KEYINPUT (active-low bits 0..9)
    ldrh r12, [r11, #2]             // emu_arm7KeyXy (active-low bit 0=X, bit 1=Y)

    mvn r10, r10
    mov r10, r10, lsl #22
    mov r10, r10, lsr #22           // r10 = (~REG_KEYINPUT) & 0x3FF

    eor r12, r12, #3
    and r12, r12, #3                // r12 = active-high X (bit 0) and Y (bit 1)
    orr r10, r10, r12, lsl #10      // r10 = 12-bit active-high DS buttons

    mov r9, #0
    cmp r10, #0
    beq 2f

    ldrb r0, [r11, #1]              // emu_turboActiveNow (0 or 1)
    add r1, r11, #16                // &emu_inputNormalMap[0]
1:
    movs r10, r10, lsr #1
    bcc 3f
    ldrh r2, [r1]                   // normal GBA button mask
    orr r9, r9, r2
    cmp r0, #0
    ldrneh r2, [r1, #24]            // turbo GBA button mask
    orrne r9, r9, r2
3:
    add r1, r1, #2
    cmp r10, #0
    bne 1b
2:
    mvn r9, r9
    mov r9, r9, lsl #22
    mov r9, r9, lsr #22             // r9 = (~gbaPressed) & 0x3FF
    pop {r0, r1, r2}
    bx lr

arm_func emu_regKeyInputKeyControlLoad32Impl
    push {lr}
    bl emu_regKeyInputLoad16
    ldr r11,= (emu_ioRegisters + 2)
    sub r10, r8, #0x04000000
    ldrh r10, [r11, r10]            // key control
    orr r9, r9, r10, lsl #16
    pop {pc}

arm_func emu_regKeyControlStore16Impl
    ldr r11,= (emu_ioRegisters - 0x04000000)
    orr r10, r8, #2
    bic r9, r9, #0x3C00
    strh r9, [r11, r10]

    ldr r12,= emu_inputRemapActive
    ldrb r12, [r12]
    cmp r12, #0
    beq 2f

    push {r0, r1, r2}
    mov r0, r9, lsl #22
    mov r0, r0, lsr #22             // r0 = gbaKeyCnt & 0x3FF
    mov r1, #0
    cmp r0, #0
    beq 3f
    ldr r11,= emu_keyCntReverseMap
1:
    movs r0, r0, lsr #1
    ldrcsh r2, [r11]
    orrcs r1, r1, r2
    add r11, r11, #2
    cmp r0, #0
    bne 1b
    cmp r1, #0
    moveq r1, r9, lsl #22
    moveq r1, r1, lsr #22           // fallback if button only mapped to X/Y
3:
    and r12, r9, #0xC000
    orr r1, r1, r12
    strh r1, [r10]
    pop {r0, r1, r2}
    b 4f

2:
    strh r9, [r10]

4:
    // interrupt
    ldr r12,= vm_hwIrqMask
    ldr r11, [r12]
    tst r9, #(1 << 14)
    biceq r11, r11, #(1 << 12)
    orrne r11, r11, #(1 << 12)
    str r11, [r12]

    bx lr
