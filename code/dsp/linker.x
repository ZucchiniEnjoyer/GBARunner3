OUTPUT_FORMAT("elf32-teak", "elf32-teak", "elf32-teak")
OUTPUT_ARCH(teak)

ENTRY(_start)

SECTIONS
{
    . = 0x0;

    .text : ALIGN(4)
    {
        *(.text.start) *(.text*);
        . = ALIGN(4);
    }

    /*
     * Teak has separate 64-kiloword code and data address spaces.
     * Byte addresses >= 0x10000000 map to DSP Data RAM (teaktool computes
     * word address as (sh_addr & 0xFFFF) >> 1).
     */
    . = 0x10000000;

    /* Stack occupies word addresses 0x0000..0x04FF (2560 bytes) */
    . += 0x500 * 2;

    /* Place .data first so gDspIpc (.data.ipc) stays fixed at word 0x0500 */
    .data : AT(SIZEOF(.text)) ALIGN(4)
    {
        *(.data.ipc) *(.data*);
        . = ALIGN(4);
    }

    .rodata : AT(SIZEOF(.text) + SIZEOF(.data)) ALIGN(4)
    {
        *(.rodata*);
        . = ALIGN(4);
    }

    .bss : AT(SIZEOF(.text) + SIZEOF(.data) + SIZEOF(.rodata)) ALIGN(8)
    {
        __bss_start = .;
        *(.bss* COMMON);
        . = ALIGN(8);
        __bss_end = .;
    }

    . = ALIGN(4);
}
