/*
 * Toovii player: a standalone microSD video player for the Divoom Tiivoo-2.
 *
 * This file is TOOVII.BIN. The loader in the speaker's flash (loader.c) runs
 * in place of Divoom's screen task inside the stock firmware, reads this
 * program from the card into RAM and starts it at player_main. Divoom's
 * display state machine is switched off by the patch, so nothing else
 * draws: no boot logo, clock, menus or pop-ups. The player owns the 160x128
 * screen and every key, and plays sound through the stock MP3 decoder.
 *
 * Card layout, made by hand in Finder or by tools/toovii-add:
 *   TOOVII.BIN                         this program
 *   VIDEOS/<Show>/<Episode>.tvv        one folder per show; header, raw
 *                                      160x128 RGB565 frames, CBR MP3
 * There is no list file: the shows are the folders and the episodes are the
 * .tvv files in them (season folders inside a show are read too), each
 * sorted by name with numbers in order.
 *
 * Build: player/build.sh (needs the Jieli pi32v2 toolchain). The same file
 * builds on a Mac with -DHOST for the offline test in player/host/.
 */
#include "toovii.h"

#define VDIR "storage/sd1/C/VIDEOS"
#define SCAN_ARGS "-tTVV -sn -r"    /* .tvv files, in the card's order, folders inside folders too */
#define SCAN_DEPTH 9
#define LIB_BYTES 32768             /* names and the list of videos: about 600 */
#define LIB_SMALL 12288
#define MAX_SHOWS 200
#define NAME_MAX 127
#define CHUNK 4096
#define VOL_MAX 16
#define VOL_START (VOL_MAX / 4)   /* highest level at power-on */
#define OSD_MS 2500

enum {
	A_NONE, A_UP, A_DOWN, A_LEFT, A_RIGHT, A_OK, A_BACK,
	A_NEXT, A_PREV, A_VOLDN, A_MUTE, A_VOLUP, A_POWER   /* knob(): down, mute, up in a row */
};

/* Video file header, little-endian, 512 bytes on disk (first 128 used). */
struct tvv {
	u32 magic;
	u16 w, h;
	u32 fps_milli;      /* frames per 1000 seconds */
	u32 nframes;
	u32 frame_off;
	u32 frame_size;
	u32 audio_off;
	u32 audio_size;
	u32 afr_bytes;      /* bytes per MP3 frame (CBR, no padding) */
	u32 afr_us;         /* microseconds per MP3 frame */
	u32 duration_ms;
	u32 audio_delay_ms; /* video waits this long for the sound to start */
	u32 reserved[4];
	char title[64];
};

/* What the MP3 decoder reads through: the audio part of a .TVV file. */
struct ahdl { void *f; u32 base, size, pos, fpos; volatile u32 first_ms; };
struct aops {
	int (*read)(struct ahdl *h, void *buf, u32 len);
	int (*seek)(struct ahdl *h, int off, int orig);
	int (*len)(struct ahdl *h);
};

/* A video: its number in the folder scan, and where its show's name and its
 * own are in the library block. */
struct ep { u16 num, show, name, spare; };

/* What dvol_open copies (16 bytes), and what a decoder hands its event
 * callback while it builds its stream (event 10). */
struct dvol_cfg { u8 level, max, channels, fade; u16 fade_points, fade_step; const u16 *gains; u32 wide; };
struct stream_list { void **entry; u16 n, max; };

struct ctx {
	struct keyq k;          /* first: the loader's player_key fills it */
	u32 lastk;              /* last raw key; a change redraws the menu */
	u8 *fb;                 /* the screen buffer; there is one */
	u8 dma;
	u32 start_ms;
	u32 house_ms;
	u32 bt_ms;
	u8 bt_n;
	s32 vol;
	u8 mute;                /* the knob's press: level 0 until it is pressed or turned */
	/* library: names grow up from the start of lib, videos down from its end */
	void *fs;               /* the open scan of VIDEOS; videos are opened through it */
	u8 *lib;
	u32 lib_size, lib_used;
	s32 nv;
	u16 sfirst[MAX_SHOWS + 1];  /* each show's first video; they are sorted */
	s32 ns;
	s32 shw;                  /* the show on the shelf */
	s32 sel;                  /* the episode within it */
	s32 top;
	u32 vol_until;            /* the menu shows the volume until then */
	/* playback */
	void *vf;
	u16 cur;                /* scan number of the open video */
	struct tvv hd;
	void *afd;
	void *af;               /* the decoder's own handle on the video, for its sound */
	void *dvol;             /* the volume stage of the sound that is open */
	struct ahdl ah;
	volatile u8 a_end;
	volatile u8 a_err;      /* 1 decoder not created, 7 decoder failed to start */
	u8 bright;              /* backlight percent we keep */
	u8 paused;
	u32 clk_ms;         /* wall time at which clk_pos was true */
	u32 clk_pos;        /* playback position at clk_ms */
	u32 delay_ms;
	u32 pause_pos;
	s32 shown, loaded;
	u32 osd_until;
	u8 osd_drawn;
};
#define EP(c, i) (((struct ep *)((c)->lib + (c)->lib_size))[-1 - (i)])
#define STR(c, off) ((char *)(c)->lib + (off))

static u32 now(void) { return timer_get_ms(); }
/* The ui task fed the watchdog on every pass of its loop; nothing else feeds
 * it often enough once LVGL is gone, so the player feeds it whenever it waits
 * and on every pass of its loops (housekeeping). Missing this reset the
 * speaker a few seconds into each video. */
static void nap(void)
{
	wdt_clear();
	os_time_dly(1);
}

static void sleep_ms(u32 ms)
{
	u32 t = now();
	while (now() - t < ms)
		nap();
}

static char *scat(char *d, const char *s)
{
	while (*s)
		*d++ = *s++;
	*d = 0;
	return d;
}

static void zero(void *p, u32 n)
{
	u8 *b = p;
	while (n--)
		*b++ = 0;
}

