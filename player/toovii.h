/*
 * Shared by the two halves of the Toovii player:
 *
 *   loader.c  the small part that stays in the speaker's flash. It takes the
 *             screen task and every key, reads TOOVII.BIN from the card into
 *             RAM, checks it and runs it.
 *   player.c  the player itself, TOOVII.BIN: linked to run at CODE_BASE.
 *
 * What the two agree on (BIN_ABI): the header below, the RAM addresses, the
 * key queue at the start of the player's state, and that the loader has
 * already set the backlight and told Divoom's main task to finish booting.
 */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int s32;
typedef signed char s8;
typedef short s16;

#ifdef HOST
#include "host/host.h"
#else
/* Stock firmware functions. Their addresses are in stock.ld. */
void *fopen(const char *path, const char *mode);
int fread(void *f, void *buf, u32 len);
int fseek(void *f, int off, int orig);
int fclose(void *f);
int fwrite(void *f, const void *buf, u32 len);    /* as Divoom's song list is written (0x60151fc) */
int flen(void *f);                                /* the file's length (0x6199d9e, 0x6027642) */
/* The stock folder scan, as Divoom's song list uses it on the card (0x605249e) */
void *fscan(const char *path, const char *args, u32 depth);   /* 0 when there is no such folder */
void fscan_release(void *fs);
void *fselect(void *fs, int mode, int arg);                   /* an open file, or 0 */
int fget_name(void *f, u8 *buf, int len);
int fget_path(void *f, void *fs, u8 *buf);                    /* buf is 2048 bytes */
#define FS_COUNT(fs) (*(u16 *)((u8 *)(fs) + 68))              /* files the scan found */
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
/* Divoom's LCD driver ("imd"), as its ui task uses it on a normal boot */
void imd_wait(void);                              /* until the last frame is sent */
void imd_area(u32 x0, u32 x1, u32 y0, u32 y1);    /* window for the next draw */
void imd_draw(void *buf);                         /* starts sending; returns at once */
/* What LVGL's task loop did besides drawing, which the player must now do */
void wdt_clear(void);                             /* feeds the hardware watchdog */
int os_taskq_accept(int argc, u32 *argv);         /* 13 when a message was taken */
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
void pc_limit1(u32 low, u32 high);                /* 0x136c96: where code may run in RAM */
/*
 * The stock decoder object inside a struct audio_dec_app_hdl, and what the
 * stock code itself does with it: the position (0x619bc20), pause and resume
 * of one that is playing (0x6199a04, 0x61999d4..0x61999e2).
 */
int dec_play_time(void *decoder);                 /* seconds; negative before it runs */
int dec_pause(void *decoder);
int dec_start(void *decoder);
void mix_ch_pause(void *ch, u32 pause);
/* The clock (0x6022da8): what was last set, kept by the chip's own power domain. */
void rtc_now(void *sys_time);
/* The FM chip's driver (rda5807, the one entry of the table at 0x6134fe0) and
 * the board's two FM switches, as Divoom's radio (0x6054368) uses them. */
u8 fm_read_id(void *dev);                         /* 1: the chip answered */
u8 fm_init(void *dev);
u8 fm_close(void *dev);
u8 fm_set_fre(void *dev, u16 fre);                /* 10 kHz units; 1: a station is there */
u8 fm_mute(void *dev, u8 mute);
void soft_iic_init(u32 bus);
void fm_power(u32 on);                            /* 0x60982d8: PG00 */
void fm_amp(u32 normal);                          /* 0x60982ba: 0 while the radio is on */
void linein_close(void);                          /* 0x605410e */
void clock_add(u32 what);
int dec_add_wait(void *task, void *wait);
int out_channels(void);
void linein_wait(void);                           /* 0x60588d8: the stock handler that builds the stream */
/* Round 1 of review (findings/07, "Review round 1") */
int is_reset_source(u32 index);                   /* 0x6189614: 1 when the last reset was of this kind */
void app_clock_192(void);                         /* 0x602586e: what every Divoom app does on entry: "sys" to 192 MHz */
int dec_forward(void *decoder);                   /* 0x61923b8: 3 s on, when the decoder can; -22 when it cannot */
int dec_rewind(void *decoder);                    /* 0x61923ce: 3 s back */
/* Divoom's named volume stages (RAM code): every stage whose name starts
 * with this is set to the level, as app_audio_set_volume does at 0x602232a
 * after it has stored the level for the next power-on (which this does not). */
