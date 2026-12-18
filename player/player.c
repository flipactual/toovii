/*
 * Toovii player: a standalone microSD video player for the Divoom Tiivoo-2.
 *
 * It runs in place of Divoom's screen task ("dm_lcd_queue") inside the stock
 * firmware. Divoom's display state machine is switched off by the patch, so
 * nothing else draws: no boot logo, clock, menus or pop-ups. The player owns
 * the 160x128 screen and every key, plays sound through the stock MP3
 * decoder, and reads its videos from the card's VIDEOS folder.
 *
 * Card layout (written by tools/toovii-add):
 *   VIDEOS/LIBRARY.TXT   one line per video: "V0001.TVV|TITLE"
 *   VIDEOS/V0001.TVV     header, raw 160x128 RGB565 frames, CBR MP3
 *
 * Build: player/build.sh (needs the Jieli pi32v2 toolchain). The same file
 * builds on a Mac with -DHOST for the offline test in player/host/.
 */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int s32;

#ifdef HOST
#include "host/host.h"
#else
/* Stock firmware functions. Their addresses are in syms.ld. */
void *fopen(const char *path, const char *mode);
int fread(void *f, void *buf, u32 len);
int fseek(void *f, int off, int orig);
int fclose(void *f);
void *zalloc(u32 n);
void *malloc(u32 n);
void free(void *p);
void os_time_dly(u32 ticks);
u32 timer_get_ms(void);
void app_audio_set_volume(u8 state, s32 vol, u8 fade);
s32 app_audio_get_volume(u8 state);
/* Jieli's digital volume stage (RAM code): the only thing that sets how loud
 * one decoder's stream is. See set_volume. */
void *dvol_open(const void *cfg);                 /* 0 when out of memory */
int dvol_set(void *dvol, u32 channels, u32 level);
void dvol_close(void *dvol);                      /* frees it; takes 0 */
void stream_del_entry(void *entry);
#define DVOL_ENTRY(d) ((void *)((u8 *)(d) + 24))
/* Divoom's music volume curve, 17 gains for levels 0..16, 16384 = full */
#define VOL_TABLE ((const u16 *)0x60c24f0)
void lcd_cmd(u8 c);
void lcd_data(u8 d);
volatile u32 *gpio_out_reg(u32 gpio);
/* Divoom's LCD driver ("imd"), as its ui task uses it on a normal boot */
void imd_wait(void);                              /* until the last frame is sent */
void imd_area(u32 x0, u32 x1, u32 y0, u32 y1);    /* window for the next draw */
void imd_draw(void *buf);                         /* starts sending; returns at once */
/* What LVGL's task loop did besides drawing, which the player must now do */
void wdt_clear(void);                             /* feeds the hardware watchdog */
int os_taskq_accept(int argc, u32 *argv);         /* 13 when a message was taken */
void lcd_dma_send(void *buf, u32 len);
int lcd_dma_done(void);
void lcd_dma_clear(void);
void lcd_cs(u32 high);
void backlight_on(void);
void *file_app_create(const char *name, u8 mix);
int file_app_open(void *fd);
void file_app_stop(void *fd);
int file_app_evt(void *priv, int event, int *param);
void power_on_pic_over(void);
void divoom_power_off(void);
void soft_poweroff(u32 arg);
void hci_connectable_control(u8 en);
void hci_discoverable_control(u8 en);
void ble_adv_enable(u8 en);
void *divoom_malloc(u32 n, const char *func, u32 line);
void set_brightness(u32 percent);
u8 saved_brightness(void);
/* The screen task's own frame buffer (Divoom's init allocates it, 41088 bytes,
 * and sends it once before the task starts): [[0x124F70 + 1080] + 0]. */
/* The ui task's two 160x128 LVGL draw buffers (set up at 0x605cf1a). LVGL
 * never runs once the player has taken over its task, so they are ours. */
