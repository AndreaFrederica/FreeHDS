ENTRY(boot_reset)
MEMORY {
 FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 6K  /* the last 2 KiB belong to the boot state page */
 RAM (rw) : ORIGIN = 0x20000000, LENGTH = 0xfff0
}
SECTIONS {
 .vectors : { KEEP(*(.vectors)) } > FLASH
 .text : { *(.text* .slow.text* .rodata*) } > FLASH
 .data : { *(.data*) } > RAM AT > FLASH
 ASSERT(SIZEOF(.data)==0, "stage0 needs data initialization")
 .bss (NOLOAD) : { _sbss = .; *(.bss* COMMON) . = ALIGN(4); _ebss = .; } > RAM
 ASSERT(_ebss < 0x2000d000, "stage0 stack")
}