/* ---------- screen ---------- */

static void lcd_wait(struct ctx *c)
{
	if (!c->dma)
		return;
	imd_wait();
	c->dma = 0;
}

/* Whole screen, then the frame; the caller waits for the last one. */
static void lcd_send(u8 *buf)
{
	imd_wait();
	imd_area(0, W - 1, 0, H - 1);
	imd_draw(buf);
}

/* The buffer to draw in, once the last frame has left it. */
static u8 *backbuf(struct ctx *c)
{
	lcd_wait(c);
	return c->fb;
}

static void show(struct ctx *c)
{
	lcd_wait(c);
	lcd_send(c->fb);
	c->dma = 1;
}

/*
 * Draws s in lines of at most n characters, 10 px apart, broken at spaces,
 * at most max lines. Returns the number of lines; with fb 0 it only counts.
 */
static s32 wrap(u8 *fb, s32 x, s32 y, const char *s, u16 col, s32 n, s32 max)
{
	s32 lines = 0;
	while (*s && lines < max) {
		s32 cut = (s32)slen(s), i;
		if (cut > n) {
			cut = n;
			for (i = n; i > 0; i--)
				if (s[i] == ' ') {
					cut = i;
					break;
				}
		}
		if (fb)
			text(fb, x, y + lines * 10, s, col, 1, cut);
		lines++;
		s += cut;
		while (*s == ' ')
			s++;
	}
	return lines;
}

static void message(struct ctx *c, const char *big, const char *l1, const char *l2)
{
	u8 *fb = backbuf(c);
	fill(fb, 0, 0, W, H, C_BLACK);
	center(fb, 40, big, C_WHITE, 2);
	if (l1)
		center(fb, 72, l1, C_GREY, 1);
	if (l2)
		center(fb, 84, l2, C_GREY, 1);
	show(c);
}

static char *num(char *d, u32 v, u32 digits)
{
	char t[10];
	u32 n = 0;
	do { t[n++] = '0' + v % 10; v /= 10; } while (v || n < digits);
	while (n)
		*d++ = t[--n];
	*d = 0;
	return d;
}

static char *clock_str(char *d, u32 ms)
{
	u32 s = ms / 1000;
	d = num(d, s / 60, 2);
	*d++ = ':';
	return num(d, s % 60, 2);
}

/* ---------- keys ---------- */

static s32 key_action(u32 k)
{
	u32 type = k >> 16, ev = (k >> 8) & 0xff, val = k & 0xff;
	if (type == K_RDEC)
		return val == 0 ? A_VOLUP : A_VOLDN;
	if (type == K_IO) {
		if (ev == E_LONG)
			return A_POWER;
		if (val == 0) {
			if (ev == E_CLICK) return A_MUTE;   /* the knob's press; opens things in the menus */
			if (ev == E_DOUBLE) return A_NEXT;
			if (ev == E_TRIPLE) return A_PREV;
		} else if (ev == E_CLICK) {
			return A_BACK;
		}
		return A_NONE;
	}
	if (type == K_AD) {
		if (ev == E_LONG || ev == E_UP)
			return A_NONE;
		if (ev == E_HOLD && val > 3)
			return A_NONE;
		switch (val) {
		/* Divoom's own key table (0x60d2d60 + 9876) maps AD 0/2 to its
		 * up/down messages 1/2 and AD 1/3 to 0x5f/0x60, which its sliders
		 * use as minus/plus (0x606b184), so 1 is left and 3 is right. */
		case 0: return A_UP;
		case 1: return A_LEFT;
		case 2: return A_DOWN;
		case 3: return A_RIGHT;
		case 4: return A_OK;
		default: return A_BACK;
		}
	}
	return A_NONE;
}

static void power_off(struct ctx *c);

static s32 next_action(struct ctx *c)
{
	while (c->k.kt != c->k.kh) {
		u32 k = c->k.kq[c->k.kt];
		s32 a;
		c->k.kt = (c->k.kt + 1) & 15;
		a = key_action(k);
		c->lastk = k | 0x80000000;
		if (a == A_POWER) {
			/* the hold that switched the speaker on is not a power-off */
			if (now() - c->start_ms > 5000)
				power_off(c);
			continue;
		}
		if (a != A_NONE)
			return a;
	}
	return A_NONE;
}

/* ---------- housekeeping: Bluetooth off, no idle power-off ---------- */

static void bt_off(void)
{
	hci_discoverable_control(0);
	hci_connectable_control(0);
	ble_adv_enable(0);
}

static void housekeeping(struct ctx *c)
{
	u32 t = now();
	u32 up = t - c->start_ms;
	u32 msg[32];
	wdt_clear();
	/* Divoom still posts UI updates to this task's queue: take them so the
	 * queue never fills and blocks whoever posts. */
	while (os_taskq_accept(32, msg) == 13)
		;
	/* Divoom's main task dims the screen to 0 after boot (its display code,
	 * switched off, would have turned it back up). Keep it at our level. */
	if (BL_LEVEL != c->bright) {
		backlight_on();
		set_brightness(c->bright);
	}
	if (t - c->house_ms >= 1000) {
		u32 *idle = IDLE_STATE;
		c->house_ms = t;
		if (idle)
			idle[3] = 0;    /* Divoom's idle auto-off counter */
	}
	/* Divoom turns Bluetooth on during boot; keep switching it off. */
	if (up > 3000 && t - c->bt_ms >= (c->bt_n < 4 ? 2000 : 10000)) {
		c->bt_ms = t;
		c->bt_n++;
		bt_off();
	}
}

static void wait_ms(struct ctx *c, u32 ms)
{
	u32 t = now();
	while (now() - t < ms) {
		housekeeping(c);
		nap();
	}
}

/* ---------- sound ---------- */