#define SCREEN_BUF ((u8 *)0x10FB86)
#define SCREEN_BUF2 ((u8 *)0x119B86)
#define CTX_SLOT (*(struct ctx *volatile *)0x1252D0)
/* Backlight level set_brightness last applied (percent). */
#define BL_LEVEL (*(volatile u32 *)(0x10B100 + 32))
#define IDLE_STATE (*(u32 **)(0x124F70 + 736))
/* struct audio_dec_file_app_hdl and struct audio_dec_app_hdl, as the stock code lays them out */
#define DECP u8 *
#define FD_DEC(fd) (((u8 **)(fd))[0])
#define FD_FLAG(fd) (((u32 *)(fd))[2])
#define FD_FILE(fd) (((void **)(fd))[3])
#define DEC_TYPE(d) (*(u32 *)((d) + 432))
#define DEC_EVT(d) (*(void **)((d) + 452))
#define DEC_HDL(d) (*(void **)((d) + 496))
#define DEC_OPS(d) (*(const void **)((d) + 500))
#endif

#include "font.h"

#define W 160
#define H 128
#define FRAME (W * H * 2)
#define MAGIC 0x54565631        /* "TVV1" */
#define MAX_VIDEOS 200
#define LIB_MAX 12288
#define CHUNK 4096
#define DIR "storage/sd1/C/VIDEOS/"
#define VOL_MAX 16
#define VOL_START (VOL_MAX / 4)   /* highest level at power-on */
#define OSD_MS 2500

/* RGB565, stored big-endian: the panel takes the high byte first. */
#define RGB(r, g, b) ((((r) & 0xf8) << 8) | (((g) & 0xfc) << 3) | ((b) >> 3))
#define BE(c) ((u16)((((c) & 0xff) << 8) | ((c) >> 8)))
#define C_BLACK BE(RGB(0, 0, 0))
#define C_WHITE BE(RGB(255, 255, 255))
#define C_GREY BE(RGB(150, 150, 150))
#define C_DIM BE(RGB(70, 70, 70))
#define C_BAR BE(RGB(0, 0, 0))
#define C_ACCENT BE(RGB(240, 240, 240))
#define C_MARK BE(RGB(240, 110, 30))      /* Sony-style orange, used sparingly */
#define C_SEL BE(RGB(60, 60, 60))

enum { K_IO = 0, K_AD = 1, K_RDEC = 6 };
enum { E_CLICK = 0, E_LONG = 1, E_HOLD = 2, E_UP = 3, E_DOUBLE = 4, E_TRIPLE = 5 };
enum {
	A_NONE, A_UP, A_DOWN, A_LEFT, A_RIGHT, A_OK, A_BACK,
	A_NEXT, A_PREV, A_VOLDN, A_MUTE, A_VOLUP, A_POWER   /* knob(): down, mute, up in a row */
};

struct key_event { u8 init; u8 type; u16 event; u32 value; };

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

struct video { char *name; char *title; u8 show; };

/* What dvol_open copies (16 bytes), and what a decoder hands its event
 * callback while it builds its stream (event 10). */
struct dvol_cfg { u8 level, max, channels, fade; u16 fade_points, fade_step; const u16 *gains; u32 wide; };
struct stream_list { void **entry; u16 n, max; };

struct ctx {
	u32 magic;
	volatile u8 kh, kt;
	u32 kq[16];
	u32 lastk;              /* TEST: last raw key, shown in the library */
	u8 *fb[2];
	u8 back;
	u8 dma;
	u32 start_ms;
	u32 house_ms;
	u32 bt_ms;
	u8 bt_n;
	s32 vol;
	u8 mute;                /* the knob's press: level 0 until it is pressed or turned */
	/* library */
	char *lib;
	struct video v[MAX_VIDEOS];
	s32 nv;
	char *shows[MAX_VIDEOS];  /* show names, in order of first appearance */
	s32 ns;
	s32 shw;                  /* the show on the shelf */
	s32 sel;                  /* the episode within it */
	s32 top;
	u32 vol_until;            /* the menu shows the volume until then */
	/* playback */
	void *vf;
	struct tvv hd;
	void *afd;
	void *dvol;             /* the volume stage of the sound that is open */
	struct ahdl ah;
	volatile u8 a_end;
	volatile u8 a_err;
	u8 bright;          /* backlight percent we keep */    /* 1 decoder not created, 7 decoder failed to start */
	u8 paused;
	u32 clk_ms;         /* wall time at which clk_pos was true */
	u32 clk_pos;        /* playback position at clk_ms */
	u32 delay_ms;
	u32 pause_pos;
	s32 shown, loaded;
	u32 osd_until;
	u8 osd_drawn;
	char path[64];
};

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

