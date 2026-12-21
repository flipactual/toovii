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

#ifdef HOST
#include "host/host.h"
#else
/* Stock firmware functions. Their addresses are in stock.ld. */
void *fopen(const char *path, const char *mode);
int fread(void *f, void *buf, u32 len);
int fseek(void *f, int off, int orig);
int fclose(void *f);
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
/* struct audio_dec_file_app_hdl and struct audio_dec_app_hdl, as the stock code lays them out */
#define DECP u8 *
#define FD_DEC(fd) (((u8 **)(fd))[0])
#define FD_FLAG(fd) (((u32 *)(fd))[2])
#define FD_FILE(fd) (((void **)(fd))[3])
#define DEC_TYPE(d) (*(u32 *)((d) + 432))
#define DEC_EVT(d) (*(void **)((d) + 452))
#define DEC_HDL(d) (*(void **)((d) + 496))
#define DEC_OPS(d) (*(const void **)((d) + 500))

#define BIN_ENTRY(h) (CODE_BASE + sizeof(struct bin_hdr) + (h)->entry)
#endif

#define BIN_BASE 0x119B90                         /* CODE_BASE on the speaker */
#define CODE_MAX 0x8FF0                           /* CODE_BASE .. SCRATCH */
#define SCRATCH_SIZE 4096
#define FSEL_BY_NUMBER 5

/* TOOVII.BIN: this header, then the code. */
#define BIN_PATH "storage/sd1/C/TOOVII.BIN"
#define BIN_MAGIC 0x4E425654                      /* "TVBN" */
#define BIN_ABI 1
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
struct keyq {
	u32 magic;
	volatile u8 kh, kt;
	u32 kq[16];     /* type << 16 | event << 8 | value */
};

#include "font.h"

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
 * Draws text in the 5x7 font, 6 px per character at scale 1; at most n
 * characters when n is not 0. The font has capitals only: small letters are
 * drawn as capitals, and what it lacks as a space.
 */
static s32 text(u8 *fb, s32 x, s32 y, const char *s, u16 col, s32 sc, s32 n)
{
	while (*s) {
		u8 ch = (u8)*s++;
		const u8 *g;
		s32 cx, cy;
		if (ch >= 'a' && ch <= 'z')
			ch -= 32;
		if (ch >= 4 && ch < 32)
			ch = ' ';
		if (ch >= 32)
			ch = ch >= 127 ? 4 : ch >= 123 ? ch - 54 : ch - 28;      /* 0..3, 32..96, 123..126 */
		g = font5x7 + ch * 5;
		for (cx = 0; cx < 5; cx++)
			for (cy = 0; cy < 7; cy++)
				if (g[cx] & (1 << cy))
					fill(fb, x + cx * sc, y + cy * sc, sc, sc, col);
		x += 6 * sc;
		if (n && !--n)
			break;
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

static s32 text_w(const char *s, s32 sc) { return (s32)slen(s) * 6 * sc - sc; }

static void center(u8 *fb, s32 y, const char *s, u16 col, s32 sc)
{
	text(fb, (W - text_w(s, sc)) / 2, y, s, col, sc, 0);
}
