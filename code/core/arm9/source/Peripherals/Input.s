.section ".itcm", "ax"
.altmacro

#include "AsmMacros.inc"

arm_func emu_regKeyInputLoad16
    ldr r11,= emu_inputRemapActive
    ldrb r11, [r11]
    cmp r11, #0
    bne emu_regKeyInputLoad16Remapped
    ldrh r9, [r8]
    bx lr

arm_func emu_regKeyInputKeyControlLoad32
    b emu_regKeyInputKeyControlLoad32Impl

arm_func emu_regKeyInputKeyControlStore32
    mov r9, r9, lsr #16
arm_func emu_regKeyControlStore16
    b emu_regKeyControlStore16Impl