void dvol_set_named(void *list, const char *name, u32 level, u32 fade);  /* 0x13f7ac */
void *dvol_find(void *list, const char *name);    /* 0x13f808: the stage of exactly this name, or 0 */
#define DVOL_LIST (*(void **)(DIVOOM + 512))
#define MUSIC_NAME ((const char *)0x60B7153)      /* "music", the string the stock call passes */
#define LINEIN_NAME ((const char *)0x60B87CE)     /* "music_linein", the name the radio's stage is given (0x6058bc4) */
#define FM_ON (DIVOOM[436])                       /* 1 while the radio is on (0x605437a): keeps the chip from sleeping (0x6056398) */
/* Divoom's voices ("poweroff.mp3" when the battery is flat, 0x60672e8) are
 * skipped when this setting is 0 (0x60276b0, 0x60672ec). */
#define VOICE_CFG (*(u8 **)(DIVOOM + 1004))
/* A pointer inside a stock block. */
#define PSET(addr, v) (*(void **)(addr) = (void *)(v))
#define PGET(addr) (*(void **)(addr))
#define DIVOOM ((u8 *)0x124F70)
#define LINEIN_DEC (*(u8 **)(DIVOOM + 544))
#define FM_BAND (*(u32 *)(DIVOOM + 444))          /* 0: 87-108 MHz (0x6000af4) */
#define FM_RSSI (DIVOOM[1510] >> 1)               /* the status byte set_fre tests bit 0 of (0x6000b46) */
#define DEC_TASK ((void *)(DIVOOM + 2684))
/* The names of Divoom's own sounds: 8 PCM (0x6025a50) and the tone table from "Sleep_White_Noise.mp3" on */
#define PCM_NAMES ((const char *const *)0x60c1018)
#define TONE_NAMES ((const char *const *)0x60d6a50)
/*
 * The ui task's two 160x128 LVGL draw buffers (set up at 0x605cf1a,
 * 0x10FB86 and 0x119B86, 40960 bytes each). LVGL never runs once the loader
 * has taken over its task, so they are ours: the first is the screen, the
 * second holds the player's code and a little scratch space.
 */
#define SCREEN_BUF ((u8 *)0x10FB86)
#define CODE_BASE ((u8 *)0x119B90)
#define SCRATCH ((u8 *)0x122B80)                  /* SCRATCH_SIZE bytes, ends at 0x123B80 */
#define CTX_SLOT (*(struct keyq *volatile *)0x1252D0)
/* Backlight level set_brightness last applied (percent). */
#define BL_LEVEL (*(volatile u32 *)(0x10B100 + 32))
#define IDLE_STATE (*(u32 **)(0x124F70 + 736))
#define BIN_ENTRY(h) (CODE_BASE + sizeof(struct bin_hdr) + (h)->entry)
#endif

/*
 * struct audio_dec_file_app_hdl (fd) and struct audio_dec_app_hdl (d), as the
 * stock code lays them out. The offline test uses these same offsets on
 * blocks of its own, with 32-bit stand-ins for the pointers (PSET, PGET).
 */
#define DECP u8 *
#define FD_DEC(fd) ((u8 *)PGET(fd))
#define FD_FLAG(fd) (*(u32 *)((u8 *)(fd) + 8))
#define DEC_DECODER(d) ((void *)((d) + 20))       /* the stock decoder object */
#define DEC_TOTAL(d) (*(u32 *)((d) + 48))         /* decoder.fmt.total_time, seconds (0x618b65a) */
#define DEC_MIX(d) ((void *)((d) + 188))
#define DEC_STATE(d) (*(u32 *)((d) + 420))        /* 0x100: paused by the app (0x6199a1a, 0x61999ca) */
#define DEC_TYPE(d) (*(u32 *)((d) + 432))
#define DEC_EVT(d) ((d) + 452)                    /* pointers: PSET */
#define DEC_HDL(d) ((d) + 496)
#define DEC_OPS(d) ((d) + 500)
#define VOICE_PCT 257

#define BIN_BASE 0x119B90                         /* CODE_BASE on the speaker */
#define CODE_MAX 0x8FF0                           /* CODE_BASE .. SCRATCH */
#define SCRATCH_SIZE 4096
#define FSEL_BY_NUMBER 5

/* TOOVII.BIN: this header, then the code. */
#define BIN_PATH "storage/sd1/C/TOOVII.BIN"
#define BIN_MAGIC 0x4E425654                      /* "TVBN" */
#define BIN_ABI 1
/* What the loader hands the player: 0, or this when it runs it again after a
 * crash, with the limit on where code may run taken off. */
#define ARG_OPEN 0x4F50454E                       /* "OPEN" */
struct bin_hdr {
	u32 magic;
	u32 abi;
	u32 base;       /* where the header goes in RAM: CODE_BASE */
	u32 size;       /* bytes after the header */
	u32 sum;        /* FNV-1a of those bytes */
	u32 entry;      /* player_main, counted from the end of the header */
	u32 not_size;   /* ~size */
	u32 version;    /* the build, for people */
};