static int a_read(struct ahdl *h, void *buf, u32 len)
{
	int n;
	if (!h->first_ms)
		h->first_ms = now() | 1;
	if (h->pos >= h->size)
		return 0;
	if (len > h->size - h->pos)
		len = h->size - h->pos;
	if (h->fpos != h->pos)
		fseek(h->f, h->base + h->pos, 0);
	n = fread(h->f, buf, len);
	if (n > 0) {
		h->pos += n;
		h->fpos = h->pos;
	} else {
		h->fpos = 0xffffffff;
		n = 0;
	}
	return n;
}

static int a_seek(struct ahdl *h, int off, int orig)
{
	s32 p = off;
	if (orig == 1)
		p += h->pos;
	else if (orig == 2)
		p += h->size;
	if (p < 0)
		p = 0;
	if ((u32)p > h->size)
		p = h->size;
	h->pos = p;
	return 0;
}

static int a_len(struct ahdl *h) { return h->size; }

static const struct aops audio_ops = { a_read, a_seek, a_len };

/* Starts silent (level 0) and fades to whatever set_volume asks for. */
static const struct dvol_cfg dvol_cfg = { 0, VOL_MAX, 2, 1, 5, 10, VOL_TABLE, 0 };

/*
 * The decoder's events (audio_dec_app_start 0x6199706, _close 0x619907e):
 * 10 = building the stream: param lists its stages, decoder first, and the
 *      mixer is added after whatever we append. Divoom's own decoders put a
 *      volume stage there (0x6199f94); the stock callback for this kind of
 *      decoder (0x6199ca0) does not, so the sound would play at full scale.
 *  8 = the stream is about to be closed: take our stage out and free it.
 *  7 = start failed (the stream, if any, is already gone), 9 = end of data:
 *      stop is ours, not the decoder's.
 */
static int a_evt(void *priv, int ev, int *param)
{
	struct ctx *c = (struct ctx *)CTX_SLOT;
	void *d = c->dvol;
	if (ev == 10) {
		struct stream_list *s = (struct stream_list *)param;
		if (d && s->n < s->max)
			s->entry[s->n++] = DVOL_ENTRY(d);
		return 0;
	}
	if (ev == 7 || ev == 8) {
		c->dvol = 0;
		if (d && ev == 8)
			stream_del_entry(DVOL_ENTRY(d));
		dvol_close(d);
	}
	if (ev == 7 || ev == 9) {
		c->a_end = 1;
		if (ev == 7)
			c->a_err = 7;
		return 0;
	}
	return file_app_evt(priv, ev, param);
}

static void audio_stop(struct ctx *c)
{
	if (c->afd) {
		file_app_stop(c->afd);
		c->afd = 0;
	}
	if (c->af) {
		fclose(c->af);
		c->af = 0;
	}
}

/* Starts the sound at pos_ms, rounded down to an MP3 frame. Returns that position. */
static u32 audio_start(struct ctx *c, u32 pos_ms)
{
	struct tvv *hd = &c->hd;
	u32 fus8 = hd->afr_us / 8, idx;
	DECP dec;
	void *fd, *d, *af;
	audio_stop(c);
	c->a_end = 1;
	c->a_err = 0;
	if (!hd->audio_size || !hd->afr_bytes || !fus8)
		return pos_ms;
	idx = pos_ms * 125 / fus8;
	pos_ms = idx * fus8 / 125;
	if (idx * hd->afr_bytes >= hd->audio_size)
		return pos_ms;
	/* No volume stage, no sound: without one it would play at full scale. */
	d = dvol_open(&dvol_cfg);
	/*
	 * The stock decoder opens a file by its path (0x619935e). A video is
	 * opened through the folder scan instead, since its name can hold
	 * anything, so the decoder is given the one file that is on the card
	 * for certain, and reads the sound through a handle of ours (it only
	 * ever reads through the ops set below).
	 */
	af = d ? fselect(c->fs, FSEL_BY_NUMBER, c->cur) : 0;
	fd = af ? file_app_create(BIN_PATH, 1) : 0;
	if (!fd) {
		if (af)
			fclose(af);
		dvol_close(d);
		c->a_err = 1;
		return pos_ms;
	}
	c->dvol = d;
	dvol_set(d, 0xffff, c->mute ? 0 : c->vol);
	c->af = af;
	c->ah.f = af;
	/* The decoder asks for its data by address, counting from 0
	 * (mp3_input_data, 0x60e90b8, through the seek op), so what it is
	 * given as the file is the sound from this place on. */
	c->ah.base = hd->audio_off + idx * hd->afr_bytes;
	c->ah.size = hd->audio_size - idx * hd->afr_bytes;
	c->ah.pos = 0;
	c->ah.fpos = 0xffffffff;
	c->ah.first_ms = 0;
	/* find the place now, not in the decoder's first read after the clock
	 * has started: the sound is at the end of a file that can be over 1 GB */
	if (!fseek(c->ah.f, c->ah.base, 0))
		c->ah.fpos = 0;
	FD_FLAG(fd) = 1;                          /* Divoom's "music" audio state, not "tone" (0x60593e0) */
	dec = FD_DEC(fd);
	DEC_TYPE(dec) = 1;                        /* MP3 */
	DEC_EVT(dec) = (void *)a_evt;
	DEC_HDL(dec) = &c->ah;
	DEC_OPS(dec) = &audio_ops;
	c->a_end = 0;
	c->afd = fd;
	file_app_open(fd);
	return pos_ms;
}

/*
 * How loud the sound is. Divoom's firmware leaves the DAC at a fixed gain and
 * gives every decoder its own digital volume stage, which
 * app_audio_set_volume finds by name ("music...", "tone...") in a list
 * (0x13f7ac). Our decoder has none of its own, so the player adds one
 * (audio_start, a_evt) and sets it here, with Divoom's music volume curve.
 * app_audio_set_volume is still called so that Divoom keeps the level for
 * the next power-on; it does not change what is heard.
 */
static void set_volume(struct ctx *c, s32 v)
{
	if (v < 0) v = 0;
	if (v > VOL_MAX) v = VOL_MAX;
	c->vol = v;
	if (c->dvol)
		dvol_set(c->dvol, 0xffff, c->mute ? 0 : v);
	app_audio_set_volume(1, v, 0);
}

