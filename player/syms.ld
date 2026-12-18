/* Stock firmware v316086 addresses (virtual, app.bin offset + 0x6000100). */
fopen = 0x6154de8;
fread = 0x6154e78;
fseek = 0x6154eb8;
fclose = 0x6154f0a;
zalloc = 0x6152be2;
malloc = 0x6152da2;
free = 0x6152d56;
os_time_dly = 0x1383e0;
timer_get_ms = 0x6185520;
app_audio_set_volume = 0x602219e;
app_audio_get_volume = 0x6022388;
dvol_open = 0x13f634;          /* audio_dig_vol_open(cfg), RAM code */
dvol_set = 0x13f6f8;           /* (dvol, channel mask, level 0..max) */
dvol_close = 0x13f84a;         /* frees the handle */
stream_del_entry = 0x142ecc;   /* audio_stream_del_entry(entry) */
lcd_cmd = 0x602c158;
lcd_data = 0x602c170;
gpio_out_reg = 0x618577c;
lcd_dma_send = 0x602c1c8;
lcd_dma_done = 0x61863e4;
lcd_dma_clear = 0x61863f2;
lcd_cs = 0x602c130;
backlight_on = 0x60252e6;
file_app_create = 0x619935e;
file_app_open = 0x6199436;
file_app_stop = 0x602782c;
file_app_evt = 0x6199ca0;
power_on_pic_over = 0x60679d2;
divoom_power_off = 0x60661fa;
soft_poweroff = 0x602938e;
hci_connectable_control = 0x614210c;
hci_discoverable_control = 0x614b55e;
ble_adv_enable = 0x6002340;
divoom_key_remap = 0x6000dee;
divoom_malloc = 0x600139c;     /* Divoom allocator, type 2 heap: (size, func, line) */
set_brightness = 0x6000f1a;    /* backlight PWM, percent; applies once backlight_on has set its flag */
saved_brightness = 0x6077164;  /* Divoom setting: screen brightness */
imd_wait = 0x6002a98;          /* Divoom LCD driver (normal boot): wait until idle */
imd_area = 0x600332a;          /* (x0, x1, y0, y1) */
imd_draw = 0x60031f8;          /* (buf): starts the transfer */
wdt_clear = 0x6001824;         /* unlock 0xF2A804, set bit 16 of 0xF2A800 */
os_taskq_accept = 0x13906e;    /* (argc, argv) non-blocking; 13 = got one */
key_resume = 0x60016c0;
key_skip = 0x6001700;

/*
 * Where the player goes: code that only Divoom's display state machine can
 * reach. The patch makes that machine return at once (0x6049a22), so these
 * functions never run again. Found by a reference scan of v316086: no call,
 * branch or stored pointer from live code lands inside them. mkplayer.py
 * checks each region's bytes against v316086 before writing.
 */
MEMORY
{
	MAIN  (rx) : ORIGIN = 0x6049a28, LENGTH = 0x604a9ee - 0x6049a28  /* the state machine, after its new "r0 = 0; rts" */
	RODAT (rx) : ORIGIN = 0x606ce40, LENGTH = 0x606d194 - 0x606ce40
	PRE   (rx) : ORIGIN = 0x6049968, LENGTH = 0x6049a22 - 0x6049968
	S1    (rx) : ORIGIN = 0x6047c7e, LENGTH = 0x6047d7a - 0x6047c7e
	S2    (rx) : ORIGIN = 0x6047952, LENGTH = 0x6047a4a - 0x6047952
	S3    (rx) : ORIGIN = 0x606e3ea, LENGTH = 0x606e4d4 - 0x606e3ea
	S4    (rx) : ORIGIN = 0x6049802, LENGTH = 0x60498e2 - 0x6049802
	S5    (rx) : ORIGIN = 0x606d378, LENGTH = 0x606d44c - 0x606d378
	S6    (rx) : ORIGIN = 0x60486f2, LENGTH = 0x6048780 - 0x60486f2
	/* LVGL-only code, dead once the ui task stops before its loop; only
	 * referenced from the old display machine (MAIN) */
	N1    (rx) : ORIGIN = 0x606c44e, LENGTH = 0x606c4ce - 0x606c44e
	N2    (rx) : ORIGIN = 0x606d7d2, LENGTH = 0x606d852 - 0x606d7d2
	N3    (rx) : ORIGIN = 0x602d8ec, LENGTH = 0x602d95c - 0x602d8ec
}

SECTIONS
{
	.t_pre : { *(.text.message) *(.text.center) } > PRE
	.t_s1 : { *(.text.housekeeping) *(.text.scat) *(.text.skip_to) } > S1
	.t_s2 : { *(.text.video_open) *(.text.read_frame) *(.text.now) } > S2
	.t_s3 : { *(.text.text) *(.text.a_len) *(.text.knob) } > S3
	.t_s4 : { *(.text.fill) *(.text.a_read) *(.text.text_w) *(.text.raw_push) } > S4
	.t_s5 : { *(.text.player_key) *(.text.play_pos) *(.text.backbuf) *(.text.num) } > S5
	.t_s6 : { *(.text.audio_stop) *(.text.video_close) *(.text.touch_osd) *(.text.osd_wanted) *(.text.lcd_wait) } > S6
	.t_n1 : { *(.text.ep_count) *(.text.ep_video) *(.text.nap) } > N1
	.t_n2 : { *(.text.wait_ms) *(.text.show) *(.text.lcd_send) } > N2
	.t_n3 : { *(.text.a_seek) *(.text.set_volume) } > N3
	.r_main : {
		*(.rodata .rodata.*)
		*(.rodata.str*)
		*(.data.rel.ro .data.rel.ro.*)
		. = ALIGN(2);
		*(.text.a_evt) *(.text.clock_str)          /* code: the region has room left over */
	} > RODAT
	.text : {
		*(.text.player_main)
		*(.text .text.*)
	} > MAIN
	.data : { *(.data .data.* .sdata .sdata.*) } > MAIN
	.bss : { *(.bss .bss.* .sbss .sbss.* COMMON) } > MAIN
	/DISCARD/ : { *(.comment) *(.note*) }
}
ASSERT(SIZEOF(.data) == 0, "the player cannot have writable globals: they would sit in flash")
ASSERT(SIZEOF(.bss) == 0, "the player cannot have writable globals: they would sit in flash")
