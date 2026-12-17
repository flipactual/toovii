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
key_resume = 0x60016c0;
key_skip = 0x6001700;

/* The player goes over Divoom's GIF player and game screens, which the
   patch leaves unreachable. */
CAVE_START = 0x606c870;    /* 16-aligned, as the linker places .text */
CAVE_END = 0x6070022;

SECTIONS
{
	. = CAVE_START;
	.text : {
		*(.text.player_main)
		*(.text .text.*)
		*(.rodata .rodata.*)
		*(.data.rel.ro .data.rel.ro.*)
	}
	.data : { *(.data .data.* .sdata .sdata.*) }
	.bss : { *(.bss .bss.* .sbss .sbss.* COMMON) }
	/DISCARD/ : { *(.comment) *(.note*) }
}
ASSERT(SIZEOF(.data) == 0, "the player cannot have writable globals: they would sit in flash")
ASSERT(SIZEOF(.bss) == 0, "the player cannot have writable globals: they would sit in flash")
ASSERT(CAVE_START + SIZEOF(.text) <= CAVE_END, "the player does not fit in the cave")