static u32 slen(const char *s)
{
	u32 n = 0;
	while (s[n])
		n++;
	return n;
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

static void lcd_push(struct ctx *c, u8 *buf)
{
	lcd_wait(c);
	lcd_send(buf);
	c->dma = 1;
}

static u8 *backbuf(struct ctx *c)
{
	if (!c->fb[1])
		lcd_wait(c);    /* one buffer: let the last frame finish sending */
	return c->fb[c->back];
}

static void show(struct ctx *c)
{
	lcd_push(c, c->fb[c->back]);
	if (c->fb[1])
		c->back ^= 1;
}

static void fill(u8 *fb, s32 x, s32 y, s32 w, s32 h, u16 col)
{
	s32 i, j;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > W) w = W - x;
	if (y + h > H) h = H - y;
	for (j = 0; j < h; j++) {
		u16 *p = (u16 *)(fb + ((y + j) * W + x) * 2);
		for (i = 0; i < w; i++)
			p[i] = col;
	}
}

/* Draws text in the 5x7 font, 6 px per character at scale 1. */
static s32 text(u8 *fb, s32 x, s32 y, const char *s, u16 col, s32 sc, s32 maxw)
{
	s32 x0 = x;
	while (*s) {
		u8 ch = (u8)*s++;
		const u8 *g;
		s32 cx, cy;
		if (ch >= 'a' && ch <= 'z')
			ch -= 32;
		if (ch >= 4 && (ch < 32 || ch >= 96))
			ch = ' ';
		if (ch >= 32)
			ch -= 28;           /* font5x7 holds 0..3, then 32..95 */
		if (maxw && x + 6 * sc - x0 > maxw)
			break;
		g = font5x7 + ch * 5;
		for (cx = 0; cx < 5; cx++)
			for (cy = 0; cy < 7; cy++)
				if (g[cx] & (1 << cy))
					fill(fb, x + cx * sc, y + cy * sc, sc, sc, col);
		x += 6 * sc;
	}
	return x;
}

static s32 text_w(const char *s, s32 sc) { return (s32)slen(s) * 6 * sc - sc; }

