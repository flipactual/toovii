/*
 * The loader: the part of the player that stays in flash (loader.c, stub.s).
 *
 * It goes where Divoom's display state machine was. The patch makes that
 * machine return at once (0x6049a22), so the code after it never runs
 * again; a reference scan of v316086 found no call, branch or stored pointer
 * from live code into it. mkplayer.py checks the bytes against v316086
 * before writing.
 */
INCLUDE stock.ld

MEMORY
{
	MAIN  (rx) : ORIGIN = 0x6049a28, LENGTH = 0x604a9ee - 0x6049a28  /* the state machine, after its new "r0 = 0; rts" */
	RODAT (rx) : ORIGIN = 0x606ce40, LENGTH = 0x606d194 - 0x606ce40
}

SECTIONS
{
	.text : {
		*(.text.loader_main)
		*(.text .text.*)
		*(.rodata.big_*)           /* no room for it in RODAT */
	} > MAIN
	.r_main : {
		*(.rodata .rodata.*)
		*(.rodata.str*)
		*(.data.rel.ro .data.rel.ro.*)
	} > RODAT
	.data : { *(.data .data.* .sdata .sdata.*) } > MAIN
	.bss : { *(.bss .bss.* .sbss .sbss.* COMMON) } > MAIN
	/DISCARD/ : { *(.comment) *(.note*) }
}
ASSERT(SIZEOF(.data) == 0, "the loader cannot have writable globals: they would sit in flash")
ASSERT(SIZEOF(.bss) == 0, "the loader cannot have writable globals: they would sit in flash")