/* ---------- library ---------- */

static int video_open(struct ctx *c, s32 i);
static void video_close(struct ctx *c);
static int read_frame(struct ctx *c, s32 f, u8 *buf);
static void housekeeping(struct ctx *c);

static void lib_free(struct ctx *c)
{
	video_close(c);
	if (c->fs)
		fscan_release(c->fs);
	c->fs = 0;
	c->nv = 0;
	c->ns = 0;
}

/*
 * One character of a name as the font can draw it. Names are never changed
 * beyond this: small letters become capitals, a few characters become the
 * ASCII one they look like, and anything else becomes '?'.
 */
static u8 glyph(u32 u)
{
	/* U+00C0..U+00DF, and with 32 more the small ones */
	static const char latin[] = "AAAAAAACEEEEIIIIDNOOOOOXOUUUUYTS";
	if (u >= 0xFF01 && u <= 0xFF5E)
		u -= 0xFEE0;                    /* full-width forms */
	if (u >= 'a' && u <= 'z')
		u -= 32;
	if (u >= 32 && u < 127)
		return (u8)u;
	if (u == 0xF7)
		return '/';
	if (u == 0xFF)
		return 'Y';
	if (u >= 0xE0 && u <= 0xFE)
		u -= 32;
	if (u >= 0xC0 && u <= 0xDF)
		return latin[u - 0xC0];
	if (u == 0x2018 || u == 0x2019 || u == 0x2032)
		return '\'';
	if (u == 0x201C || u == 0x201D || u == 0x2033)
		return '"';
	if (u >= 0x2010 && u <= 0x2015)
		return '-';
	if (u == 0x2026)
		return '.';
	if (u == 0xA0)
		return ' ';
	return '?';
}

/*
 * Reads one name as the stock file code writes them (fget_name 0x615a258,
 * fget_path 0x615a352): "\U" and then UTF-16 up to a 16-bit '/' or 0 for a
 * long name, plain bytes up to '/' or 0 for a short one. The name goes to
 * out in the font's characters. Returns where the next name starts, or 0
 * after the last.
 */
static const u8 *name_in(const u8 *p, char *out)
{
	s32 n = 0, wide = p[0] == '\\' && p[1] == 'U';
	u32 u;
	if (wide)
		p += 2;
	for (;;) {
		u = *p++;
		if (wide)
			u |= (u32)*p++ << 8;
		if (!u || u == '/')
			break;
		if (!wide && u >= 128)
			u = 0xFFFD;                 /* a short name in some code page */
		if (u >= 0xD800 && u < 0xDC00 && wide && (p[1] & 0xFC) == 0xDC)
			p += 2;                     /* two units, one character */
		if (n < NAME_MAX)
			out[n++] = (char)glyph(u);
	}
	out[n] = 0;
	return u ? p : 0;
}

static s32 same(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == *b;
}

static s32 digit(char ch) { return ch >= '0' && ch <= '9'; }

/* Orders names with their numbers in order: "EP 2" before "EP 10". */
static s32 natcmp(const char *a, const char *b)
{
	for (;;) {
		if (digit(*a) && digit(*b)) {
			s32 d = 0;
			while (*a == '0' && digit(a[1]))
				a++;
			while (*b == '0' && digit(b[1]))
				b++;
			while (digit(*a) && digit(*b)) {
				if (!d)
					d = *a - *b;
				a++, b++;
			}
			if (digit(*a))
				return 1;
			if (digit(*b))
				return -1;
			if (d)
				return d;
			continue;
		}
		if (*a != *b)
			return (s32)(u8)*a - (s32)(u8)*b;
		if (!*a)
			return 0;
		a++, b++;
	}
}

/* Puts a name in the library block; 0 when it is full. */
static u32 lib_str(struct ctx *c, const char *s)
{
	u32 n = slen(s) + 1, at = c->lib_used, i;
	if (at + n + ((u32)c->nv + 1) * sizeof(struct ep) > c->lib_size)
		return 0;
	for (i = 0; i < n; i++)
		c->lib[at + i] = (u8)s[i];
	c->lib_used = at + n;
	return at;
}

/* One video of the scan: its show is the folder it is in, its name the file's. */
static void lib_add(struct ctx *c, u32 num)
{
	u8 *path = SCRATCH, *raw = SCRATCH + 2048;
	char name[NAME_MAX + 1], shw[NAME_MAX + 1];
	const u8 *p;
	u32 i, so, no;
	s32 n;
	void *f = fselect(c->fs, FSEL_BY_NUMBER, (int)num);
	if (!f)
		return;
	for (i = 0; i < SCRATCH_SIZE; i++)
		SCRATCH[i] = 0;
	/* stock fget_name mangles a long name of under 7 characters (it takes
	 * "\U" and 12 bytes for a short name, 0x615a274): ask for the short
	 * name then, which for so few characters is the same in capitals */
	n = fget_name(f, raw, 1024);
	if (n < 16 && raw[0] == '\\' && raw[1] == 'U') {
		for (i = 0; i < 32; i++)
			raw[i] = 0;
		fget_name(f, raw, 13);
	}
	/* the folders from VIDEOS down to the file, for the file the scan is at */
	fget_path(f, c->fs, path);
	fclose(f);
	name_in(raw, name);
	if (!name[0] || name[0] == '.')
		return;                     /* macOS leaves "._name" files beside the real ones */
	for (i = slen(name); i > 0 && name[i] != '.'; i--)
		;
	if (i > 0)
		name[i] = 0;                /* without ".TVV" */
	p = path + (path[0] == '/');
	p = name_in(p, shw);
	if (p && same(shw, "VIDEOS")) {
		char sub[NAME_MAX + 1];
		name_in(p, sub);
		if (sub[0])
			for (i = 0; i <= NAME_MAX; i++)
				shw[i] = sub[i];
	}
	if (shw[0] == '.')
		return;
	if (!shw[0]) {
		/* a video in VIDEOS itself is a show of one */
		so = no = lib_str(c, name);
	} else {
		/* "SHOW - S01E02 - TITLE" in the folder SHOW: the list has the
		 * show's name above it already */
		const char *e = name;
		u32 k = slen(shw);
		for (i = 0; i < k && name[i] == shw[i]; i++)
			;
		if (i == k && name[k] == ' ' && name[k + 1] == '-' && name[k + 2] == ' ' && name[k + 3])
			e = name + k + 3;
		so = c->nv && same(STR(c, EP(c, c->nv - 1).show), shw) ? EP(c, c->nv - 1).show : lib_str(c, shw);
		no = so ? lib_str(c, e) : 0;
	}
	if (!so || !no)
		return;                     /* the block is full: the rest is left out */
	EP(c, c->nv).num = (u16)num;
	EP(c, c->nv).show = (u16)so;
	EP(c, c->nv).name = (u16)no;
	c->nv++;
}