static u32 fnv1a(const u8 *p, u32 n, u32 h)
{
	while (n--)
		h = (h ^ *p++) * 16777619u;
	return h;
}
#define FNV_START 2166136261u

#define W 160
#define H 128
#define FRAME (W * H * 2)
#define MAGIC 0x54565631        /* "TVV1" */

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

struct key_event { u8 init; u8 type; u16 event; u32 value; };

/*
 * Keys. The stock key scanner hands every event to player_key (in the
 * loader, through key_hook), which puts it here when CTX_SLOT points at a
 * queue with the right magic. The player's state starts with one.
 */
/* Bluetooth is told to stay off no more often than this (see idle() in
 * loader.c). */
#define BT_OFF_MS 2000
struct keyq {
	u32 magic;
	volatile u8 kh, kt;
	u32 kq[16];     /* type << 16 | event << 8 | value */
	u32 bt_ms;      /* the loader: when Bluetooth was last told to stay off */
};

#include "font.h"
#include "icons.h"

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

/*
 * The large sizes: each pixel of the next smaller one doubled, but for the
 * pixels that font.h tells to be the other way round.
 */
struct fix { const u8 *p; s32 left, right; };   /* bytes left; pixels that are right until the next wrong one */
static void fix_next(struct fix *f)
{
	f->right = 0;
	while (f->left && *f->p == 255)
		f->right += 255, f->p++, f->left--;
	if (f->left)
		f->right += *f->p++, f->left--;
	else
		f->right = 1 << 30;
}
/* 1 when the pixel this is asked for, the next one in order, is wrong. */
static s32 fix(struct fix *f)
{
	if (f->right--)
		return 0;
	fix_next(f);
	return 1;
}

/* The glyph number i of font.h, columns g, at sc 2 or 4 (4: digits have a
 * drawing of their own, the rest is size 2 doubled). */
static void big_glyph(u8 *fb, s32 x, s32 y, s32 i, const u16 *g, u16 col, s32 sc)
{
	struct fix b = { big_fix, big_n[i], 0 };
	s32 k, r, cx, w = font_w[i] * 2;
	u32 c;
#ifndef LOADER
	struct fix h = { huge_fix, 0, 0 };
	u8 ch = font_ch[i];
	if (ch == '.')
		ch = '9' + 2;
	if (ch >= '0' && ch <= '9' + 2 && sc == 4) {
		for (k = 0; k < ch - '0'; k++)
			h.p += huge_n[k];
		h.left = huge_n[k];
	}
	fix_next(&h);
#endif
	for (k = 0; k < i; k++)
		b.p += big_n[k];
	fix_next(&b);
	for (cx = 0; cx < w; cx++) {
		for (c = 0, r = 0; r < FONT_ROWS * 2; r++)
			c |= (u32)((g[cx / 2] >> (r / 2) & 1) ^ fix(&b)) << r;
#ifndef LOADER
		if (sc == 4) {
			for (k = 0; k < 2; k++)
				for (r = 0; r < FONT_ROWS * 4; r++)
					if ((s32)(c >> (r / 2) & 1) ^ fix(&h))
						fill(fb, x + cx * 2 + k, y + r, 1, 1, col);
			continue;
		}
#endif
		for (r = 0; r < FONT_ROWS * 2; r++)
			if (c >> r & 1)
				fill(fb, x + cx, y + r, 1, 1, col);
	}
}

/*
 * Draws text in the font of font.h at sc times its size (1, 2 or 4; an icon
 * at any); at most n
 * characters when n is not 0. With fb 0 it only measures. Returns the x
 * after it. Every letter has its own width. y is a line two rows under a
 * glyph's top: capitals have their top at y - 1 and stand on y + 7, "g"
 * hangs down to y + 9. What the font lacks is drawn as a space. The bytes
 * from 0x80 on are the icons (icons.h): all ICON wide and high, as far above
 * the capitals as below, and one character each for n.
 */
static s32 is_icon(char ch) { return (u8)ch >= 0x80 && (u8)ch < 0x80 + N_ICONS; }

static s32 text(u8 *fb, s32 x, s32 y, const char *s, u16 col, s32 sc, s32 n)
{
	while (*s) {
		u8 ch = (u8)*s++;
		const u16 *g = font_cols;
		s32 cx, cy, w = ICON, h = ICON, i = 0;
		if (is_icon(ch)) {
			g = icons[ch - 0x80];
		} else {
			for (; i < (s32)sizeof font_ch && font_ch[i] != ch; i++)
				g += font_w[i];
			if (i == (s32)sizeof font_ch)
				i = 0, g = font_cols;       /* the first one is the space */
			w = font_w[i];
			h = FONT_ROWS;
		}
		if (fb && sc > 1 && h != ICON)
			big_glyph(fb, x, y - 2 * sc, i, g, col, sc);
		else for (cx = 0; fb && cx < w; cx++)
			for (cy = 0; cy < h; cy++)
				if (g[cx] & (1 << cy))
					fill(fb, x + cx * sc, y + (cy - 2) * sc, sc, sc, col);
		x += (w + (h == ICON ? 2 : FONT_GAP)) * sc;
		if (n && !--n)
			break;
#ifndef LOADER
		if (ch >= 32 && ch < 127 && (u8)*s >= 32 && (u8)*s < 127 &&
		    font_kern[(ch - 32) * 12 + (*s - 32) / 8] >> ((*s - 32) & 7) & 1)
			x -= sc;
#endif
	}
	return x;
}

