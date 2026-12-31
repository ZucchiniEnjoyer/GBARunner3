.text

// Advances a 16.16 fixed-point GBA timer by gbaTicks and returns the number of
// 16-bit overflows within this audio sample period.
// u16 gbat_updateTimerAsm(vu16* pCounterHi, u16 reload, u32 gbaTicks)
.global gbat_updateTimerAsm
gbat_updateTimerAsm:
    push    r0

    mov     a0l, r0             // r0 = pCounterHi
    set     0x80, mod0          // logical shift mode BEFORE shifting a1/a0/b0 (avoids saturation & sign-ext)
    shfi    a1, a1, +24         // isolate low 16 bits of reload into bits [39:24]
    shfi    a1, a1, -8          // a1 = (u40)reload << 16 with a1e = 0
    shfi    b0, b0, +8          // clear guard bits of b0 (gbaTicks)
    shfi    b0, b0, -8
    mov     [arrn0+ars0], a0    // a0 = *pCounter (big-endian word pair: counterHi, counterLo)
    shfi    a0, a0, +8          // clear guard bits of a0
    shfi    a0, a0, -8
    add     b0, a0              // count = counter + gbaTicks
    clr     b0, always          // oldTop = 0
loop:
    shfi    a0, b1, -32         // newTop = count >> 32
    cmp     b0, b1
    br      finish, eq
    mov     b1, b0              // oldTop = newTop
    add     a1, a0              // count += reload << 16
    br      loop, always
finish:
    mov     a0, [arrn0+ars0]    // *pCounter = counter
    mov     b1l, a0l            // return overflow count
    rst     0x80, mod0

    pop     r0
    ret     always
