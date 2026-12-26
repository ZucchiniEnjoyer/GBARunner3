.text
.thumb

.global swi_sleep
.type swi_sleep, %function
swi_sleep:
    swi #7
    bx lr

.global swi_changeSoundBias
.type swi_changeSoundBias, %function
swi_changeSoundBias:
    swi #8
    bx lr
