/*
 * The player, TOOVII.BIN (player.c): linked to run where the loader puts it,
 * in the RAM of LVGL's second draw buffer (0x119B86..0x123B86), which nothing
 * uses once the loader has the ui task. The file's 32-byte header sits at
 * 0x119B90 and the code follows it; the last 4096 bytes of the buffer are
 * the player's scratch space (toovii.h).
 */
INCLUDE stock.ld

MEMORY
{
	RAM (rwx) : ORIGIN = 0x119B90 + 32, LENGTH = 0x8FF0 - 32
}

SECTIONS
{
	.text : {
		__body = .;
		*(.text.player_main)
		*(.text .text.*)
		. = ALIGN(4);
		*(.rodata .rodata.*)
		*(.rodata.str*)
		*(.data.rel.ro .data.rel.ro.*)
		. = ALIGN(4);
	} > RAM
	.data : { *(.data .data.* .sdata .sdata.*) } > RAM
	.bss : { *(.bss .bss.* .sbss .sbss.* COMMON) } > RAM
	/DISCARD/ : { *(.comment) *(.note*) }
}
ASSERT(__body == ORIGIN(RAM), "the code must start right after the header: the loader puts it there")
ASSERT(SIZEOF(.data) == 0, "the player keeps its state in memory it allocates, not in globals")
ASSERT(SIZEOF(.bss) == 0, "the player keeps its state in memory it allocates, not in globals")