static s32 ep_before(struct ctx *c, struct ep *a, struct ep *b)
{
	s32 d = natcmp(STR(c, a->show), STR(c, b->show));
	if (!d)
		d = natcmp(STR(c, a->name), STR(c, b->name));
	return d < 0 || (!d && a->num < b->num);
}

/*
 * Reads the card: -1 when there is none, else the number of videos.
 * The stock scan (fscan 0x6155436) lists every .tvv under VIDEOS in the
 * card's own order; each is opened by its number in that list, never by a
 * path. The scan stays open until the card goes or is read again.
 */
static s32 lib_load(struct ctx *c)
{
	void *f;
	s32 i, j, total;
	lib_free(c);
	c->lib_used = 1;                /* offset 0 means "none" */
	c->sel = 0;
	c->top = 0;
	c->fs = fscan(VDIR, SCAN_ARGS, SCAN_DEPTH);
	if (!c->fs) {
		/* no VIDEOS folder, or no card at all? */
		f = fopen(BIN_PATH, "r");
		if (!f)
			return -1;
		fclose(f);
		return 0;
	}
	total = FS_COUNT(c->fs);
	if (total > 40)
		message(c, "READING", "THE CARD", 0);
	for (i = 1; i <= total; i++) {
		housekeeping(c);
		lib_add(c, (u32)i);
	}
	/* shows by name, and each show's episodes by name */
	for (i = 1; i < c->nv; i++) {
		struct ep e = EP(c, i);
		for (j = i; j > 0 && ep_before(c, &e, &EP(c, j - 1)); j--)
			EP(c, j) = EP(c, j - 1);
		EP(c, j) = e;
		if (!(i & 31))
			housekeeping(c);
	}
	for (i = 0; i < c->nv; i++) {
		if (i && same(STR(c, EP(c, i).show), STR(c, EP(c, i - 1).show)))
			continue;
		if (c->ns == MAX_SHOWS) {
			c->nv = i;
			break;
		}
		c->sfirst[c->ns++] = (u16)i;
	}
	c->sfirst[c->ns] = (u16)c->nv;
	if (c->shw >= c->ns)
		c->shw = 0;
	if (!c->nv)
		lib_free(c);
	return c->nv;
}

/* Episodes of the show on the shelf: how many, and which video the k-th is. */
static s32 ep_count(struct ctx *c)
{
	return c->sfirst[c->shw + 1] - c->sfirst[c->shw];
}

static s32 ep_video(struct ctx *c, s32 k)
{
	return c->sfirst[c->shw] + k;
}

static const char *show_name(struct ctx *c, s32 show)
{
	return STR(c, EP(c, c->sfirst[show]).show);
}

/* Shows: a shelf of stills, the one in the middle named in a band at the
 * bottom. Episodes: the selected episode's still across the top half, the
 * list below. */
#define SHELF_Y 17
static s32 still(struct ctx *c, s32 v, u8 *fb)
{
	s32 ok = 0;
	if (video_open(c, v)) {
		ok = read_frame(c, (s32)c->hd.nframes / 8, fb);
		video_close(c);
	}
	if (!ok)
		fill(fb, 0, 0, W, H, C_BAR);
	return ok;
}

static void corner(struct ctx *c, u8 *fb, s32 y, s32 pos, s32 n, u16 col)
{
	char t[12], *e;
	if ((s32)(c->vol_until - now()) > 0) {      /* the knob just moved */
		e = scat(t, "\x03");
		num(e, c->vol, 1);
		col = C_ACCENT;
	} else {
		e = num(t, pos + 1, 1);
		*e++ = '/';
		num(e, n, 1);
	}
	text(fb, W - 5 - text_w(t, 1), y, t, col, 1, 0);
}

/*
 * A show's still, halved to 80x64, with its left edge at x0 (clipped to the
 * screen); the neighbours (dim) at half brightness. The frame comes off the
 * card twelve rows at a time through the scratch space, since the screen
 * buffer is the only one.
 */
#define BAND 12
static void card(struct ctx *c, u8 *fb, s32 show, s32 x0, s32 dim)
{
	u16 *d = (u16 *)fb, *s = (u16 *)SCRATCH;
	s32 x, y = 0, r;
	if (!video_open(c, c->sfirst[show]))
		return;
	if (!fseek(c->vf, c->hd.frame_off + (c->hd.nframes / 8) * FRAME, 0))
		while (y < H) {
			s32 rows = H - y < BAND ? H - y : BAND;
			if (fread(c->vf, s, rows * W * 2) != rows * W * 2)
				break;
			for (r = 0; r < rows; r += 2)
				for (x = 0; x < 80; x++) {
					u16 p = s[r * W + x * 2];
					if (x0 + x < 0 || x0 + x >= W)
						continue;
					if (dim)        /* big-endian RGB565: halve each channel */
						p = BE((BE(p) >> 1) & 0x7bef);
					d[((y + r) / 2 + SHELF_Y) * W + x0 + x] = p;
				}
			y += rows;
		}
	video_close(c);
}

