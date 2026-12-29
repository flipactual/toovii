/*
 * Toovii loader: the part of the player that stays in the speaker's flash.
 *
 * It runs in place of Divoom's screen task (the patch sends the ui task here
 * once it has set up the LCD driver), reads TOOVII.BIN from the card into
 * the RAM that LVGL's second draw buffer used to take, checks it, and runs
 * it. After that a new player is a file copied to the card: nothing is
 * flashed again.
 *
 * Without a good TOOVII.BIN it says so on the screen and waits for a card
 * that has one; it never goes back to anything of Divoom's.
 *
 * The loader also keeps the two things stock code calls directly: player_key
 * (every key event, through key_hook in stub.s) and lim_hook (the stock
 * start-up sets where code may run in RAM; the patch widens that to take in
 * the player).
 */
#define LOADER      /* icons.h: only the few icons these screens have */
#include "toovii.h"

/* Called from the stock key scanner for every key event, through the
 * trampoline in stub.s. Returns 0 to keep the event from Divoom. */
int player_key(struct key_event *e)
{
	struct keyq *c = CTX_SLOT;
	u8 h, n;
	if (!c || c->magic != MAGIC)
		return 1;
	h = c->kh;
	n = (h + 1) & 15;
	if (n != c->kt) {
		c->kq[h] = ((u32)e->type << 16) | ((u32)(e->event & 0xff) << 8) | (e->value & 0xff);
		c->kh = n;
	}
	return 0;
}

#ifndef HOST
/*
 * Stock debug_init (0x6020e28, run by each CPU core at start-up) lets code
 * run in three places only: the mask ROM, the flash image, and the RAM code
 * copied from flash (0x136340..0x144340, "pc_limit1"). The patch makes its
 * call at 0x6020eb2 come here, so that range starts at the player's code.
 */
void lim_hook(u32 low, u32 high)
{
	(void)low;
	pc_limit1((u32)CODE_BASE, high);
}

/*
 * The last reset was the watchdog's, an exception's or an assert's: the
 * three kinds stock itself counts as a crash (0x61878e0 asks for 8 and 20;
 * 21 is the assert). The reasons are read once at start-up (0x6189316, from
 * main at 0x6021114), long before this task runs.
 */
static s32 crashed(void)
{
	return is_reset_source(8) ? 8 : is_reset_source(20) ? 20 : is_reset_source(21) ? 21 : 0;
}

/*
 * Takes the limit off: the pair stock itself writes to all three ranges
 * before it hands over to an update (0x60017a0: 0 and 0x7FFFFFFF). pc_limit1
 * writes this core's registers (0xFFE224 and 0xFFE220 + 0x800 * core,
 * 0x136c96); the other core's are written straight.
 */
static void lim_open(void)
{
	u32 n;
	pc_limit1(0, 0x7FFFFFFF);
	for (n = 0; n < 2; n++) {
		*(volatile u32 *)(0xFFE224 + n * 0x800) = 0;
		*(volatile u32 *)(0xFFE220 + n * 0x800) = 0x7FFFFFFF;
	}
}
#else
s32 host_crashed(void);
void host_lim_open(void);
#define crashed host_crashed
#define lim_open host_lim_open
#endif

static void say(const char *icon, const char *big, const char *l1, const char *l2, const char *hint)
{
	u8 *fb = SCREEN_BUF;
	imd_wait();
	panel(fb, icon, big, l1, l2, hint);
	imd_area(0, W - 1, 0, H - 1);
	imd_draw(fb);
}

/* What the screen task must keep doing while it waits: see housekeeping in
 * player.c. Returns 1 when the Back button was held to switch off, 2 when
 * the joystick was pressed (however the key scanner tells it: once, twice,
 * held) or any key clicked. */
static s32 idle(struct keyq *k, u32 bright, u32 ticks)
{
	u32 msg[32];
	s32 off = 0;
	/* Bluetooth cannot be switched on in this firmware (mkplayer.py); it
	 * is told to stay off all the same, but not in the first three
	 * seconds and then once in two: each of the two HCI calls posts to the
	 * controller's task (0x61646b8) and tries again for as long as that
	 * queue is full, so they are not sent in a row. Before the stack is up
	 * the post fails with another answer and is dropped; the BLE call
	 * gives up at 0x61404b0. */
	if ((s32)(timer_get_ms() - k->bt_ms) >= BT_OFF_MS) {
		k->bt_ms = timer_get_ms();
		hci_discoverable_control(0);
		hci_connectable_control(0);
		ble_adv_enable(0);
	}
	while (ticks--) {
		wdt_clear();
		while (os_taskq_accept(32, msg) == 13)
			;
		if (BL_LEVEL != bright) {
			backlight_on();
			set_brightness(bright);
		}
		/* no "poweroff.mp3" from Divoom's task when the battery is flat
		 * (0x60672ec; see housekeeping in player.c) */
		if (VOICE_CFG)
			VOICE_CFG[VOICE_PCT] = 0;
		while (k->kt != k->kh) {
			u32 q = k->kq[k->kt];
			k->kt = (k->kt + 1) & 15;
			/* the power button held; the knob's press held is not it */
			if (q >> 16 == K_IO && ((q >> 8) & 0xff) == E_LONG && (q & 0xff) == 1)
				off = 1;
			else if (!off && (((q >> 8) & 0xff) == E_CLICK ||
			                  (q >> 16 == K_AD && (q & 0xff) == 4 && ((q >> 8) & 0xff) != E_UP)))
				off = 2;
		}
		os_time_dly(1);
	}
	return off;
}

