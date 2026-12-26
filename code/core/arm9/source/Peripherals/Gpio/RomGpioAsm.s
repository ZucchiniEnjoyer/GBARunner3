.section ".itcm", "ax"
.altmacro

#include "AsmMacros.inc"

arm_func memu_load8RomGpio
    sub r10, r8, #0x08000000
    sub r10, r10, #0xC4
    cmp r10, #6
    bhs memu_load8Rom
    ldr r11,= gRomGpioReadEnabled
    ldrb r11, [r11]
    cmp r11, #0
    beq memu_load8Rom
    push {r0-r3, lr}
    mov r0, r8
    ldr r12,= gpio_read8
    blx r12
    mov r9, r0
    pop {r0-r3, pc}

arm_func memu_load16RomGpio
    sub r10, r8, #0x08000000
    sub r10, r10, #0xC4
    cmp r10, #6
    bhs memu_load16Rom
    ldr r11,= gRomGpioReadEnabled
    ldrb r11, [r11]
    cmp r11, #0
    beq memu_load16Rom
    push {r0-r3, lr}
    mov r0, r8
    ldr r12,= gpio_read16
    blx r12
    mov r9, r0
    pop {r0-r3, pc}

arm_func memu_load32RomGpio
    sub r10, r8, #0x08000000
    sub r10, r10, #0xC4
    cmp r10, #6
    bhs memu_load32Rom
    ldr r11,= gRomGpioReadEnabled
    ldrb r11, [r11]
    cmp r11, #0
    beq memu_load32Rom
    push {r0-r3, lr}
    mov r0, r8
    ldr r12,= gpio_read32
    blx r12
    mov r9, r0
    pop {r0-r3, pc}

arm_func memu_store8RomGpio
    sub r10, r8, #0x08000000
    sub r10, r10, #0xC4
    cmp r10, #6
    bxhs lr
    push {r0-r3, lr}
    mov r0, r8
    mov r1, r9
    ldr r12,= gpio_write8
    blx r12
    pop {r0-r3, pc}

arm_func memu_store16RomGpio
    sub r10, r8, #0x08000000
    sub r10, r10, #0xC4
    cmp r10, #6
    bxhs lr
    push {r0-r3, lr}
    mov r0, r8
    mov r1, r9
    ldr r12,= gpio_write16
    blx r12
    pop {r0-r3, pc}

arm_func memu_store32RomGpio
    sub r10, r8, #0x08000000
    sub r10, r10, #0xC4
    cmp r10, #6
    bxhs lr
    push {r0-r3, lr}
    mov r0, r8
    mov r1, r9
    ldr r12,= gpio_write32
    blx r12
    pop {r0-r3, pc}