static void center(u8 *fb, s32 y, const char *s, u16 col, s32 sc)
{
	text(fb, (W - text_w(s, sc)) / 2, y, s, col, sc, 0);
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

/*
 * Called from the stock key scanner for every key event, through the
 * trampoline in stub.s. Returns 0 to keep the event from Divoom.
 */
int player_key(struct key_event *e)
{
	struct ctx *c = CTX_SLOT;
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
	while (c->kt != c->kh) {
		u32 k = c->kq[c->kt];
		s32 a;
		c->kt = (c->kt + 1) & 15;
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
	struct ctx *c = CTX_SLOT;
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
}

/* Starts the sound at pos_ms, rounded down to an MP3 frame. Returns that position. */
static u32 audio_start(struct ctx *c, u32 pos_ms)
{
	struct tvv *hd = &c->hd;
	u32 fus8 = hd->afr_us / 8, idx;
	DECP dec;
	void *fd, *d;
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
	fd = d ? file_app_create(c->path, 1) : 0;
	if (!fd) {
		dvol_close(d);
		c->a_err = 1;
		return pos_ms;
	}
	c->dvol = d;
	dvol_set(d, 0xffff, c->mute ? 0 : c->vol);
	c->ah.f = FD_FILE(fd);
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

static void lib_free(struct ctx *c)
{
	if (c->lib)
		free(c->lib);
	c->lib = 0;
	c->nv = 0;
}

static int video_open(struct ctx *c, s32 i);
static void video_close(struct ctx *c);
static int read_frame(struct ctx *c, s32 f, u8 *buf);

static s32 same(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == *b;
}

/* Returns -1 when there is no card (or no VIDEOS/LIBRARY.TXT), else the count.
 * Lines are NAME|SHOW|EPISODE, or NAME|TITLE for a one-video show. */
static s32 lib_load(struct ctx *c)
{
	void *f;
	s32 n, i, k;
	char *p, *end;
	lib_free(c);
	c->ns = 0;
	f = fopen(DIR "LIBRARY.TXT", "r");
	if (!f)
		return -1;
	c->lib = malloc(LIB_MAX + 1);
	if (!c->lib) {
		fclose(f);
		return -1;
	}
	n = fread(f, c->lib, LIB_MAX);
	fclose(f);
	if (n < 0)
		n = 0;
	c->lib[n] = 0;
	p = c->lib;
	end = c->lib + n;
	i = 0;
	while (p < end && i < MAX_VIDEOS) {
		char *line = p, *bar = 0, *bar2 = 0, *show;
		while (p < end && *p != '\n' && *p != '\r') {
			if (*p == '|') {
				if (!bar)
					bar = p;
				else if (!bar2)
					bar2 = p;
			}
			p++;
		}
		while (p < end && (*p == '\n' || *p == '\r'))
			*p++ = 0;
		if (*line == '#' || !bar || bar == line)
			continue;
		*bar = 0;
		if (bar2)
			*bar2 = 0;
		c->v[i].name = line;
		show = bar[1] ? bar + 1 : line;
		c->v[i].title = bar2 && bar2[1] ? bar2 + 1 : show;
		for (k = 0; k < c->ns && !same(c->shows[k], show); k++)
			;
		if (k == c->ns)
			c->shows[c->ns++] = show;
		c->v[i].show = (u8)k;
		i++;
	}
	c->nv = i;
	if (c->shw >= c->ns)
		c->shw = 0;
	return i;
}

/* Episodes of the show on the shelf: how many, and which video the k-th is. */
static s32 ep_count(struct ctx *c)
{
	s32 i, n = 0;
	for (i = 0; i < c->nv; i++)
		n += c->v[i].show == c->shw;
	return n;
}

static s32 ep_video(struct ctx *c, s32 k)
{
	s32 i;
	for (i = 0; i < c->nv; i++)
		if (c->v[i].show == c->shw && k-- == 0)
			return i;
	return 0;
}

/* Design B. Shows: the first episode's still fills the screen, a band at the
 * bottom names the show. Episodes: the selected episode's still across the
 * top half, the list below. */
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

/* A show's still, halved to 80x64, with its left edge at x (clipped to the
 * screen); the neighbours (dim) at half brightness. tmp takes the frame. */
static void card(struct ctx *c, u8 *fb, u8 *tmp, s32 show, s32 x0, s32 dim)
{
	u16 *d = (u16 *)fb, *s = (u16 *)tmp;
	s32 i, x, y;
	for (i = 0; i < c->nv && c->v[i].show != show; i++)
		;
	if (!still(c, i, tmp))
		return;
	for (y = 0; y < 64; y++)
		for (x = 0; x < 80; x++) {
			u16 p = s[y * 2 * W + x * 2];
			if (x0 + x < 0 || x0 + x >= W)
				continue;
			if (dim)        /* big-endian RGB565: halve each channel */
				p = BE((BE(p) >> 1) & 0x7bef);
			d[(y + SHELF_Y) * W + x0 + x] = p;
		}
}

static void draw_shelf(struct ctx *c)
{
	u8 *fb = backbuf(c), *tmp = c->fb[c->back ^ 1];
	char t[16], *e;
	s32 n = ep_count(c), k;
	lcd_wait(c);            /* the other buffer is free once it has been sent */
	fill(fb, 0, 0, W, H, C_BLACK);
	fill(fb, 39, SHELF_Y - 1, 82, 66, C_ACCENT);
	fill(fb, 40, SHELF_Y, 80, 64, C_BAR);
	if (tmp) {
		if (c->ns > 1)
			for (k = -1; k <= 1; k += 2)
				card(c, fb, tmp, (c->shw + k + c->ns) % c->ns, 40 + k * 84, 1);
		card(c, fb, tmp, c->shw, 40, 0);
	}
	fill(fb, 0, H - 30, W, 30, C_BAR);
	fill(fb, 0, H - 30, W, 1, C_DIM);
	text(fb, 5, H - 24, c->shows[c->shw], C_WHITE, 1, W - 10);
	e = num(t, n, 1);
	scat(e, n == 1 ? " VIDEO" : " EPISODES");
	text(fb, 5, H - 12, t, C_GREY, 1, 0);
	corner(c, fb, H - 12, c->shw, c->ns, C_GREY);
	show(c);
}

#define B_ROWS 4
#define B_TOP 66
#define B_ROW 15
static void draw_list(struct ctx *c)
{
	u8 *fb = backbuf(c);
	s32 i, n = ep_count(c);
	if (c->sel < c->top)
		c->top = c->sel;
	if (c->sel >= c->top + B_ROWS)
		c->top = c->sel - B_ROWS + 1;
	/* the middle of the frame (rows 38..88) under the title bar */
	if (still(c, ep_video(c, c->sel), fb))
		for (i = 0; i < 51 * W * 2; i++)
			fb[i + 13 * W * 2] = fb[i + 38 * W * 2];
	fill(fb, 0, 0, W, 13, C_BAR);
	fill(fb, 0, 64, W, H - 64, C_BLACK);
	fill(fb, 0, 64, W, 1, C_DIM);
	text(fb, 4, 3, c->shows[c->shw], C_ACCENT, 1, W - 40);
	for (i = 0; i < B_ROWS && c->top + i < n; i++) {
		s32 k = c->top + i, y = B_TOP + i * B_ROW;
		u16 fg = C_GREY;
		if (k == c->sel) {
			fill(fb, 0, y, W, B_ROW - 1, C_SEL);
			fill(fb, 0, y, 2, B_ROW - 1, C_MARK);
			fg = C_WHITE;
		}
		text(fb, 5, y + 4, c->v[ep_video(c, k)].title, fg, 1, W - 10);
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
	char *e = scat(c->path, DIR);
	scat(e, c->v[i].name);
	video_close(c);
	c->vf = fopen(c->path, "r");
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
			message(c, "CAN'T PLAY", c->v[ep_video(c, k)].title, "IS IT ON THE CARD?");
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
			/* notice a card being taken out */
			if (now() - poll > 2000) {
				void *f = fopen(DIR "LIBRARY.TXT", "r");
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

/* Sends one frame without the player's state: used before it exists. */
static void raw_push(u8 *buf)
{
	lcd_send(buf);
}

/* The system heap (zalloc/malloc) is small once Divoom has booted; Divoom's
 * own allocator takes big blocks from its second heap. Try both. */
static void *alloc(u32 n)
{
	void *p = divoom_malloc(n, 0, 0);
	if (!p)
		p = malloc(n);
	return p;
}

/*
 * Start-up marks: a small coloured square per step along the top edge,
 * sent straight to the panel from the stack, so they show even when no
 * frame buffer exists. A run on the speaker then shows how far start-up got.
 */
void player_main(void *arg)
{
	u8 *sb = SCREEN_BUF;
	struct ctx *c;
	s32 n;
	u32 since, bl;
	(void)arg;
	/* First thing on screen, before any allocation can fail. */
	if (sb) {
		fill(sb, 0, 0, W, H, C_BLACK);
		center(sb, 40, "TOOVII", C_WHITE, 2);
		raw_push(sb);
	}
	/* Divoom's display code, now switched off, used to set the backlight
	 * level; backlight_on alone re-applies a level that was never set. */
	backlight_on();
	bl = saved_brightness();
	if (bl < 10 || bl > 100)
		bl = 60;
	set_brightness(bl);
	c = zalloc(sizeof(struct ctx));
	if (!c) {
		c = alloc(sizeof(struct ctx));
		for (n = 0; c && n < (s32)sizeof(struct ctx); n++)
			((u8 *)c)[n] = 0;
	}
	if (!c) {
		if (sb) {
			center(sb, 72, "OUT OF MEMORY", C_GREY, 1);
			raw_push(sb);
		}
		for (;;)
			nap();
	}
	c->magic = MAGIC;
	c->bright = bl;
	c->fb[0] = sb;
	c->fb[1] = SCREEN_BUF2;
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
	CTX_SLOT = c;
	if (!c->fb[0])
		for (;;)
			nap();
	power_on_pic_over();    /* let Divoom's main task finish booting */
	since = now();
	for (;;) {
		n = lib_load(c);
		if (n > 0) {
			library(c);
			since = now();
			continue;
		}
		/* the card can take a moment to mount after power-on */
		if (now() - since > 2500 || n == 0) {
			if (n == 0)
				message(c, "NO VIDEOS", "ADD VIDEOS ON A MAC", "WITH TOOVII-ADD");
			else
				message(c, "INSERT CARD", "MICROSD CARD WITH", "VIDEOS FROM TOOVII-ADD");
		}
		wait_ms(c, 1000);
	}
}
