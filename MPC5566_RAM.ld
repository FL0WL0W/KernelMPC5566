ENTRY(_start)

__E39_LAYOUT = DEFINED(E39_RAM_LAYOUT);
__HEAP_SIZE = __E39_LAYOUT ? 0x67E0 : 24000;
__STACK_SIZE = __E39_LAYOUT ? 24K : 16000;

MEMORY
{
    SRAM_CODE  (rwx) : ORIGIN = __E39_LAYOUT ? 0x40008000 : 0x40014000,
                       LENGTH = __E39_LAYOUT ? 44K : 48K
    SRAM_HEAP  (rw)  : ORIGIN = __E39_LAYOUT ? 0x40000000 : 0x40008000,
                       LENGTH = __HEAP_SIZE
    SRAM_STACK (rw)  : ORIGIN = (__E39_LAYOUT ? 0x40019000 : 0x40014000) - __STACK_SIZE,
                       LENGTH = __STACK_SIZE
}

/* E78 initializes its contiguous runtime region. Keep E39's heap below
   the stock CAN/session state and its stack below the warm-entry work area. */
__ECC_RAM_START = __E39_LAYOUT ? ORIGIN(SRAM_STACK) : ORIGIN(SRAM_HEAP);
__ECC_RAM_END = ORIGIN(SRAM_STACK) + LENGTH(SRAM_STACK);
__ECC_HEAP_START = __E39_LAYOUT ? ORIGIN(SRAM_HEAP) : 0;
__ECC_HEAP_END = __ECC_HEAP_START + (__E39_LAYOUT ? LENGTH(SRAM_HEAP) : 0);

SECTIONS
{
    .startup : ALIGN(4)
    {
        KEEP(*(.startup))
    } > SRAM_CODE

    .text : ALIGN(4)
    {
        *(.text .text.* .text_booke)
        . = ALIGN(16);
        KEEP(*(.ivor_handlers .ivor_handlers.*))
    } > SRAM_CODE

    .preinit_array : ALIGN(4)
    {
        __preinit_array_start = .;
        KEEP(*(.preinit_array .preinit_array.*))
        __preinit_array_end = .;
    } > SRAM_CODE

    .init_array : ALIGN(4)
    {
        __init_array_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
    } > SRAM_CODE

    .rodata : ALIGN(4)
    {
        *(.rodata .rodata.* .sdata2 .sdata2.*)
    } > SRAM_CODE

    .data : ALIGN(4)
    {
        *(.data .data.* .sdata .sdata.*)
        /* Include the final ECC doubleword in the downloaded image. */
        . = ALIGN(8);
        __IMAGE_END = .;
    } > SRAM_CODE

    .bss (NOLOAD) : ALIGN(16)
    {
        __BSS_START = .;
        *(.bss .bss.* .sbss .sbss.* .sbss2 .sbss2.*)
        *(COMMON)
        . = ALIGN(8);
        __BSS_END = .;
    } > SRAM_CODE
    __BSS_SIZE = __BSS_END - __BSS_START;

    .heap (NOLOAD) : ALIGN(16)
    {
        __HEAP = .;
        . += __HEAP_SIZE;
        __HEAP_END = .;
    } > SRAM_HEAP

    .stack (NOLOAD) :
    {
        _stack_end = .;
        . += __STACK_SIZE;
        __SP_INIT = .;
    } > SRAM_STACK

    /* Startup runs constructors explicitly; the kernel never tears down. */
    /DISCARD/ :
    {
        *(.init .init.* .fini .fini.* .fini_array .fini_array.*)
        *(.eh_frame .eh_frame.* .eh_frame_hdr)
        *(.comment .note.GNU-stack)
    }
}

ASSERT(__HEAP_END <= _stack_end || __SP_INIT <= __HEAP, "Heap overlaps stack")
ASSERT(_start == ORIGIN(SRAM_CODE), "Entry point must match the RAM loader address")

ASSERT((__ECC_RAM_START & 7) == 0 && (__ECC_RAM_END & 7) == 0,
       "ECC runtime RAM must be doubleword aligned")
ASSERT((__BSS_START & 7) == 0 && (__BSS_END & 7) == 0,
       "ECC BSS must be doubleword aligned")
ASSERT(__IMAGE_END <= __BSS_START, "ECC BSS overlaps downloaded data")
ASSERT(__BSS_END <= ORIGIN(SRAM_CODE) + LENGTH(SRAM_CODE), "BSS exceeds code RAM")
ASSERT(__ECC_RAM_END <= ORIGIN(SRAM_CODE) || __BSS_END <= __ECC_RAM_START,
       "ECC runtime RAM overlaps downloaded code or BSS")
ASSERT((__ECC_HEAP_START & 7) == 0 && (__ECC_HEAP_END & 7) == 0,
       "ECC heap RAM must be doubleword aligned")
ASSERT(!__E39_LAYOUT || __ECC_HEAP_END <= ORIGIN(SRAM_CODE), "ECC heap overlaps E39 code")