static u32 slen(const char *s)
{
	u32 n = 0;
	while (s[n])
		n++;
	return n;
}

static s32 text_w(const char *s, s32 sc) { return text(0, 0, 0, s, 0, sc, 0) - sc; }

static void center(u8 *fb, s32 y, const char *s, u16 col, s32 sc)
{
	text(fb, (W - text_w(s, sc)) / 2, y, s, col, sc, 0);
}

/*
 * The one place for what the controls do on a screen: lines along the
 * bottom, each a control's picture (white) and a word for what it does
 * there (grey), as game consoles show them. The joystick is drawn as a
 * joystick; arrows after it are the way to push it, none is its press. The
 * Back button is a turned-back arrow. A hint is one to three lines ("\n");
 * what follows a tab is a second column, at the right. Back is at the left of
 * the last line and the joystick's press at its right, as the two controls
 * are under the screen. Only what is not plain from the screen is shown.
 * The scheme is the table in README.md.
 */
#define HINT_LINE 16
static s32 hint_h(const char *hint)
{
	s32 n = 1;
	for (; *hint; hint++)
		if (*hint == '\n')
			n++;
	return n * HINT_LINE + 2;
}
/*
 * Columns. Whatever stands in front of a label (a picture, a track's number)
 * has a column of its own, so that the labels start at the same x in every
 * row: COL_X + COL_W on every screen. The picture is at the column's left.
 */
#define COL_X 3
#define COL_W 19
/* One line of a hint from x on: the pictures in a column COL_W wide; a word
 * that ends in ":" is what to do with the control and is as white as its
 * picture, without the colon; what that does is grey. Stops at a tab, a new
 * line or the end, and returns where; *end is the x after it. fb 0: only that. */
static const char *hint_run(u8 *fb, s32 x, s32 y, const char *hint, s32 *end)
{
	while (*hint && *hint != '\n' && *hint != '\t') {
		s32 n = 1, key;
		if (is_icon(*hint)) {
			text(fb, x, y, hint++, C_WHITE, 1, 1);
			x += COL_W;
			if (*hint == ' ')
				hint++;
			continue;
		}
		while ((u8)hint[n - 1] > ' ' && (u8)hint[n] > ' ')
			n++;
		key = hint[n - 1] == ':';
		x = text(fb, x, y, hint, key ? C_WHITE : C_GREY, 1, n - key);
		hint += n;
	}
	*end = x;
	return hint;
}
/* All the lines of a hint, the first at y. What is set to the right is a
 * column too: it starts where the longest of it has to. */
static void hint_lines(u8 *fb, s32 y, const char *hint)
{
	const char *p;
	s32 right = 0, w;
	for (p = hint; *p; p++)
		if (*p == '\t') {
			hint_run(0, 0, 0, p + 1, &w);
			if (w > right)
				right = w;
		}
	hint = hint_run(fb, COL_X, y, hint, &w);
	while (*hint) {
		if (*hint == '\n')
			hint = hint_run(fb, COL_X, y += HINT_LINE, hint + 1, &w);
		else
			hint = hint_run(fb, W - 2 - right, y, hint + 1, &w);
	}
}
static void hint_strip(u8 *fb, const char *hint)
{
	s32 h = hint_h(hint);
	fill(fb, 0, H - h, W, h, C_BLACK);
	fill(fb, 0, H - h, W, 1, C_DIM);
	hint_lines(fb, H - h + 6, hint);
}

/* A whole-screen message: an icon (large) or none, a word or two, up to two
 * lines, and the controls. */
static void panel(u8 *fb, const char *icon, const char *big, const char *l1, const char *l2, const char *hint)
{
	s32 y = 40;
	fill(fb, 0, 0, W, H, C_BLACK);
	if (icon) {
		center(fb, big ? 14 : 50, icon, C_WHITE, 3);
		y = 50;
	}
	if (big)
		center(fb, y, big, C_WHITE, 2);
	if (l1)
		center(fb, y + 30, l1, C_GREY, 1);
	if (l2)
		center(fb, y + 44, l2, C_GREY, 1);
	if (hint)
		hint_strip(fb, hint);
}
