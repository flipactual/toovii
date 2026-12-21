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
/* the folder scan, as Divoom's song list (0x605249e) uses it on the card */
fscan = 0x6155436;             /* (path, arguments, depth): the scan, 0 when the folder is not there */
fscan_release = 0x61551bc;
fselect = 0x61554e6;           /* (scan, 5 = by number, n from 1): an open file */
fget_name = 0x615520a;         /* (file, buffer, length) */
fget_path = 0x6155618;         /* (file, scan, 2048-byte buffer) */
pc_limit1 = 0x136c96;          /* (low, high): the RAM range code may run in, RAM code */
