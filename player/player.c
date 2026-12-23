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
 *   MUSIC/<Album>/<Track>.mp3          music, read the same way
 *   TOOVIIFM.TXT                       saved radio stations (the player writes it)
 *
 * Besides videos: a home menu, music, Divoom's sleep sounds and generated
 * noise with a sleep timer, FM radio, and a dimmed clock when no key has
 * come for a while (findings/07).
 *
 * Build: player/build.sh (needs the Jieli pi32v2 toolchain). The same file
 * builds on a Mac with -DHOST for the offline test in player/host/.
 */
#include "toovii.h"

#define VDIR "storage/sd1/C/VIDEOS"
#define MDIR "storage/sd1/C/MUSIC"
#define V_ARGS "-tTVV -sn -r"       /* .tvv files, in the card's order, folders inside folders too */
/* the types Divoom's own song list asks for (0x60cd0b7), without its "-mJL_REC" */
#define M_ARGS "-tMP1MP2MP3WMAWAVDTSFLAAPEM4AAACMP4AMR -sn -r"
#define SCAN_DEPTH 9
#define TONE_DIR "storage/sd0/D/tone/"  /* Divoom's sounds, in the speaker's own storage (0x60275d2) */
#define FM_FILE "storage/sd1/C/TOOVIIFM.TXT"
#define FM_MAX 30
#define FM_LOW 8750                 /* 10 kHz units, as the stock driver takes them */
#define FM_HIGH 10800
#define SAVER_MS 120000             /* no key for this long: dim, and show the clock */
#define SAVER_DIM 10                /* percent; the lowest step of Divoom's own brightness menu */
#define FADE_MS 16000               /* the sleep timer's fade: a level a second */
#define LIB_BYTES 32768             /* names and the list of videos: about 600 */
#define LIB_SMALL 12288
#define MAX_SHOWS 200
#define NAME_MAX 127
#define CHUNK 4096
#define VOL_MAX 16
#define VOL_START (VOL_MAX / 4)   /* highest level at power-on */
#define OSD_MS 2500

enum { L_NONE, L_VIDEO, L_MUSIC };          /* what the library holds */
enum { S_OFF, S_MUSIC, S_RADIO, S_NOISE };  /* the sound that is on, whatever the screen shows; as the home menu's rows */
enum { SRC_FILE, SRC_PCM, SRC_GEN };        /* what the decoder is fed */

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
struct ahdl {
	void *f; u32 base, size, pos, fpos; volatile u32 first_ms;
	/* SRC_PCM and SRC_GEN: a WAV file that is made up as it is read */
	u8 mode, gen, fr[4];
	u32 rate, fsize;        /* samples a second; bytes in the PCM file */
	u32 coff, clen;         /* the piece of the PCM file in cache */
	u32 seed, cnt;
	s32 row[8], sum, brown;
	u8 cache[256];
};
struct aops {
	int (*read)(struct ahdl *h, void *buf, u32 len);
	int (*seek)(struct ahdl *h, int off, int orig);
	int (*len)(struct ahdl *h);
};

/* A video: its number in the folder scan, and where its show's name and its
 * own are in the library block. */
struct ep { u16 num, show, name, type; };   /* type: which of exts[] a music file is */

/* What dvol_open copies (16 bytes), and what a decoder hands its event
 * callback while it builds its stream (event 10). */
struct dvol_cfg { u8 level, max, channels, fade; u16 fade_points, fade_step; const u16 *gains; u32 wide; };
struct stream_list { void **entry; u16 n, max; };

struct ctx;
/* A list on the screen: the home menu, albums, tracks, sounds, stations. */
struct menu {
	const char *title;
	s32 n, sel, top;
	const char *(*name)(struct ctx *c, s32 i);
	s32 (*mark)(struct ctx *c, s32 i);          /* 1 for the row that is playing */
	s32 (*head)(struct ctx *c, u8 *fb, s32 y);  /* draws above the rows; returns where they start */
	const char *corner;                         /* in place of "3/12" */
	const char *foot;                           /* a line at the bottom */
	u8 big;                                     /* four large rows */
};

struct sys_time { u16 year; u8 month, day, hour, min, sec, pad; };

