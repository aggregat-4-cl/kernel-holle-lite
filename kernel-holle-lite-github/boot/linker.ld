/* Kernel HOLLE Lite linker script
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 *
 * The image lives below 1 MiB so the complete 8 MiB arena
 * [0x00100000, 0x00900000) stays available to the compact Hölle VM,
 * its demand-paged cluster SRAMs and the Zero-Touch boot stack.
 */
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)
ENTRY(_start)

SECTIONS
{
    . = 0x00010000;
    _kernel_start = .;

    .text ALIGN(4096) : {
        _text_start = .;
        KEEP(*(.multiboot))
        *(.text .text.*)
        _text_end = .;
    }

    .rodata ALIGN(4096) : {
        _rodata_start = .;
        *(.rodata .rodata.*)
        _rodata_end = .;
    }

    .data ALIGN(4096) : {
        _data_start = .;
        *(.data .data.*)
    }

    __bss_start = .;
    .bss ALIGN(4096) (NOLOAD) : {
        *(COMMON)
        *(.bss .bss.*)
    }
    __bss_end = .;
    _kernel_end = .;

    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
        *(.gcc_except_table*)
    }

    ASSERT(_kernel_end < 0x0009F000, "kernel overlaps boot stack")
    ASSERT(_kernel_end <= 0x00100000, "kernel overlaps physical arena")
}