/* 1: TOOVII.BIN is in RAM and good. 0: no card, or no such file. -1: bad. */
static s32 load(struct bin_hdr *h)
{
	void *f = fopen(BIN_PATH, "r");
	u8 *p = CODE_BASE + sizeof *h, extra;
	u32 got = 0;
	s32 ok = -1;
	if (!f)
		return 0;
	if (fread(f, h, sizeof *h) == (int)sizeof *h && h->magic == BIN_MAGIC && h->abi == BIN_ABI &&
	    h->base == BIN_BASE && h->size && h->size == ~h->not_size &&
	    h->size <= CODE_MAX - sizeof *h && h->entry < h->size && !(h->entry & 1)) {
		while (got < h->size) {
			u32 want = h->size - got;
			int n = fread(f, p + got, want > 4096 ? 4096 : want);
			wdt_clear();
			if (n <= 0)
				break;
			got += n;
		}
		/* all of it, nothing after it, and the sum right */
		if (got == h->size && fread(f, &extra, 1) <= 0 && fnv1a(p, got, FNV_START) == h->sum)
			ok = 1;
	}
	fclose(f);
	return ok;
}

void loader_main(void *arg)
{
	struct keyq k;
	struct bin_hdr h;
	u32 bl, t0, i;
	s32 r, shown = 0, held;
	for (i = 0; i < sizeof k; i++)
		((u8 *)&k)[i] = 0;
	/* Divoom's display code, now switched off, used to set the backlight
	 * level; backlight_on alone re-applies a level that was never set. */
	backlight_on();
	bl = saved_brightness();
	if (bl < 10 || bl > 100)
		bl = 60;
	set_brightness(bl);
	fill(SCREEN_BUF, 0, 0, W, H, C_BLACK);
	imd_wait();
	imd_area(0, W - 1, 0, H - 1);
	imd_draw(SCREEN_BUF);
	k.magic = MAGIC;
	CTX_SLOT = &k;
	power_on_pic_over();    /* let Divoom's main task finish booting */
	t0 = timer_get_ms();
	k.bt_ms = t0 + 3000 - BT_OFF_MS;    /* the first time: three seconds from now */
	/*
	 * After a crash the player is not started again by itself: a player
	 * that cannot run would otherwise reset the speaker for ever. A press
	 * tries once more, with the limit on where code may run taken off, in
	 * case that limit is what stopped it.
	 */
	held = crashed();
	for (;;) {
		r = load(&h);
		if (r > 0 && held) {
			/* which kind of reset it was, for whoever is asked about it */
			say(0, "Stopped", "The player crashed", held == 8 ? "Code W" : held == 20 ? "Code E" : "Code A",
			    "\t" I_JOY " Press: Try again\n" I_BACK " Hold: Power off");
			/* a key within two minutes, or off: the battery is not
			 * spent on this screen */
			for (i = 0, r = 0; i < 600 && !r; i++) {
				r = idle(&k, bl, 20);
				if (r == 1 && timer_get_ms() - t0 <= 5000)
					r = 0;
			}
			if (r != 2)
				goto off;
			held = 0;
			shown = 2;
			arg = (void *)ARG_OPEN;
			lim_open();
			continue;           /* read again: the card may be another by now */
		}
		if (r > 0) {
			void (*run)(void *) = (void (*)(void *))BIN_ENTRY(&h);
			CTX_SLOT = 0;
			imd_wait();
			run(arg);       /* does not come back */
		}
		if (r < 0) {
			say(I_CARD, "Bad file", "Copy TOOVII.BIN again", 0, I_BACK " Hold: Power off");
			shown = -1;
			/* until that card is taken out */
			do {
				void *f;
				if (idle(&k, bl, 50) == 1 && timer_get_ms() - t0 > 5000)
					goto off;
				f = fopen(BIN_PATH, "r");
				if (!f)
					break;
				fclose(f);
			} while (1);
		}
		/* the card can take a moment to mount after power-on */
		if (shown != 1 && (shown || timer_get_ms() - t0 > 2500)) {
			say(I_CARD, "Insert card", "With TOOVII.BIN on it", 0, I_BACK " Hold: Power off");
			shown = 1;
		}
		if (idle(&k, bl, 50) == 1 && timer_get_ms() - t0 > 5000)
			goto off;
	}
off:
	say(I_POWER, 0, 0, 0, 0);
	imd_wait();
	divoom_power_off();     /* Divoom's own power-off, as its menu does */
	idle(&k, bl, 500);
	soft_poweroff(0);       /* only if that did not happen */
	for (;;)
		idle(&k, bl, 100);
}