struct ctx {
	struct keyq k;          /* first: the loader's player_key fills it */
	u32 key_ms;             /* when a key was last pressed */
	u8 *fb;                 /* the screen buffer; there is one */
	u8 dma;
	u32 start_ms;
	u32 house_ms;
	u32 bt_ms;
	u8 bt_n;
	s32 vol;
	u8 mute;                /* the knob's press: level 0 until it is pressed or turned */
	/* library: names grow up from the start of lib, videos down from its end */
	void *fs;               /* the open scan of VIDEOS or MUSIC; files are opened through it */
	u8 lib_kind;            /* L_VIDEO or L_MUSIC while fs is open */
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
	/* the sound that plays on while the menus are used */
	u8 s_kind;              /* S_OFF, S_MUSIC, S_RADIO, S_NOISE */
	u8 s_paused;
	u8 s_bad;               /* tracks in a row that would not play */
	u8 a_run;               /* the decoder said it started */
	s32 s_item;             /* the track (a video number in the library) or the sound */
	s32 s_sec;              /* the last position the decoder gave, seconds */
	u8 fade;                /* levels the sleep timer has taken off */
	u8 sleep_sel;           /* which of sleep_min[] */
	u32 sleep_end;          /* when the sleep timer switches off; 0: not set */
	u8 home_sel;
	u8 noise_n, noise_sel, noise_top, noise_known;
	u8 noise_id[40];        /* the sounds this speaker has */
	/* radio */
	u8 fm[24];              /* the stock driver's device block: bus, delay, name */
	u16 fm_freq;
	u8 fm_n, fm_sel, fm_top, fm_unsaved;
	u16 fm_pre[FM_MAX];
	char tmp[48];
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

/* Copies at most n characters of s. */
static void scopy(char *d, const char *s, s32 n)
{
	while (*s && n-- > 0)
		*d++ = *s++;
	*d = 0;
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
		if (a == A_POWER) {
			/* the hold that switched the speaker on is not a power-off */
			if (now() - c->start_ms > 5000)
				power_off(c);
			continue;
		}
		if (a != A_NONE) {
			c->key_ms = now();
			return a;
		}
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

static void snd_service(struct ctx *c);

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
	snd_service(c);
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

/*
 * A WAV file that does not exist: 44 bytes of header, then an hour of 16-bit
 * stereo, made as the decoder reads it. SRC_PCM takes it from one of
 * Divoom's sleep sounds (16 kHz, one channel, raw: its own player gives them
 * to a 16000 Hz, 1-channel decoder, 0x6026048), over and over; SRC_GEN makes
 * white, pink or brown noise.
 */
#define WAV_SECONDS 3600

static u32 wav_bytes(struct ahdl *h) { return h->rate * 4 * WAV_SECONDS; }

static u8 wav_head(struct ahdl *h, u32 p)
{
	static const char tag[] = "RIFF____WAVEfmt ";
	u32 v;
	if (p < 16 && (p < 4 || p >= 8))
		return (u8)tag[p];
	if (p >= 36 && p < 40)
		return (u8)"data"[p - 36];
	switch (p & ~3u) {
	case 4: v = wav_bytes(h) + 36; break;
	case 16: v = 16; break;
	case 20: v = 0x00020001; break;         /* PCM, two channels */
	case 24: v = h->rate; break;
	case 28: v = h->rate * 4; break;
	case 32: v = 0x00100004; break;         /* 4 bytes a frame, 16 bits */
	default: v = wav_bytes(h); break;
	}
	return (u8)(v >> ((p & 3) * 8));
}

static u32 rnd(struct ahdl *h)
{
	h->seed = h->seed * 1664525u + 1013904223u;
	return h->seed >> 16;
}

/* The next sample of noise, well under full scale: a quarter for white. */
static s32 noise(struct ahdl *h)
{
	s32 w = (s32)rnd(h) - 32768, k;
	if (h->gen == 0)
		return w >> 2;
	if (h->gen == 1) {
		/* pink: eight white sources, each changed half as often as the last */
		u32 n = ++h->cnt;
		for (k = 0; k < 7 && !(n & 1); k++)
			n >>= 1;
		h->sum += w - h->row[k];
		h->row[k] = w;
		return (h->sum * 3) >> 5;
	}
	/* brown: the sum of small white steps, pulled back to the middle */
	h->brown += (w >> 6) - (h->brown >> 9);
	return h->brown;
}

/* Fills fr with the stereo frame at byte p of the sound; 0 when there is none. */
static s32 wav_frame(struct ahdl *h, u32 p)
{
	s32 s;
	if (h->mode == SRC_GEN) {
		s = noise(h);
	} else {
		u32 at = (p / 2) % h->fsize;        /* one channel in the file, two here */
		if (at < h->coff || at + 2 > h->coff + h->clen) {
			int n;
			if (fseek(h->f, at, 0))
				return 0;
			n = fread(h->f, h->cache, sizeof h->cache);
			if (n < 2)
				return 0;
			h->coff = at;
			h->clen = (u32)n & ~1u;
		}
		s = h->cache[at - h->coff] | (h->cache[at - h->coff + 1] << 8);
	}
	h->fr[0] = h->fr[2] = (u8)s;
	h->fr[1] = h->fr[3] = (u8)(s >> 8);
	return 1;
}

static int a_read(struct ahdl *h, void *buf, u32 len)
{
	int n;
	if (!h->first_ms)
		h->first_ms = now() | 1;
	if (h->pos >= h->size)
		return 0;
	if (len > h->size - h->pos)
		len = h->size - h->pos;
	if (h->mode != SRC_FILE) {
		u8 *b = buf;
		u32 i;
		for (i = 0; i < len; i++, h->pos++) {
			if (h->pos < 44) {
				b[i] = wav_head(h, h->pos);
				continue;
			}
			if (!((h->pos - 44) & 3) || h->fpos != h->pos)
				if (!wav_frame(h, (h->pos - 44) & ~3u))
					break;
			b[i] = h->fr[(h->pos - 44) & 3];
			h->fpos = h->pos + 1;
		}
		return (int)i;
	}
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

/* Starts silent (level 0) and fades to whatever vol_apply asks for. */
static const struct dvol_cfg dvol_cfg = { 0, VOL_MAX, 2, 1, 5, 10, VOL_TABLE, 0 };

/*
 * The decoder's events (audio_dec_app_start 0x6199706, _close 0x619907e):
 * 10 = building the stream: param lists its stages, decoder first, and the
 *      mixer is added after whatever we append. Divoom's own decoders put a
 *      volume stage there (0x6199f94); the stock callback for this kind of
 *      decoder (0x6199ca0) does not, so the sound would play at full scale.
 *  6 = it runs.
 *  8 = the stream is about to be closed: take our stage out and free it.
 *  7 = start failed (the stream, if any, is already gone), 9 = end of data:
 *      stop is ours, not the decoder's.
 * 9 comes through this task's own queue: the decoder posts it to the task
 * that started it, and os_taskq_accept (housekeeping) runs it (0x139354 in
 * RAM: a message of type 0x300000 is a function to call).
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
	if (ev == 6)
		c->a_run = 1;
	if (ev == 7 || ev == 8) {
		c->dvol = 0;
		c->a_run = 0;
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
	c->a_run = 0;
}

/*
 * How loud the sound is. Divoom's firmware leaves the DAC at a fixed gain and
 * gives every decoder its own digital volume stage, which
 * app_audio_set_volume finds by name ("music...", "tone...") in a list
 * (0x13f7ac). Our decoder has none of its own, so the player adds one
 * (dec_open, a_evt) and sets it here, with Divoom's music volume curve.
 * The radio is the other way round: its stream is Divoom's own and has a
 * stage called "music_linein" (0x6058bcc), so app_audio_set_volume is what
 * sets it, and the knob's press mutes the chip. For everything else
 * app_audio_set_volume is called only so that Divoom keeps the level for the
 * next power-on; it does not change what is heard.
 */
static void vol_apply(struct ctx *c)
{
	s32 v = c->vol - c->fade;
	if (v < 0)
		v = 0;
	if (c->dvol)
		dvol_set(c->dvol, 0xffff, c->mute || c->s_paused ? 0 : v);
	app_audio_set_volume(1, c->s_kind == S_RADIO ? v : c->vol, 0);
	if (c->s_kind == S_RADIO)
		fm_mute(c->fm, c->mute);
}

static void set_volume(struct ctx *c, s32 v)
{
	if (v < 0) v = 0;
	if (v > VOL_MAX) v = VOL_MAX;
	c->vol = v;
	vol_apply(c);
}

/*
 * Starts the stock decoder. The stock code opens a file by its path
 * (0x619935e) before anything else; carrier is one it can open. With own it
 * then reads what c->ah describes, through the ops set here and never from
 * that file; without, it plays the file itself, as Divoom's own sounds are
 * played (0x60275d2).
 * No volume stage, no sound: without one it would play at full scale.
 */
static void dec_open(struct ctx *c, const char *carrier, u32 type, s32 own)
{
	void *d = dvol_open(&dvol_cfg), *fd;
	DECP dec;
	fd = d && carrier ? file_app_create(carrier, 1) : 0;
	if (!fd) {
		dvol_close(d);
		if (c->af)
			fclose(c->af);
		c->af = 0;
		c->a_err = 1;
		return;
	}
	c->dvol = d;
	vol_apply(c);
	c->ah.pos = 0;
	c->ah.first_ms = 0;
	FD_FLAG(fd) = 1;                          /* Divoom's "music" audio state, not "tone" (0x60593e0) */
	dec = FD_DEC(fd);
	DEC_TYPE(dec) = type;
	DEC_EVT(dec) = (void *)a_evt;
	if (own) {
		DEC_HDL(dec) = &c->ah;
		DEC_OPS(dec) = &audio_ops;
	}
	c->a_end = 0;
	c->afd = fd;
	file_app_open(fd);
}

/* Starts a video's sound at pos_ms, rounded down to an MP3 frame. Returns that position. */
static u32 audio_start(struct ctx *c, u32 pos_ms)
{
	struct tvv *hd = &c->hd;
	u32 fus8 = hd->afr_us / 8, idx;
	audio_stop(c);
	c->a_end = 1;
	c->a_err = 0;
	if (!hd->audio_size || !hd->afr_bytes || !fus8)
		return pos_ms;
	idx = pos_ms * 125 / fus8;
	pos_ms = idx * fus8 / 125;
	if (idx * hd->afr_bytes >= hd->audio_size)
		return pos_ms;
	/*
	 * A video is opened through the folder scan, since its name can hold
	 * anything, so the decoder is given the one file that is on the card
	 * for certain, and reads the sound through a handle of ours.
	 */
	c->af = fselect(c->fs, FSEL_BY_NUMBER, c->cur);
	if (!c->af) {
		c->a_err = 1;
		return pos_ms;
	}
	c->ah.mode = SRC_FILE;
	c->ah.f = c->af;
	/* The decoder asks for its data by address, counting from 0
	 * (mp3_input_data, 0x60e90b8, through the seek op), so what it is
	 * given as the file is the sound from this place on. */
	c->ah.base = hd->audio_off + idx * hd->afr_bytes;
	c->ah.size = hd->audio_size - idx * hd->afr_bytes;
	c->ah.fpos = 0xffffffff;
	/* find the place now, not in the decoder's first read after the clock
	 * has started: the sound is at the end of a file that can be over 1 GB */
	if (!fseek(c->ah.f, c->ah.base, 0))
		c->ah.fpos = 0;
	dec_open(c, BIN_PATH, 1, 1);              /* MP3 */
	return pos_ms;
}

/* ---------- library ---------- */

static int video_open(struct ctx *c, s32 i);
static void video_close(struct ctx *c);
static int read_frame(struct ctx *c, s32 f, u8 *buf);
static void housekeeping(struct ctx *c);

static void snd_stop(struct ctx *c);

static void lib_free(struct ctx *c)
{
	video_close(c);
	if (c->s_kind == S_MUSIC)
		snd_stop(c);                /* its file comes from the scan */
	c->lib_kind = L_NONE;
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

/* What the stock decoders are to make of a music file, by the end of its name.
 * MP3, WMA, WAV and AAC are the ones Divoom's own table for this kind of
 * decoder has (0x60d1934); the others are in the decoder list (0x619e928). */
static const struct { char ext[4]; u32 type; } exts[] = {
	{ "MP3", 0x1 }, { "MP2", 0x1 }, { "MP1", 0x1 }, { "WMA", 0x2 }, { "WAV", 0x4 },
	{ "AAC", 0x200 }, { "FLA", 0x800 }, { "APE", 0x1000 }, { "M4A", 0x402000 },
	{ "MP4", 0x402000 }, { "AMR", 0x4000 }, { "DTS", 0x8000 },
};
#define NEXTS ((s32)(sizeof exts / sizeof exts[0]))

/* One file of the scan: its show (or album) is the folder it is in, its name the file's. */
static void lib_add(struct ctx *c, u32 num)
{
	u8 *path = SCRATCH, *raw = SCRATCH + 2048;
	char name[NAME_MAX + 1], shw[NAME_MAX + 1];
	const u8 *p;
	u32 i, so, no;
	s32 n, type = 0;
	const char *root = c->lib_kind == L_MUSIC ? "MUSIC" : "VIDEOS";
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
	if (i > 0) {
		for (type = NEXTS - 1; type > 0; type--)
			if (name[i + 1] == exts[type].ext[0] && name[i + 2] == exts[type].ext[1] &&
			    name[i + 3] == exts[type].ext[2])
				break;
		name[i] = 0;                /* without ".TVV" */
	}
	p = path + (path[0] == '/');
	p = name_in(p, shw);
	if (p && same(shw, root)) {
		char sub[NAME_MAX + 1];
		name_in(p, sub);
		if (sub[0])
			for (i = 0; i <= NAME_MAX; i++)
				shw[i] = sub[i];
	}
	if (shw[0] == '.')
		return;
	if (!shw[0] && c->lib_kind == L_MUSIC)
		scat(shw, "TRACKS");        /* music loose in MUSIC is one album */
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
	EP(c, c->nv).type = (u16)type;
	c->nv++;
}

static s32 ep_before(struct ctx *c, struct ep *a, struct ep *b)
{
	s32 d = natcmp(STR(c, a->show), STR(c, b->show));
	if (!d)
		d = natcmp(STR(c, a->name), STR(c, b->name));
	return d < 0 || (!d && a->num < b->num);
}

static s32 card_in(void)
{
	void *f = fopen(BIN_PATH, "r");
	if (f)
		fclose(f);
	return f != 0;
}

/*
 * Reads the card's videos or its music: -1 when there is no card, else the
 * number of files. The stock scan (fscan 0x6155436) lists every file of the
 * wanted kinds under VIDEOS or MUSIC in the card's own order; each is opened
 * by its number in that list, never by a path. The scan stays open until the
 * card goes or the other folder is read.
 */
static s32 lib_load(struct ctx *c, s32 kind)
{
	s32 i, j, total;
	lib_free(c);
	c->lib_used = 1;                /* offset 0 means "none" */
	c->shw = 0;
	c->sel = 0;
	c->top = 0;
	c->fs = kind == L_MUSIC ? fscan(MDIR, M_ARGS, SCAN_DEPTH) : fscan(VDIR, V_ARGS, SCAN_DEPTH);
	c->lib_kind = (u8)kind;
	if (!c->fs) {
		/* no such folder, or no card at all? */
		c->lib_kind = L_NONE;
		return card_in() ? 0 : -1;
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
	if (!c->nv)
		lib_free(c);
	return c->nv;
}

/* 1 while the card the library was read from is still in: something on it opens. */
static s32 lib_alive(struct ctx *c)
{
	void *f = c->fs ? fselect(c->fs, FSEL_BY_NUMBER, 1) : 0;
	if (f)
		fclose(f);
	return f != 0;
}

/* The library of this kind, read from the card unless it is the one in memory. */
static s32 lib_want(struct ctx *c, s32 kind)
{
	if (c->lib_kind == kind && lib_alive(c))
		return c->nv;
	return lib_load(c, kind);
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

/* The bar at the bottom: play or pause, where it is of how long (dur 0: not
 * known), and the volume. */
static void draw_bar(struct ctx *c, u8 *fb, u32 pos, u32 dur, s32 paused)
{
	char t[24], *e;
	s32 x, w;
	fill(fb, 0, H - 18, W, 18, C_BAR);
	/* progress bar */
	if (pos > dur)
		pos = dur;
	w = dur ? (s32)((pos / 100) * (W - 8) / (dur / 100 + 1)) : 0;
	fill(fb, 4, H - 17, W - 8, 2, C_DIM);
	fill(fb, 4, H - 17, w, 2, C_ACCENT);
	text(fb, 4, H - 11, paused ? "\x02" : "\x01", C_WHITE, 1, 0);
	e = clock_str(t, pos);
	if (dur) {
		e = scat(e, " / ");
		clock_str(e, dur);
	}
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

static void draw_osd(struct ctx *c, u8 *fb)
{
	draw_bar(c, fb, play_pos(c), c->hd.duration_ms, c->paused);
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
	snd_stop(c);                    /* a video has its own sound */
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
	snd_stop(c);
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
		c->key_ms = now();      /* a video is not time without a key */
		if (r == P_ERROR) {
			u8 *fb = backbuf(c);
			fill(fb, 0, 0, W, H, C_BLACK);
			center(fb, 16, "CAN'T PLAY", C_WHITE, 2);
			wrap(fb, 5, 44, STR(c, EP(c, ep_video(c, k)).name), C_GREY, 25, 6);
			center(fb, 112, "IS IT ON THE CARD?", C_GREY, 1);
			show(c);
			wait_ms(c, 2500);
			lib_load(c, L_VIDEO);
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

/* ---------- the sound that plays on: music, sleep sounds, radio ---------- */

static void radio_off(struct ctx *c);

/* Stops whatever is on, gently: the level goes to 0 before the stream does. */
static void snd_stop(struct ctx *c)
{
	if (c->s_kind == S_RADIO)
		radio_off(c);
	if (c->afd && !c->a_end && c->dvol && c->s_kind != S_OFF && !c->s_paused) {
		dvol_set(c->dvol, 0xffff, 0);
		sleep_ms(120);
	}
	audio_stop(c);
	c->s_kind = S_OFF;
	c->s_paused = 0;
	c->a_end = 1;
	vol_apply(c);                   /* Divoom's saved level is the knob's again */
}

/* ---- music ---- */

/* The album (a "show" of the library) a file is in. */
static s32 album_of(struct ctx *c, s32 v)
{
	s32 s = 0;
	while (s + 1 < c->ns && c->sfirst[s + 1] <= v)
		s++;
	return s;
}

static void music_play(struct ctx *c, s32 v)
{
	snd_stop(c);
	if (c->lib_kind != L_MUSIC || v < 0 || v >= c->nv)
		return;
	c->s_kind = S_MUSIC;
	c->s_item = v;
	c->s_sec = 0;
	c->a_err = 0;
	c->af = fselect(c->fs, FSEL_BY_NUMBER, EP(c, v).num);
	if (!c->af) {
		c->a_err = 1;
		return;
	}
	c->ah.mode = SRC_FILE;
	c->ah.f = c->af;
	c->ah.base = 0;
	c->ah.size = (u32)flen(c->af);
	c->ah.fpos = 0xffffffff;
	dec_open(c, BIN_PATH, exts[EP(c, v).type].type, 1);
}

/* The track after (d 1) or before (d -1) the one that plays; at either end
 * of the album the music stops. */
static void music_step(struct ctx *c, s32 d)
{
	s32 s = album_of(c, c->s_item), v = c->s_item + d;
	if (v < c->sfirst[s] || v >= c->sfirst[s + 1])
		snd_stop(c);
	else
		music_play(c, v);
}

/* Where the track is, in seconds, as the decoder counts (what Divoom's own
 * player shows, 0x619bc20). */
static s32 music_sec(struct ctx *c)
{
	if (c->afd && c->a_run && !c->a_end) {
		s32 s = dec_play_time(DEC_DECODER(FD_DEC(c->afd)));
		if (s >= 0)
			c->s_sec = s;
	}
	return c->s_sec;
}

static u32 music_total(struct ctx *c)
{
	return c->afd && c->a_run ? DEC_TOTAL(FD_DEC(c->afd)) : 0;
}

/* Pause and resume, as the stock code does to this kind of decoder when
 * something else needs the output for a moment (0x6199a02, 0x61999cc). */
static void music_pause(struct ctx *c)
{
	DECP dec;
	if (!c->afd || !c->a_run || c->a_end)
		return;
	dec = FD_DEC(c->afd);
	if (!c->s_paused) {
		c->s_paused = 1;
		vol_apply(c);               /* to 0 first */
		sleep_ms(120);
		dec_pause(DEC_DECODER(dec));
		mix_ch_pause(DEC_MIX(dec), 1);
	} else {
		mix_ch_pause(DEC_MIX(dec), 0);
		dec_start(DEC_DECODER(dec));
		c->s_paused = 0;
		vol_apply(c);
	}
}

#ifndef HOST
/* 10 s on or back: the decoder's own fast forward and rewind, which Divoom's
 * player calls through 0x61923b8 and 0x61923ce (with 3 s). Not every decoder
 * has them (AAC does not). */
static void dec_skip(DECP dec, s32 back)
{
	u8 *d = DEC_DECODER(dec);
	void **ops = *(void ***)(d + 56);
	int (*fn)(void *, int) = ops ? (int (*)(void *, int))ops[back ? 7 : 6] : 0;
	if (fn)
		fn(*(void **)(d + 68), 10);
}
#endif

/* ---- sleep sounds ---- */

static const char *const gen_names[] = { "WHITE NOISE", "PINK NOISE", "BROWN NOISE" };
static const u8 sleep_min[] = { 0, 15, 30, 60, 90 };
#define N_GEN 3
#define N_PCM 8
#define N_TONE 27       /* Sleep_White_Noise.mp3 .. Clock_Forest.mp3 */

static const char *noise_file(s32 id)
{
	return id < N_GEN + N_PCM ? PCM_NAMES[id - N_GEN] : TONE_NAMES[id - N_GEN - N_PCM];
}

static char *noise_path(struct ctx *c, s32 id)
{
	scat(scat(c->tmp, TONE_DIR), noise_file(id));
	return c->tmp;
}

/* "Sleep_City_Rain.mp3" and "5_rain_sound.pcm" as "CITY RAIN" and "RAIN SOUND" */
static const char *noise_name(struct ctx *c, s32 id)
{
	const char *s;
	char *d = c->tmp;
	if (id < N_GEN)
		return gen_names[id];
	for (s = noise_file(id); *s && *s != '_'; s++)
		;
	if (*s)
		s++;
	else
		s = noise_file(id);
	for (; *s && *s != '.'; s++)
		*d++ = *s == '_' ? ' ' : *s;
	*d = 0;
	return c->tmp;
}

/* Which of Divoom's sounds this speaker's storage has: asked once. */
static void noise_find(struct ctx *c)
{
	s32 id;
	if (c->noise_known)
		return;
	c->noise_known = 1;
	c->noise_n = N_GEN;
	for (id = 0; id < N_GEN; id++)
		c->noise_id[id] = (u8)id;
	for (; id < N_GEN + N_PCM + N_TONE; id++) {
		void *f = fopen(noise_path(c, id), "r");
		if (!f)
			continue;
		fclose(f);
		c->noise_id[c->noise_n++] = (u8)id;
		wdt_clear();
	}
}

/*
 * Starts a sleep sound. Divoom's MP3 ones are played as its own code plays
 * them: the decoder is given the file's path and reads it itself. Noise and
 * the PCM sounds are a WAV file made up as the decoder reads (a_read); it
 * still wants a real file to open first: the player's own on the card, or
 * with no card in, one of the speaker's sounds other than the one read here.
 */
static void noise_play(struct ctx *c, s32 id)
{
	struct ahdl *h = &c->ah;
	char path[64];
	s32 k;
	snd_stop(c);
	c->s_kind = S_NOISE;
	c->s_item = id;
	c->a_err = 0;
	if (id >= N_GEN + N_PCM) {
		scat(path, noise_path(c, id));
		dec_open(c, path, 1, 0);            /* MP3 */
		return;
	}
	path[0] = 0;
	if (card_in()) {
		scat(path, BIN_PATH);
	} else {
		for (k = c->noise_n - 1; k >= N_GEN; k--)
			if (c->noise_id[k] != id) {
				scat(path, noise_path(c, c->noise_id[k]));
				break;
			}
	}
	h->f = 0;
	h->fpos = 0xffffffff;
	h->clen = 0;
	h->mode = SRC_GEN;
	h->rate = 32000;
	if (id < N_GEN) {
		h->gen = (u8)id;
		h->seed = now() | 1;
		h->sum = h->brown = 0;
		zero(h->row, sizeof h->row);
	} else {
		c->af = fopen(noise_path(c, id), "r");
		h->f = c->af;
		h->fsize = c->af ? (u32)flen(c->af) & ~1u : 0;
		h->mode = SRC_PCM;
		h->rate = 16000;
		if (h->fsize < 2) {
			audio_stop(c);
			c->a_err = 1;
			return;
		}
	}
	h->size = 44 + wav_bytes(h);
	dec_open(c, path[0] ? path : 0, 4, 1);      /* WAV */
}

/*
 * Called on every pass of every loop (housekeeping): the next track when one
 * ends, a sleep sound again when it ends, and the sleep timer, which takes
 * the level down over its last seconds and then switches the speaker off.
 */
static void snd_service(struct ctx *c)
{
	if (c->a_end && !c->s_paused) {
		if (c->s_kind == S_MUSIC) {
			/* a track that will not play is passed over; three in a row stop it */
			c->s_bad = c->a_err ? c->s_bad + 1 : 0;
			if (c->s_bad >= 3)
				snd_stop(c);
			else
				music_step(c, 1);
		} else if (c->s_kind == S_NOISE) {
			if (c->a_err)
				snd_stop(c);
			else
				noise_play(c, c->s_item);
		}
	}
	if (c->sleep_end) {
		s32 left = (s32)(c->sleep_end - now()), f;
		if (left <= 0) {
			c->sleep_end = 0;
			power_off(c);
		}
		f = left < FADE_MS ? VOL_MAX - left / (FADE_MS / VOL_MAX) : 0;
		if (f != c->fade) {
			c->fade = (u8)f;
			vol_apply(c);
		}
	}
}

static void sleep_set(struct ctx *c, s32 sel)
{
	c->sleep_sel = (u8)sel;
	c->sleep_end = sleep_min[sel] ? now() + sleep_min[sel] * 60000u : 0;
	if (sleep_min[sel] && !c->sleep_end)
		c->sleep_end = 1;
	if (c->fade) {
		c->fade = 0;
		vol_apply(c);
	}
}

/* ---- radio ---- */

#ifndef HOST
/*
 * The radio's sound comes in on the chip's analogue input and is played by
 * Divoom's "linein" stream. Its radio (0x60544e8..0x60545f4) sets one up
 * like this and leaves the rest to the stock handler, which opens the input
 * ("audio_linein_fm_open"), builds the stream with a volume stage called
 * "music_linein" and starts it.
 */
static s32 linein_open(void)
{
	u8 *d;
	u32 n;
	if (LINEIN_DEC)
		linein_close();
	d = zalloc(444);
	if (!d)
		return 0;
	LINEIN_DEC = d;
	*(u32 *)(d + 428) = timer_get_ms();         /* its id: any number */
	n = (u32)out_channels() & 15;
	*(u16 *)(d + 4) = (u16)(2 | (n << 4));      /* two channels in, n out */
	*(u32 *)(d + 432) = 0x18;                   /* the FM input */
	d[436] = (u8)n;
	*(u32 *)(d + 8) = 44100;
	d[172] = 2;                                 /* priority */
	d[173] = 8;
	*(void **)(d + 180) = (void *)linein_wait;
	clock_add(256);
	dec_add_wait(DEC_TASK, d + 164);
	return LINEIN_DEC != 0;                     /* the handler frees it when it fails */
}
#endif

static char *freq_str(char *d, u32 f)
{
	d = num(d, f / 100, 1);
	*d++ = '.';
	return num(d, f % 100 / 10, 1);
}

/* The saved stations: a text file on the card, a frequency in MHz on each line. */
static void radio_load(struct ctx *c)
{
	void *f = fopen(FM_FILE, "r");
	u8 *b = SCRATCH;
	s32 n, i;
	u32 v = 0, digits = 0, dot = 0;
	if (!f)
		return;                     /* no card: keep what is in memory */
	n = fread(f, b, 512);
	fclose(f);
	c->fm_n = 0;
	for (i = 0; i <= n; i++) {
		u8 ch = i < n ? b[i] : '\n';
		if (digit((char)ch) && !(dot && digits > 3)) {
			v = v * 10 + (ch - '0');
			digits++;
		} else if (ch == '.' && !dot) {
			dot = 1;
			digits = 3;                 /* one more digit counts */
		} else {
			if (!dot)
				v *= 10;
			v *= 10;                    /* tenths of a MHz to 10 kHz */
			if (digits && v >= FM_LOW && v <= FM_HIGH && c->fm_n < FM_MAX)
				c->fm_pre[c->fm_n++] = (u16)v;
			v = digits = dot = 0;
		}
	}
	c->fm_unsaved = 0;
}

/* Written whole each time, always 256 bytes, so an older, longer file leaves nothing behind. */
static void radio_save(struct ctx *c)
{
	char *b = (char *)SCRATCH, *e = b;
	void *f;
	s32 i;
	for (i = 0; i < c->fm_n; i++) {
		e = freq_str(e, c->fm_pre[i]);
		*e++ = '\n';
	}
	while (e < b + 256)
		*e++ = '\n';
	c->fm_unsaved = 1;
	f = fopen(FM_FILE, "w+");
	if (!f)
		return;
	if (fwrite(f, b, 256) == 256)
		c->fm_unsaved = 0;
	fclose(f);
}

static s32 radio_find(struct ctx *c, u32 f)
{
	s32 i;
	for (i = 0; i < c->fm_n; i++)
		if (c->fm_pre[i] == f)
			return i;
	return -1;
}

/* Keeps the stations in order of frequency. */
static void radio_add(struct ctx *c, u32 f)
{
	s32 i;
	if (c->fm_n >= FM_MAX || radio_find(c, f) >= 0)
		return;
	for (i = c->fm_n++; i > 0 && c->fm_pre[i - 1] > f; i--)
		c->fm_pre[i] = c->fm_pre[i - 1];
	c->fm_pre[i] = (u16)f;
}

static void radio_tune(struct ctx *c, u32 f)
{
	if (f < FM_LOW)
		f = FM_HIGH;
	if (f > FM_HIGH)
		f = FM_LOW;
	c->fm_freq = (u16)f;
	fm_mute(c->fm, 1);              /* no noise while the chip moves */
	fm_set_fre(c->fm, (u16)f);
	fm_mute(c->fm, c->mute);
}

static void radio_off(struct ctx *c)
{
	fm_mute(c->fm, 1);
	linein_close();
	fm_close(c->fm);
	fm_amp(1);
	fm_power(0);
	c->s_kind = S_OFF;
}

/*
 * Switches the radio on, in the order Divoom's own radio does (0x6054368):
 * power, the bus, ask the chip who it is, set it up, the amplifier's FM
 * setting, then the stream. The chip stays muted until the stream runs at
 * the level the knob is at. 0 when the chip does not answer.
 */
static s32 radio_on(struct ctx *c)
{
	snd_stop(c);
	zero(c->fm, sizeof c->fm);
	c->fm[1] = 50;                  /* the bus delay Divoom's board file gives (0x60b6da5) */
	fm_power(1);
	sleep_ms(100);
	soft_iic_init(0);
	if (!fm_read_id(c->fm)) {
		fm_power(0);
		return 0;
	}
	fm_init(c->fm);
	fm_mute(c->fm, 1);
	FM_BAND = 0;
	if (c->fm_freq < FM_LOW || c->fm_freq > FM_HIGH)
		c->fm_freq = c->fm_n ? c->fm_pre[0] : FM_LOW;
	fm_set_fre(c->fm, c->fm_freq);
	fm_amp(0);
	app_audio_set_volume(1, c->vol, 0);
	if (!linein_open()) {
		radio_off(c);
		return 0;
	}
	c->s_kind = S_RADIO;
	sleep_ms(300);                  /* the stream's stage has settled */
	vol_apply(c);                   /* its level, then the chip's mute off */
	return 1;
}

/* ---------- menus ---------- */

static void now_clock(struct ctx *c, struct sys_time *t)
{
	(void)c;
	zero(t, sizeof *t);
	rtc_now(t);
}

/* The clock was set by Divoom's app at some time and has run since; after a
 * flat battery it starts again from 2020 (0x60b1e60), which is not shown. */
static s32 clock_ok(struct sys_time *t)
{
	return t->year >= 2024 && t->year < 2100 && t->month >= 1 && t->month <= 12 &&
	       t->day >= 1 && t->day <= 31 && t->hour < 24 && t->min < 60;
}

static char *hhmm(char *d, struct sys_time *t)
{
	d = num(d, t->hour, 2);
	*d++ = ':';
	return num(d, t->min, 2);
}

/* What is playing, for the home menu's last line and the screensaver. */
static const char *playing(struct ctx *c)
{
	char *e = c->tmp;
	if (c->s_kind == S_MUSIC)
		return STR(c, EP(c, c->s_item).name);
	if (c->s_kind == S_NOISE)
		return noise_name(c, c->s_item);
	if (c->s_kind != S_RADIO)
		return 0;
	e = scat(e, "FM ");
	freq_str(e, c->fm_freq);
	return c->tmp;
}

#define M_ROW 15
#define M_BIG 25
#define M_CHARS 23

static s32 menu_row_h(struct ctx *c, struct menu *m, s32 k)
{
	if (m->big)
		return M_BIG;
	if (k != m->sel)
		return M_ROW;
	return M_ROW - 10 + 10 * wrap(0, 0, 0, m->name(c, k), 0, M_CHARS, 4);
}

static void draw_menu(struct ctx *c, struct menu *m)
{
	u8 *fb = backbuf(c);
	s32 k, y, y0, bottom = m->foot ? H - 12 : H;
	fill(fb, 0, 0, W, H, C_BLACK);
	y0 = wrap(0, 0, 0, m->title, 0, 19, 2) > 1 ? 23 : 13;
	wrap(fb, 4, 3, m->title, C_ACCENT, 19, 2);
	if (m->corner && (s32)(c->vol_until - now()) <= 0)
		text(fb, W - 5 - text_w(m->corner, 1), 3, m->corner, C_GREY, 1, 0);
	else
		corner(c, fb, 3, m->sel, m->n, C_GREY);
	if (m->head)
		y0 = m->head(c, fb, y0);
	fill(fb, 0, y0, W, 1, C_DIM);
	y0 += 2;
	if (m->sel < m->top)
		m->top = m->sel;
	while (y0 + (m->sel - m->top) * (m->big ? M_BIG : M_ROW) + menu_row_h(c, m, m->sel) > bottom)
		m->top++;
	for (k = m->top, y = y0; k < m->n && y + menu_row_h(c, m, k) <= bottom; y += menu_row_h(c, m, k), k++) {
		s32 h = menu_row_h(c, m, k), on = m->mark && m->mark(c, k);
		const char *t = m->name(c, k);
		if (k == m->sel) {
			fill(fb, 0, y, W, h - 1, C_SEL);
			fill(fb, 0, y, 2, h - 1, C_MARK);
		}
		if (m->big)
			text(fb, 13, y + 5, t, k == m->sel ? C_WHITE : C_GREY, 2, 12);
		else if (k == m->sel)
			wrap(fb, 5, y + 4, t, C_WHITE, M_CHARS, 4);
		else
			text(fb, 5, y + 4, t, C_GREY, 1, M_CHARS);
		if (on)
			text(fb, m->big ? 4 : W - 10, y + (m->big ? 9 : 4), "\x01", C_MARK, 1, 0);
	}
	if (m->foot) {
		fill(fb, 0, bottom, W, 1, C_DIM);
		text(fb, 5, bottom + 3, "\x01", C_MARK, 1, 0);
		text(fb, 14, bottom + 3, m->foot, C_GREY, 1, 24);
	}
	show(c);
}

static void saver(struct ctx *c);
/*
 * One pass of a screen's loop: the housekeeping, the screensaver when no key
 * has come for a while, the knob (volume, shown for a moment), and the next
 * key. *redraw is set when the screen is stale.
 */
static s32 menu_wait(struct ctx *c, s32 *redraw)
{
	s32 a;
	housekeeping(c);
	if (c->vol_until && (s32)(c->vol_until - now()) <= 0) {
		c->vol_until = 0;
		*redraw = 1;
	}
	if (now() - c->key_ms >= SAVER_MS) {
		saver(c);
		*redraw = 1;
	}
	a = next_action(c);
	if (a == A_VOLUP || a == A_VOLDN) {
		c->mute = 0;
		set_volume(c, c->vol + (a == A_VOLUP ? 1 : -1));
		c->vol_until = now() + 1500;
		a = A_NONE;
		*redraw = 1;
	} else if (a == A_NONE) {
		nap();
	} else {
		*redraw = 1;
	}
	return a;
}

/* A message until a key or for a few seconds. */
static void notice(struct ctx *c, const char *big, const char *l1, const char *l2)
{
	u32 t = now();
	message(c, big, l1, l2);
	while (now() - t < 3000) {
		housekeeping(c);
		if (next_action(c) != A_NONE)
			break;
		nap();
	}
}

/*
 * The videos or the music of the card, read now. With no card in, or none of
 * that kind on it, says so and waits for a card that has some; any key goes
 * back (0).
 */
static s32 lib_wait(struct ctx *c, s32 kind)
{
	s32 n, shown = 2, redraw = 0;
	u32 t = 0;
	for (;;) {
		if (!t || now() - t >= 1000) {
			n = lib_want(c, kind);
			t = now() | 1;
			if (n > 0)
				return n;
			if (shown != n) {
				const char *what = kind == L_MUSIC ? "A MUSIC FOLDER" : "A VIDEOS FOLDER";
				if (n)
					message(c, "INSERT CARD", "MICROSD CARD WITH", what);
				else if (kind == L_MUSIC)
					message(c, "NO MUSIC", "PUT A FOLDER PER ALBUM", "IN MUSIC ON THE CARD");
				else
					message(c, "NO VIDEOS", "PUT A FOLDER PER SHOW", "IN VIDEOS ON THE CARD");
				shown = n;
			}
		}
		if (menu_wait(c, &redraw) != A_NONE)
			return 0;
		if (redraw)
			shown = 2;
		redraw = 0;
	}
}

/* ---------- screensaver ---------- */

static const char *const months[] = { "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
	"JUL", "AUG", "SEP", "OCT", "NOV", "DEC" };

/*
 * The screen dimmed, with the time (when the clock has been set), what is
 * playing and the sleep timer; it all moves a little every minute. Any key
 * brings the screen back and does nothing else.
 */
static void saver(struct ctx *c)
{
	u8 keep = c->bright;
	u32 drawn = 0;
	if (keep > SAVER_DIM)
		c->bright = SAVER_DIM;
	for (;;) {
		u32 t = now();
		housekeeping(c);
		if (next_action(c) != A_NONE)
			break;
		if (!drawn || t - drawn >= 5000) {
			u8 *fb = backbuf(c);
			struct sys_time st;
			const char *what = playing(c);
			char line[48], *e;
			s32 step = (s32)(t / 60000 % 8), x = step % 4 * 9, y = 6 + step / 2 * 12;
			drawn = t | 1;
			fill(fb, 0, 0, W, H, C_BLACK);
			now_clock(c, &st);
			if (clock_ok(&st)) {
				hhmm(line, &st);
				text(fb, 6 + x, y, line, C_GREY, 4, 0);
				e = num(line, st.day, 1);
				*e++ = ' ';
				e = scat(e, months[st.month - 1]);
				*e++ = ' ';
				num(e, st.year, 4);
				text(fb, 8 + x, y + 34, line, C_DIM, 1, 0);
				y += 50;
			} else if (!what) {
				text(fb, 6 + x, y + 10, "TOOVII", C_DIM, 2, 0);
				y += 40;
			}
			if (what) {
				scopy(line, what, 36);  /* two lines of it at most */
				text(fb, 8 + x, y, c->s_paused ? "\x02" : "\x01", C_MARK, 1, 0);
				wrap(fb, 18 + x, y, line, C_GREY, 18, 2);
				y += 24;
			}
			if (c->sleep_end) {
				e = scat(line, "SLEEP ");
				e = num(e, (c->sleep_end - t + 59999) / 60000, 1);
				scat(e, " MIN");
				text(fb, 8 + x, y, line, C_DIM, 1, 0);
			}
			show(c);
		}
		nap();
	}
	c->k.kt = c->k.kh;              /* the rest of that key press is not for the screen behind */
	c->bright = keep;
	c->key_ms = now();
}

/* ---------- music ---------- */

static const char *album_name(struct ctx *c, s32 i) { return show_name(c, i); }
static const char *track_name(struct ctx *c, s32 i) { return STR(c, EP(c, ep_video(c, i)).name); }
static s32 album_mark(struct ctx *c, s32 i) { return c->s_kind == S_MUSIC && album_of(c, c->s_item) == i; }
static s32 track_mark(struct ctx *c, s32 i) { return c->s_kind == S_MUSIC && c->s_item == ep_video(c, i); }

static void draw_playing(struct ctx *c)
{
	u8 *fb = backbuf(c);
	s32 s = album_of(c, c->s_item), y;
	const char *album = show_name(c, s);
	fill(fb, 0, 0, W, H, C_BLACK);
	y = wrap(0, 0, 0, album, 0, 19, 2) > 1 ? 23 : 13;
	wrap(fb, 4, 3, album, C_ACCENT, 19, 2);
	corner(c, fb, 3, c->s_item - c->sfirst[s], c->sfirst[s + 1] - c->sfirst[s], C_GREY);
	fill(fb, 0, y, W, 1, C_DIM);
	wrap(fb, 5, y + 10, STR(c, EP(c, c->s_item).name), C_WHITE, 25, 7);
	draw_bar(c, fb, (u32)music_sec(c) * 1000, music_total(c) * 1000, c->s_paused);
	show(c);
}

/* The track that plays, until Back (the music goes on) or it stops. */
static void music_screen(struct ctx *c)
{
	s32 a, redraw = 1, item = -1;
	u32 drawn = 0;
	while (c->s_kind == S_MUSIC) {
		if (redraw || item != c->s_item || now() - drawn >= 500) {
			draw_playing(c);
			item = c->s_item;
			drawn = now();
			redraw = 0;
		}
		a = menu_wait(c, &redraw);
		if (c->s_kind != S_MUSIC)
			break;
		switch (a) {
		case A_OK:
			music_pause(c);
			break;
		case A_MUTE:
			knob(c, a);
			break;
		case A_LEFT:
		case A_RIGHT:
			if (c->afd && c->a_run && !c->a_end && !c->s_paused)
				dec_skip(FD_DEC(c->afd), a == A_LEFT);
			break;
		case A_UP:
		case A_PREV:
			/* past the first 3 s, "previous" starts this track again */
			if (music_sec(c) > 3 || c->s_item == c->sfirst[album_of(c, c->s_item)])
				music_play(c, c->s_item);
			else
				music_step(c, -1);
			break;
		case A_DOWN:
		case A_NEXT:
			if (c->s_item + 1 < c->sfirst[album_of(c, c->s_item) + 1])
				music_step(c, 1);
			break;
		case A_BACK:
			return;
		}
	}
	if (c->s_bad >= 3) {
		c->s_bad = 0;
		notice(c, "CAN'T PLAY", "THESE FILES ARE NOT", "MUSIC THE SPEAKER KNOWS");
	}
}

/* Albums (the folders in MUSIC), then an album's tracks, then the track. */
static void music(struct ctx *c)
{
	struct menu m;
	s32 a, n, list = 0, redraw = 1;
	u32 poll = now();
	if (c->s_kind == S_MUSIC) {
		/* straight to what is playing; Back from there is its album */
		c->shw = album_of(c, c->s_item);
		c->sel = c->s_item - c->sfirst[c->shw];
		list = 1;
		music_screen(c);
	} else {
		if (lib_wait(c, L_MUSIC) <= 0)
			return;
	}
	zero(&m, sizeof m);
	for (;;) {
		if (c->lib_kind != L_MUSIC)
			return;
		if (redraw) {
			m.title = list ? show_name(c, c->shw) : "MUSIC";
			m.n = list ? ep_count(c) : c->ns;
			m.sel = list ? c->sel : c->shw;
			m.top = list ? c->top : 0;
			m.name = list ? track_name : album_name;
			m.mark = list ? track_mark : album_mark;
			draw_menu(c, &m);
			if (list)
				c->top = m.top;
			redraw = 0;
		}
		a = menu_wait(c, &redraw);
		if (a == A_NONE) {
			if (now() - poll > 1000) {
				poll = now();
				if (!lib_alive(c)) {
					lib_free(c);
					return;
				}
			}
			continue;
		}
		n = m.n;
		if (!list) {
			switch (a) {
			case A_UP: case A_PREV:
				c->shw = (c->shw + n - 1) % n;
				break;
			case A_DOWN: case A_NEXT:
				c->shw = (c->shw + 1) % n;
				break;
			case A_OK: case A_MUTE: case A_RIGHT:
				list = 1;
				c->sel = 0;
				c->top = 0;
				break;
			case A_LEFT: case A_BACK:
				return;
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
				if (!track_mark(c, c->sel)) {
					c->s_bad = 0;
					music_play(c, ep_video(c, c->sel));
				}
				music_screen(c);
				if (c->s_kind == S_MUSIC && album_of(c, c->s_item) == c->shw)
					c->sel = c->s_item - c->sfirst[c->shw];
				break;
			case A_LEFT: case A_BACK:
				list = 0;
				break;
			}
		}
	}
}

/* ---------- sleep sounds ---------- */

static const char *sleep_row(struct ctx *c, s32 i)
{
	char *e;
	if (i > 0)
		return noise_name(c, c->noise_id[i - 1]);
	e = scat(c->tmp, "SLEEP TIMER: ");
	if (!c->sleep_end)
		return scat(e, "OFF"), c->tmp;
	e = num(e, (c->sleep_end - now() + 59999) / 60000, 1);
	scat(e, " MIN");
	return c->tmp;
}

static s32 sleep_mark(struct ctx *c, s32 i)
{
	return i > 0 && c->s_kind == S_NOISE && c->s_item == c->noise_id[i - 1];
}

/* The timer on the first row, then the sounds; press starts or stops one. */
static void sleep_sounds(struct ctx *c)
{
	struct menu m;
	s32 a, redraw = 1;
	u32 drawn = 0;
	noise_find(c);
	zero(&m, sizeof m);
	m.title = "SLEEP SOUNDS";
	m.n = c->noise_n + 1;
	m.sel = c->noise_sel;
	m.top = c->noise_top;
	m.name = sleep_row;
	m.mark = sleep_mark;
	for (;;) {
		if (redraw || (c->sleep_end && now() - drawn >= 5000)) {
			draw_menu(c, &m);
			drawn = now();
			redraw = 0;
		}
		a = menu_wait(c, &redraw);
		switch (a) {
		case A_UP: case A_PREV:
			m.sel = (m.sel + m.n - 1) % m.n;
			break;
		case A_DOWN: case A_NEXT:
			m.sel = (m.sel + 1) % m.n;
			break;
		case A_OK: case A_MUTE: case A_RIGHT:
			if (!m.sel)
				sleep_set(c, (c->sleep_sel + 1) % (s32)sizeof sleep_min);
			else if (sleep_mark(c, m.sel))
				snd_stop(c);
			else
				noise_play(c, c->noise_id[m.sel - 1]);
			break;
		case A_LEFT: case A_BACK:
			c->noise_sel = (u8)m.sel;
			c->noise_top = (u8)m.top;
			return;
		}
	}
}

/* ---------- radio ---------- */

static const char *radio_row(struct ctx *c, s32 i)
{
	if (i == c->fm_n)
		return "SCAN FOR STATIONS";
	if (i > c->fm_n)
		return "RADIO OFF";
	freq_str(c->tmp, c->fm_pre[i]);
	return c->tmp;
}

static s32 radio_mark(struct ctx *c, s32 i) { return i < c->fm_n && c->fm_pre[i] == c->fm_freq; }

/* The frequency, large; how strong the station is; what press would do. */
static s32 radio_head(struct ctx *c, u8 *fb, s32 y)
{
	char t[12];
	s32 x, i, bars = FM_RSSI / 12;
	fill(fb, 0, y, W, 1, C_DIM);
	freq_str(t, c->fm_freq);
	x = text(fb, 8, y + 8, t, C_WHITE, 3, 0);
	text(fb, x + 2, y + 22, "MHZ", C_GREY, 1, 0);
	for (i = 0; i < 4; i++)
		fill(fb, W - 30 + i * 6, y + 20 - i * 4, 4, 9 + i * 4, i < bars ? C_ACCENT : C_SEL);
	text(fb, 8, y + 36, c->mute ? "MUTE" : radio_find(c, c->fm_freq) >= 0 ? "SAVED" :
	     c->fm_unsaved ? "NO CARD: NOT KEPT" : "PRESS TO SAVE", c->mute ? C_ACCENT : C_GREY, 1, 0);
	return y + 48;
}

/* Every 100 kHz of the band; what the chip calls a station is kept. */
static void radio_scan(struct ctx *c, struct menu *m)
{
	u32 f;
	c->fm_n = 0;
	fm_mute(c->fm, 1);
	for (f = FM_LOW; f <= FM_HIGH; f += 10) {
		housekeeping(c);
		if (next_action(c) != A_NONE)
			break;                  /* any key: enough */
		c->fm_freq = (u16)f;
		if (fm_set_fre(c->fm, (u16)f))
			radio_add(c, f);
		nap();
		if (f % 50 == 0) {
			m->n = c->fm_n + 2;
			m->sel = c->fm_n;
			draw_menu(c, m);
		}
	}
	radio_save(c);
	m->sel = 0;
	radio_tune(c, c->fm_n ? c->fm_pre[0] : FM_LOW);
}

static void radio(struct ctx *c)
{
	struct menu m;
	s32 a, redraw = 1, i;
	radio_load(c);
	if (c->s_kind != S_RADIO && !radio_on(c)) {
		notice(c, "NO RADIO", "THE FM CHIP DID", "NOT ANSWER");
		return;
	}
	zero(&m, sizeof m);
	m.title = "RADIO";
	m.name = radio_row;
	m.mark = radio_mark;
	m.head = radio_head;
	m.sel = c->fm_sel;
	m.top = c->fm_top;
	for (;;) {
		m.n = c->fm_n + 2;
		if (m.sel >= m.n)
			m.sel = m.n - 1;
		if (redraw) {
			draw_menu(c, &m);
			redraw = 0;
		}
		a = menu_wait(c, &redraw);
		switch (a) {
		case A_UP: case A_PREV:
		case A_DOWN: case A_NEXT:
			m.sel = (m.sel + (a == A_UP || a == A_PREV ? m.n - 1 : 1)) % m.n;
			if (m.sel < c->fm_n)
				radio_tune(c, c->fm_pre[m.sel]);
			break;
		case A_LEFT:
		case A_RIGHT:
			radio_tune(c, c->fm_freq + (a == A_LEFT ? -10 : 10));
			break;
		case A_MUTE:
			knob(c, a);
			break;
		case A_OK:
			if (m.sel == c->fm_n) {
				radio_scan(c, &m);
				break;
			}
			if (m.sel > c->fm_n) {
				snd_stop(c);
				return;
			}
			/* the station that is on: kept, or no longer kept */
			i = radio_find(c, c->fm_freq);
			if (i < 0) {
				radio_add(c, c->fm_freq);
				m.sel = radio_find(c, c->fm_freq);
				if (m.sel < 0)
					m.sel = 0;          /* thirty are kept: no room */
			} else {
				for (c->fm_n--; i < c->fm_n; i++)
					c->fm_pre[i] = c->fm_pre[i + 1];
			}
			radio_save(c);
			break;
		case A_BACK:
			c->fm_sel = (u8)m.sel;
			c->fm_top = (u8)m.top;
			return;
		}
	}
}

/* ---------- videos ---------- */

/* Shows on a shelf (left/right), then a show's episodes (up/down). Up or
 * Back on the shelf is the way to the home menu. */
static void library(struct ctx *c)
{
	s32 a, n, list = 0, redraw = 1;
	u32 poll = now();
	c->sel = 0;
	for (;;) {
		if (c->lib_kind != L_VIDEO || c->nv <= 0)
			return;
		if (redraw) {
			if (list)
				draw_list(c);
			else
				draw_shelf(c);
			redraw = 0;
		}
		a = menu_wait(c, &redraw);
		if (a == A_NONE) {
			/* notice a card being taken out: nothing on it opens */
			if (now() - poll > 1000) {
				poll = now();
				if (!lib_alive(c)) {
					lib_free(c);
					return;
				}
			}
			continue;
		}
		n = ep_count(c);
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
			case A_UP: case A_BACK:
				return;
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
	}
}

static void videos(struct ctx *c)
{
	if (lib_wait(c, L_VIDEO) > 0)
		library(c);
}

/* ---------- home ---------- */

static const char *const home_names[] = { "VIDEOS", "MUSIC", "RADIO", "SLEEP SOUNDS" };
static const char *home_row(struct ctx *c, s32 i) { (void)c; return home_names[i]; }
static s32 home_mark(struct ctx *c, s32 i) { return i > 0 && c->s_kind == i; }

/* The four things the speaker does. Returns the one chosen. */
static s32 home(struct ctx *c)
{
	struct menu m;
	struct sys_time st;
	char clk[8], foot[40];
	s32 a, redraw = 1;
	u32 drawn = 0;
	zero(&m, sizeof m);
	m.title = "TOOVII";
	m.n = 4;
	m.sel = c->home_sel;
	m.name = home_row;
	m.mark = home_mark;
	m.big = 1;
	for (;;) {
		if (redraw || now() - drawn >= 5000) {
			const char *what = playing(c);
			now_clock(c, &st);
			m.corner = clock_ok(&st) ? (hhmm(clk, &st), clk) : " ";
			m.foot = what ? (scopy(foot, what, sizeof foot - 1), foot) : 0;
			draw_menu(c, &m);
			drawn = now();
			redraw = 0;
		}
		a = menu_wait(c, &redraw);
		switch (a) {
		case A_UP: case A_PREV:
			m.sel = (m.sel + 3) % 4;
			break;
		case A_DOWN: case A_NEXT:
			m.sel = (m.sel + 1) % 4;
			break;
		case A_OK: case A_MUTE: case A_RIGHT:
			c->home_sel = (u8)m.sel;
			return m.sel;
		}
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
	s32 n, sec;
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
	c->a_end = 1;
	c->start_ms = now();
	c->key_ms = c->start_ms;
	c->house_ms = c->start_ms;
	c->bt_ms = c->start_ms;
	/* Start quiet: the knob level from last time, but never above a quarter
	 * of full volume, so a loud setting never greets you at power-on. */
	n = app_audio_get_volume(1);
	if (n < 0 || n > VOL_START)
		n = VOL_START;
	set_volume(c, n);
	CTX_SLOT = &c->k;
	/* Straight to the videos when the card has some, as before; the card
	 * can take a moment to mount after power-on. Otherwise the home menu. */
	since = now();
	while ((n = lib_load(c, L_VIDEO)) < 0 && now() - since < 2500)
		wait_ms(c, 250);
	sec = n > 0 ? 0 : home(c);
	for (;;) {
		switch (sec) {
		case 0: videos(c); break;
		case 1: music(c); break;
		case 2: radio(c); break;
		default: sleep_sounds(c); break;
		}
		c->key_ms = now();
		sec = home(c);
	}
}