static void draw_shelf(struct ctx *c)
{
	u8 *fb = backbuf(c);
	const char *name = show_name(c, c->shw);
	char t[16], *e;
	s32 n = ep_count(c), k, y;
	fill(fb, 0, 0, W, H, C_BLACK);
	fill(fb, 39, SHELF_Y - 1, 82, 66, C_ACCENT);
	fill(fb, 40, SHELF_Y, 80, 64, C_BAR);
	if (c->ns > 1)
		for (k = -1; k <= 1; k += 2)
			card(c, fb, (c->shw + k + c->ns) % c->ns, 40 + k * 84, 1);
	card(c, fb, c->shw, 40, 0);
	/* the name in full: up to three lines of 25 */
	y = wrap(0, 0, 0, name, 0, 25, 3) > 2 ? H - 46 : H - 40;
	fill(fb, 0, y, W, H - y, C_BAR);
	fill(fb, 0, y, W, 1, C_DIM);
	wrap(fb, 5, y + (wrap(0, 0, 0, name, 0, 25, 3) == 1 ? 6 : 3), name, C_WHITE, 25, 3);
	e = num(t, n, 1);
	scat(e, n == 1 ? " VIDEO" : " EPISODES");
	text(fb, 5, H - 12, t, C_GREY, 1, 0);
	corner(c, fb, H - 12, c->shw, c->ns, C_GREY);
	show(c);
}

/*
 * The list: a line each, cut at 25 characters, except the selected episode,
 * whose name is shown in full on as many lines as it needs (up to five,
 * which is the whole list).
 */
#define B_TOP 66
#define B_ROW 15
#define B_CHARS 25
static s32 row_h(struct ctx *c, s32 k)
{
	if (k != c->sel)
		return B_ROW;
	return B_ROW - 10 + 10 * wrap(0, 0, 0, STR(c, EP(c, ep_video(c, k)).name), 0, B_CHARS, 5);
}

static void draw_list(struct ctx *c)
{
	u8 *fb = backbuf(c);
	const char *name = show_name(c, c->shw);
	s32 i, k, y, n = ep_count(c), bar;
	if (c->sel < c->top)
		c->top = c->sel;
	while (B_TOP + (c->sel - c->top) * B_ROW + row_h(c, c->sel) > H)
		c->top++;
	/* the middle of the frame (rows 38..88) under the title bar */
	if (still(c, ep_video(c, c->sel), fb))
		for (i = 0; i < 51 * W * 2; i++)
			fb[i + 13 * W * 2] = fb[i + 38 * W * 2];
	bar = wrap(0, 0, 0, name, 0, 19, 2) > 1 ? 23 : 13;
	fill(fb, 0, 0, W, bar, C_BAR);
	fill(fb, 0, 64, W, H - 64, C_BLACK);
	fill(fb, 0, 64, W, 1, C_DIM);
	wrap(fb, 4, 3, name, C_ACCENT, 19, 2);
	for (k = c->top, y = B_TOP; k < n && y + row_h(c, k) <= H; y += row_h(c, k), k++) {
		const char *t = STR(c, EP(c, ep_video(c, k)).name);
		if (k == c->sel) {
			fill(fb, 0, y, W, row_h(c, k) - 1, C_SEL);
			fill(fb, 0, y, 2, row_h(c, k) - 1, C_MARK);
			wrap(fb, 5, y + 4, t, C_WHITE, B_CHARS, 5);
		} else {
			text(fb, 5, y + 4, t, C_GREY, 1, B_CHARS);
		}
	}
	corner(c, fb, 3, c->sel, n, C_GREY);
	show(c);
}

/* ---------- playback ---------- */

static u32 play_pos(struct ctx *c)
{
	u32 t, el;
	if (c->paused)
		return c->pause_pos;
	t = now();
	el = t - c->clk_ms;
	el = el > c->delay_ms ? el - c->delay_ms : 0;
	return c->clk_pos + el;
}

static void begin_at(struct ctx *c, u32 pos)
{
	if (pos >= c->hd.duration_ms)
		pos = c->hd.duration_ms ? c->hd.duration_ms - 1 : 0;
	pos = audio_start(c, pos);
	c->clk_pos = pos;
	c->clk_ms = now();
	c->delay_ms = c->afd ? c->hd.audio_delay_ms : 0;
	c->paused = 0;
}

static s32 frame_at(struct ctx *c, u32 ms)
{
	u32 f = ms / 1000 * c->hd.fps_milli / 1000 + (ms % 1000) * c->hd.fps_milli / 1000000;
	return (s32)f;
}

static int read_frame(struct ctx *c, s32 f, u8 *buf)
{
	u32 got = 0;
	/* stock fseek gives 0, or 137/150 (and -19) when it did not move */
	if (fseek(c->vf, c->hd.frame_off + (u32)f * FRAME, 0))
		return 0;
	while (got < FRAME) {
		int n = fread(c->vf, buf + got, CHUNK);
		if (n <= 0)
			return 0;
		got += n;
	}
	return 1;
}

static void draw_osd(struct ctx *c, u8 *fb)
{
	char t[24], *e;
	u32 pos = play_pos(c), dur = c->hd.duration_ms;
	s32 x, w;
	fill(fb, 0, H - 18, W, 18, C_BAR);
	/* progress bar */
	w = dur ? (s32)((pos / 100) * (W - 8) / (dur / 100 + 1)) : 0;
	fill(fb, 4, H - 17, W - 8, 2, C_DIM);
	fill(fb, 4, H - 17, w, 2, C_ACCENT);
	text(fb, 4, H - 11, c->paused ? "\x02" : "\x01", C_WHITE, 1, 0);
	e = clock_str(t, pos);
	e = scat(e, " / ");
	clock_str(e, dur);
	text(fb, 14, H - 11, t, C_WHITE, 1, 0);
	if (c->a_err || c->mute) {
		const char *m = c->a_err ? "NO SOUND" : "MUTE";
		x = W - 4 - text_w(m, 1);
		text(fb, x, H - 11, m, C_ACCENT, 1, 0);
		return;
	}
	e = num(t, c->vol, 1);
	x = W - 4 - text_w(t, 1);
	text(fb, x, H - 11, t, C_WHITE, 1, 0);
	text(fb, x - 8, H - 11, "\x03", C_GREY, 1, 0);
}

