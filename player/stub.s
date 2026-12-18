/*
 * Key trampoline. The patch replaces "r0 = r6 + 8; call 0x6000dee" in the
 * stock key scanner (0x60016ba) with "goto key_hook". r6 + 8 is the
 * struct key_event the scanner has just filled in. When player_key takes the
 * event, Divoom's handling is skipped; before the player runs, the stock
 * code goes on as before.
 */
	.text
	.globl key_hook
key_hook:
	r0 = r6 + 8
	call player_key
	if (r0 != 0) goto 1f
	goto key_skip
1:
	r0 = r6 + 8
	call divoom_key_remap
	goto key_resume