static void touch_osd(struct ctx *c) { c->osd_until = now() + OSD_MS; }

static u8 osd_wanted(struct ctx *c)
{
	return c->paused || c->a_err || (s32)(c->osd_until - now()) > 0;
}

/* Shows frame f (reading it if needed) with the on-screen bar when due. */
static int present(struct ctx *c, s32 f)
{
	u8 *fb = backbuf(c);
	if (f != c->loaded) {
		if (!read_frame(c, f, fb))
			return 0;
	}
	c->osd_drawn = osd_wanted(c);
	if (c->osd_drawn)
		draw_osd(c, fb);
	show(c);
	c->shown = f;
	c->loaded = -1;
	return 1;
}

static void video_close(struct ctx *c)
{
	audio_stop(c);
	if (c->vf)
		fclose(c->vf);
	c->vf = 0;
}

static int video_open(struct ctx *c, s32 i)
{
	struct tvv *hd = &c->hd;
	video_close(c);
	if (!c->fs)
		return 0;
	c->cur = EP(c, i).num;
	c->vf = fselect(c->fs, FSEL_BY_NUMBER, c->cur);
	if (!c->vf)
		return 0;
	if (fread(c->vf, hd, sizeof *hd) != sizeof *hd || hd->magic != MAGIC ||
	    hd->w != W || hd->h != H || hd->frame_size != FRAME || !hd->nframes ||
	    !hd->fps_milli) {
		video_close(c);
		return 0;
	}
	if (!hd->duration_ms)
		hd->duration_ms = hd->nframes * 1000 / hd->fps_milli * 1000;
	return 1;
}

enum { P_DONE, P_LIBRARY, P_NEXT, P_PREV, P_ERROR };

/* 10 s either way. With less than 12 s to go, forward is half of what is
 * left, so a skip always shows and never ends the video (down does that). */
static u32 __attribute__((noinline)) skip_to(struct ctx *c, s32 a)
{
	u32 p = play_pos(c), left = c->hd.duration_ms;
	left = left > p ? left - p : 0;
	if (a == A_LEFT)
		return p > 10000 ? p - 10000 : 0;
	return p + (left > 12000 ? 10000 : left / 2);
}

/* The knob while a video plays: its press mutes or unmutes, a turn changes
 * the level and unmutes. */
static void __attribute__((noinline)) knob(struct ctx *c, s32 a)
{
	c->mute = a == A_MUTE && !c->mute;
	set_volume(c, c->vol + a - A_MUTE);
}

static s32 play(struct ctx *c, s32 i)
{
	s32 a, f, last = -1;
	if (!video_open(c, i))
		return P_ERROR;
	c->shown = -1;
	c->loaded = -1;
	c->paused = 0;
	c->osd_until = 0;
	touch_osd(c);
	begin_at(c, 0);
	for (;;) {
		u32 pos;
		housekeeping(c);
		while ((a = next_action(c)) != A_NONE) {
			switch (a) {
			case A_OK:
				if (c->paused) {
					begin_at(c, c->pause_pos);
				} else {
					c->pause_pos = play_pos(c);
					audio_stop(c);
					c->paused = 1;
				}
				touch_osd(c);
				last = -1;
				break;
			case A_LEFT:
			case A_RIGHT: {
				u32 p = skip_to(c, a);
				if (c->paused)
					c->pause_pos = p;
				else
					begin_at(c, p);
				touch_osd(c);
				last = -1;
				break;
			}
			case A_MUTE:
			case A_VOLUP:
			case A_VOLDN:
				/* a turn of the knob also ends the mute */
				knob(c, a);
				touch_osd(c);
				last = -1;
				break;
			case A_UP:
			case A_PREV:
				/* past the first 3 s, "previous" restarts this video */
				if (play_pos(c) > 3000) {
					c->paused = 0;
					begin_at(c, 0);
					touch_osd(c);
					last = -1;
					break;
				}
				video_close(c);
				return P_PREV;
			case A_DOWN:
			case A_NEXT:
				/* nothing after the last episode: stay in this one */
				if (c->sel + 1 >= ep_count(c))
					break;
				video_close(c);
				return P_NEXT;
			case A_BACK:
				video_close(c);
				return P_LIBRARY;
			}
		}
		pos = play_pos(c);
		f = frame_at(c, pos);
		if (f >= (s32)c->hd.nframes) {
			f = c->hd.nframes - 1;
			if (c->a_end || pos > c->hd.duration_ms + 1500) {
				video_close(c);
				return P_DONE;
			}
		}
		/* redraw when the frame changes, or the bar appears/disappears/updates */
		if (f != c->shown || last == -1 || c->osd_drawn != osd_wanted(c)) {
			if (!present(c, f)) {
				video_close(c);
				return P_ERROR;
			}
			last = now();
			/* read the next frame while this one is on screen */
			if (!c->paused && f + 1 < (s32)c->hd.nframes) {
				if (read_frame(c, f + 1, backbuf(c)))
					c->loaded = f + 1;
			}
		} else {
			nap();
		}
	}
}

/* ---------- power ---------- */

static void power_off(struct ctx *c)
{
	video_close(c);
	message(c, "GOODBYE", 0, 0);
	lcd_wait(c);
	divoom_power_off();         /* Divoom's own power-off, as its menu does */
	sleep_ms(5000);
	soft_poweroff(0);           /* only if that did not happen */
	for (;;)
		nap();
}

/* ---------- main ---------- */

/* Plays episode k of the show on the shelf, then the ones after it. */
static void play_from(struct ctx *c, s32 k)
{
	s32 r, n = ep_count(c);
	for (;;) {
		c->sel = k;
		r = play(c, ep_video(c, k));
		if (r == P_ERROR) {
			u8 *fb = backbuf(c);
			fill(fb, 0, 0, W, H, C_BLACK);
			center(fb, 16, "CAN'T PLAY", C_WHITE, 2);
			wrap(fb, 5, 44, STR(c, EP(c, ep_video(c, k)).name), C_GREY, 25, 6);
			center(fb, 112, "IS IT ON THE CARD?", C_GREY, 1);
			show(c);
			wait_ms(c, 2500);
			lib_load(c);
			return;
		}
		if (r == P_LIBRARY)
			return;
		if (r == P_PREV)
			k = k > 0 ? k - 1 : 0;
		else if (k + 1 < n)
			k++;
		else
			return;         /* the end of the show */
	}
}

/* Shows on a shelf (left/right), then a show's episodes (up/down). */
static void library(struct ctx *c)
{
	s32 a, n, list = 0, redraw = 1;
	u32 poll = now(), before;
	c->sel = 0;
	for (;;) {
		housekeeping(c);
		if (c->vol_until && (s32)(c->vol_until - now()) <= 0) {
			c->vol_until = 0;
			redraw = 1;
		}
		if (redraw) {
			if (list)
				draw_list(c);
			else
				draw_shelf(c);
			redraw = 0;
		}
		before = c->lastk;
		a = next_action(c);
		if (c->lastk != before)
			redraw = 1;
		if (a == A_NONE) {
			/* notice a card being taken out: nothing on it opens */
			if (now() - poll > 1000) {
				void *f = fselect(c->fs, FSEL_BY_NUMBER, 1);
				poll = now();
				if (!f)
					return;
				fclose(f);
			}
			nap();
			continue;
		}
		c->lastk &= 0x7fffffff;     /* the same key again redraws too */
		redraw = 1;
		n = ep_count(c);
		if (a == A_VOLUP || a == A_VOLDN) {
			set_volume(c, c->vol + (a == A_VOLUP ? 1 : -1));
			c->vol_until = now() + 1500;
			continue;
		}
		if (!list) {
			switch (a) {
			case A_LEFT: case A_PREV:
				c->shw = (c->shw + c->ns - 1) % c->ns;
				break;
			case A_RIGHT: case A_NEXT:
				c->shw = (c->shw + 1) % c->ns;
				break;
			case A_OK: case A_MUTE:
				if (n == 1) {
					play_from(c, 0);
				} else {
					list = 1;
					c->sel = 0;
					c->top = 0;
				}
				break;
			}
		} else {
			switch (a) {
			case A_UP: case A_PREV:
				c->sel = (c->sel + n - 1) % n;
				break;
			case A_DOWN: case A_NEXT:
				c->sel = (c->sel + 1) % n;
				break;
			case A_OK: case A_MUTE: case A_RIGHT:
				play_from(c, c->sel);
				break;
			case A_LEFT: case A_BACK:
				list = 0;
				break;
			}
		}
		if (c->nv <= 0)
			return;
	}
}

/* The big block is not from the system heap, which the MP3 decoder needs:
 * Divoom's own allocator has 2 MB of its own (0x6152e00). */
static void *alloc(u32 n)
{
	return divoom_malloc(n, "toovii", 0);
}

/*
 * The loader calls this once TOOVII.BIN is in RAM. It has set the backlight
 * and let Divoom's main task finish booting (power_on_pic_over); keys go
 * nowhere until CTX_SLOT is set here.
 */
void player_main(void *arg)
{
	u8 *sb = SCREEN_BUF;
	struct ctx *c;
	s32 n, shown;
	u32 since, bl;
	(void)arg;
	/* First thing on screen, before any allocation can fail. */
	fill(sb, 0, 0, W, H, C_BLACK);
	center(sb, 40, "TOOVII", C_WHITE, 2);
	lcd_send(sb);
	bl = saved_brightness();
	if (bl < 10 || bl > 100)
		bl = 60;
	c = zalloc(sizeof(struct ctx));
	if (c) {
		c->lib_size = LIB_BYTES;
		c->lib = alloc(LIB_BYTES);
		if (!c->lib) {
			c->lib_size = LIB_SMALL;
			c->lib = malloc(LIB_SMALL);
		}
	}
	if (!c || !c->lib) {
		imd_wait();
		center(sb, 72, "OUT OF MEMORY", C_GREY, 1);
		lcd_send(sb);
		for (;;)
			nap();
	}
	c->k.magic = MAGIC;
	c->bright = bl;
	c->fb = sb;
	c->dma = 1;             /* the splash above may still be sending */
	c->start_ms = now();
	c->house_ms = c->start_ms;
	c->bt_ms = c->start_ms;
	/* Start quiet: the knob level from last time, but never above a quarter
	 * of full volume, so a loud setting never greets you at power-on. */
	n = app_audio_get_volume(1);
	if (n < 0 || n > VOL_START)
		n = VOL_START;
	set_volume(c, n);
	CTX_SLOT = &c->k;
	since = now();
	shown = 2;
	for (;;) {
		u32 t;
		n = lib_load(c);
		if (n > 0) {
			library(c);
			since = now() - 2500;   /* the card went: say so at once */
			shown = 2;
			continue;
		}
		/* the card can take a moment to mount after power-on */
		if (n != shown && (n == 0 || now() - since >= 2500)) {
			if (n == 0)
				message(c, "NO VIDEOS", "PUT A FOLDER PER SHOW", "IN VIDEOS ON THE CARD");
			else
				message(c, "INSERT CARD", "MICROSD CARD WITH", "A VIDEOS FOLDER");
			shown = n;
		}
		/* look again in a second; holding the button still switches off */
		for (t = now(); now() - t < 1000; nap()) {
			housekeeping(c);
			next_action(c);
		}
	}
}
