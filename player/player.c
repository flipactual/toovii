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
#define FADE_MS 60000               /* the sleep timer's last minute: the level goes down to 0, and a key stops it */
#define RAMP_MS 40                  /* a sound comes up a level at a time, this far apart */
#define LOOP_BYTES 0x40000000u      /* a sleep sound is one stream this long: hours without a gap */
#define LIB_BYTES 32768             /* names and the list of videos: about 600 */
#define LIB_SMALL 12288
#define MAX_SHOWS 200
#define NAME_MAX 127
#define CHUNK 4096
#define VOL_MAX 16
#define VOL_START (VOL_MAX / 4)   /* highest level at power-on */
#define OSD_MS 2500
#define SEEK_MAX 0x7fffffffu

enum { L_NONE, L_VIDEO, L_MUSIC };          /* what the library holds */
enum { S_OFF, S_MUSIC, S_RADIO, S_NOISE };  /* the sound that is on, whatever the screen shows; as the home menu's rows */
enum { SRC_FILE, SRC_PCM, SRC_GEN, SRC_LOOP };  /* what the decoder is fed */

enum {
	A_NONE, A_UP, A_DOWN, A_LEFT, A_RIGHT, A_OK, A_BACK,
	A_VOLDN, A_MUTE, A_VOLUP, A_POWER,                    /* knob(): down, mute, up in a row */
	A_HOLD                                              /* the joystick's press, held */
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
	u32 lstart, lspan;      /* SRC_LOOP: the part of the MP3 file that is played round and round */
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
	const char *corner;                         /* at the right of the title's row */
	const char *foot;                           /* a line at the bottom: what plays */
	const char *foot_r;                         /* at the right of that line */
	const char *note;                           /* under the first row while it is the selected one */
	const char *hint;                           /* the hint strip: icons for what the keys do */
	u8 big;                                     /* four high rows */
	u8 nums;                                    /* the names may start with a number: a column of its own */
	u8 plain;                                   /* the title is a hint or the date: grey, one line */
};

struct sys_time { u16 year; u8 month, day, hour, min, sec, pad; };

/*
 * What is known of the card's videos, or of its music: names grow up from the
 * start of blk, files down from its end. Both can be held at once, so the
 * music plays on while the videos are looked through.
 */
struct lib {
	void *fs;               /* the open scan of VIDEOS or MUSIC; files are opened through it */
	u8 kind;                /* L_VIDEO or L_MUSIC while fs is open */
	u8 over;                /* 1: more on the card than fits, not yet said; 2: said */
	u8 *blk;
	u32 size, used;
	s32 nv;
	u16 sfirst[MAX_SHOWS + 1];  /* each show's first video; they are sorted */
	s32 ns;
	s32 shw;                  /* the show on the shelf */
	s32 sel;                  /* the episode within it */
	s32 top;
};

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
	struct lib libs[2];     /* the videos, the music */
	struct lib *lb;         /* the one the screen is about: EP, STR and the rest go through it */
	u8 one_lib;
	u8 rep_a, rep_n;        /* an action still to be given again, and how often */
	u8 want_hold;           /* the screen has a use for a held press (else it is a press) */
	u8 was_video;           /* a video plays, or the one before it has just ended: the next is not new */
	u8 no_rep;              /* a screen where something plays: only left and right repeat */
	u8 fm_hold;             /* the chip stays muted whatever the knob says: it is tuning or scanning */
	u8 src;                 /* what the knob's level belongs to: 0 videos, or S_MUSIC, S_RADIO, S_NOISE */
	s8 src_vol[5];          /* the level each of those was left at since power-on; -1: not used yet ([4]: none yet) */
	u8 too_big;             /* the video that would not open is past what the player can seek in */
	u32 up_ms;              /* when the knob last took the level up */
	u8 up_n;                /* clicks up still to be taken, one every 40 ms */
	u8 src_new;             /* the kind chosen has not been used before, and has not started yet */
	u16 m_keep;             /* the track (+1) that played when the music library had to go */             /* no memory for two: reading one lets go of the other */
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
	u32 hint_until;         /* the controls are shown until then; 0: they are not */
	u8 hint_drawn;
	u8 hint_log;
	u8 knob_said;           /* the knob's line has had its one showing since power on */
	u8 knob_first;          /* ... and this is it */
	/* the sound that plays on while the menus are used */
	u8 s_kind;              /* S_OFF, S_MUSIC, S_RADIO, S_NOISE */
	u8 s_paused;
	u8 s_bad;               /* tracks in a row that would not play */
	u8 a_run;               /* the decoder said it started */
	s32 s_item;             /* the track (a video number in the library) or the sound */
	s32 s_sec;              /* the last position the decoder gave, seconds */
	u8 fade;                /* levels the sleep timer has taken off */
	u8 ramp;                /* the highest level a sound that has just started may be at yet */
	u32 ramp_ms;
	s8 lvl;                 /* the level last given to the stage that is open; -1: none yet */
	s8 saved;               /* the level Divoom last kept for the next power-on; -1: not known */
	u8 fm_muted;            /* what the chip was last told */
	s16 warn;               /* seconds to the sleep timer's power-off as last drawn; -1: no warning shown */
	u8 open;                /* started after a crash, with the code limit off (ARG_OPEN) */
	u32 alive_ms;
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
#define EP(c, i) (((struct ep *)((c)->lb->blk + (c)->lb->size))[-1 - (i)])
#define STR(c, off) ((char *)(c)->lb->blk + (off))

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

/* The test program's log says which screen is up ("screen radio"), so a
 * script can be checked against where its keys went. Nothing on the speaker. */
#ifdef HOST
int printf(const char *, ...);
static const char *host_where;
/* a message's: in capitals */
static void host_message(const char *s)
{
	if (host_where != s) {
		host_where = s;
		printf("screen ");
		for (; *s; s++)
			printf("%c", *s >= 'a' && *s <= 'z' ? *s - 32 : *s);
		printf("\n");
	}
}
#define WHERE(n) do { const char *w_ = (n); if (host_where != w_) { host_where = w_; printf("screen %s\n", w_); } } while (0)
#else
#define WHERE(n) do { } while (0)
#define host_message(s) do { } while (0)
#endif

/*
 * What the hint strip (the last rows of a screen) says. One scheme for all
 * screens, the table in README.md; only what a screen does not show by
 * itself is put there. A control, then what it does: "Press: Pause" is drawn
 * as "Press" in white and "Pause" in grey (hint_run in toovii.h).
 */
/* What the controls do, for hint_strip (toovii.h): the joystick, the way to
 * push it (none: press it), a word; Back at the left of the last line. */
#define H_BACK I_BACK " Back"
#define H_PRESS(what) "\t" I_JOY " Press: " what
#define H_KNOB I_KNOB " Volume  Press: Mute\n"
/* up is the one before, down the next, as in the lists: in words, which
 * readers of the screen at its real size got right where arrow heads on
 * the joystick's picture were too small to tell apart (findings/07) */
#define H_STEP I_UD " Up: Prev  Down: Next\n"
#define HINT_VIDEO(press) I_LR " Seek\n" H_STEP H_BACK H_PRESS(press)
#define HINT_TRACK(press) I_LR " Seek\n" H_STEP H_BACK H_PRESS(press)
#define HINT_SOUND(press) H_STEP H_BACK H_PRESS(press)
/* the radio: up is the station above on the dial, down the one below */
#define H_RADIO I_LR " Tune\t" I_UD " Station\n"
#define HINT_RADIO(hold) H_RADIO I_JOY " Press: Radio off\n" H_BACK "\t" I_JOY " Hold: " hold
#define HINT_RADIO_FULL H_RADIO I_JOY " Press: Radio off\n" H_BACK
#define HINT_RADIO_OFF I_JOY " Press: Radio on\n" H_BACK
#define HINT_OFF I_BACK " Hold: Power off"
#define HINT_CLOSE H_BACK
#define HINT_ASK I_BACK " No" H_PRESS("Yes")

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

static char *num(char *d, u32 v, u32 digits);

/* Seconds until the sleep timer switches the speaker off, in its last
 * minute; -1 at any other time. */
static s32 warn_left(struct ctx *c)
{
	s32 left;
	if (!c->sleep_end)
		return -1;
	left = (s32)(c->sleep_end - now());
	if (left >= FADE_MS)
		return -1;
	return left > 0 ? (left + 999) / 1000 : 0;
}

/* 1 when the warning on the screen is not the one that is due. */
static s32 warn_due(struct ctx *c) { return warn_left(c) != c->warn; }

/* Every screen goes out through here, so the sleep timer's last minute is
 * said on all of them, videos too. */
static void show(struct ctx *c)
{
	s32 w = warn_left(c);
	lcd_wait(c);
	if (w >= 0) {
		/* a key now keeps the speaker on and does nothing else
		 * (next_action), so the screen behind is not shown as if it
		 * could be used: the warning is the whole screen. Over a video
		 * that plays it is two lines, and the video goes on under it. */
		char t[28], *e;
		e = scat(t, I_MOON " Power off in ");
		e = num(e, (u32)w, 1);
		scat(e, " s");
		if (c->vf) {
			fill(c->fb, 0, 0, W, 33, C_BLACK);
			fill(c->fb, 0, 32, W, 1, C_MARK);
			center(c->fb, 5, t, C_WHITE, 1);
			center(c->fb, 20, "Any button: Stay on", C_MARK, 1);
		} else {
			fill(c->fb, 0, 0, W, H, C_BLACK);
			center(c->fb, 30, t, C_WHITE, 1);
			center(c->fb, 58, "Any button: Stay on", C_MARK, 1);
			center(c->fb, 73, "(Nothing else happens)", C_GREY, 1);
			center(c->fb, 100, I_KNOB " Volume, as ever", C_GREY, 1);
		}
	}
#ifdef HOST
	if (w >= 0 && w != c->warn)
		printf("warning %d\n", w);
#endif
	c->warn = (s16)w;
	lcd_send(c->fb);
	c->dma = 1;
}

/* How many characters of s fit in w pixels; all of them when it returns slen(s). */
static s32 fits(const char *s, s32 w, s32 sc)
{
	s32 n = 0;
	while (s[n] && text(0, 0, 0, s, 0, sc, n + 1) - sc <= w)
		n++;
	return n;
}

/* A name on one line at most w wide. One that is wider ends in "...", or has
 * it before a "(Part 2)" at its end, which tells it from the others. */
static void text_cut(u8 *fb, s32 x, s32 y, const char *s, u16 col, s32 sc, s32 w)
{
	const char *tail = "";
	s32 n = (s32)slen(s), i = n;
	if (text_w(s, sc) > w) {
		if (n && s[n - 1] == ')') {
			while (i > 0 && s[i] != '(')
				i--;
			if (i > 1 && text_w(s + i - 1, sc) < w / 2)
				tail = s + i - 1;
		}
		n = fits(s, w - text(0, 0, 0, "\x7f", 0, sc, 0) - (*tail ? text_w(tail, sc) : 0), sc);
		while (n > 1 && s[n - 1] == ' ')
			n--;
		x = text(fb, x, y, s, col, sc, n);
		x = text(fb, x, y, "\x7f", col, sc, 0);
		s = tail;
	}
	text(fb, x, y, s, col, sc, 0);
}

/*
 * Draws s in lines at most w wide, LINE apart, broken at spaces, at most max
 * lines. Returns the number of lines; with fb 0 it only counts, and a word
 * that is wider than a line counts as too many.
 */
#define LINE 13
static s32 wrapx(u8 *fb, s32 x, s32 y, const char *s, u16 col, s32 w, s32 max, s32 sc)
{
	s32 lines = 0, broken = 0;
	while (*s && lines < max) {
		s32 cut = fits(s, w, sc), i;
		if (s[cut]) {
			for (i = cut; i > 0 && s[i] != ' '; i--)
				;
			if (i)
				cut = i;
			else
				broken = 1;
			if (!cut)
				cut = 1;
		}
		if (fb) {
			/* the last line allowed, with more to come: it ends in "..." */
			if (lines + 1 == max && s[cut])
				text_cut(fb, x, y + lines * LINE * sc, s, col, sc, w);
			else
				text(fb, x, y + lines * LINE * sc, s, col, sc, cut);
		}
		lines++;
		s += cut;
		while (*s == ' ')
			s++;
	}
	return broken && sc > 1 ? max : lines;
}

#define wrap(fb, x, y, s, col, w, max) wrapx(fb, x, y, s, col, w, max, 1)
/* The title over a list: one line or two, clear of the corner at its right
 * (the volume, for a moment); one that fits the screen's width stays on one
 * line all the same. Returns where its line goes. */
#define TITLE_W 114
static s32 title(u8 *fb, const char *s)
{
	return wrap(fb, 4, 3, s, C_ACCENT, text_w(s, 1) <= W - 8 ? W - 8 : TITLE_W, 2) > 1 ? 1 + 2 * LINE : 1 + LINE;
}

/*
 * The controls of a playing screen are not there all the time: they come
 * for HINT_MS when the screen is entered and after a key (not the knob,
 * which is the volume everywhere), over the lower part of the screen, which
 * is laid out without them and does not move when they come. The knob's own
 * line is with them once, the first time since power on. Screens that are a
 * question or an error keep their line or two (hint_strip): there it is the
 * point.
 */
#define HINT_MS 4000
static void hint_touch(struct ctx *c)
{
	c->hint_until = now() + HINT_MS;
	if (!c->hint_until)
		c->hint_until = 1;
}
static s32 hint_on(struct ctx *c)
{
#ifdef HINT_FORCE                       /* the previews: always, or never, and without the knob's line */
	c->knob_said = 1;
	return HINT_FORCE;
#endif
	return c->hint_until && (s32)(c->hint_until - now()) > 0;
}
/* Their time is over: true once, for the screen to be drawn without them. */
static s32 hint_gone(struct ctx *c)
{
	if (!c->hint_until || hint_on(c))
		return 0;
	c->hint_until = 0;
	c->knob_first = 0;
	return 1;
}
static void hint_said(struct ctx *c, s32 on)
{
#ifdef HOST
	if (on != c->hint_log)
		printf("hints %s t=%u\n", on == 2 ? "on, with the knob" : on ? "on" : "off", (unsigned)now());
#endif
	c->hint_log = (u8)on;
}
/* The controls, when they are due, as a dark panel that ends lift rows above
 * the bottom (a bar stays under it). Returns whether they were drawn. */
static s32 hints(struct ctx *c, u8 *fb, const char *hint, s32 lift, s32 due)
{
	char t[200], *e = t;
	s32 h, y;
	if (!due) {
		hint_said(c, 0);
		return 0;
	}
	if (!c->knob_said)
		c->knob_said = c->knob_first = 1;
	if (c->knob_first)
		e = scat(e, H_KNOB);
	scat(e, hint);
	hint_said(c, 1 + c->knob_first);
	h = hint_h(t);
	y = H - lift - h;
	fill(fb, 0, y, W, h, C_BLACK);
	fill(fb, 0, y, W, 1, C_DIM);
	hint_lines(fb, y + 6, t);
	return 1;
}

static void message4(struct ctx *c, const char *icon, const char *big, const char *l1, const char *l2, const char *hint)
{
	host_message(big ? big : "(icon)");
	panel(backbuf(c), icon, big, l1, l2, hint);
	show(c);
}

static void message(struct ctx *c, const char *big, const char *l1, const char *l2)
{
	message4(c, 0, big, l1, l2, 0);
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

#define K_NOTHING 0xffffffffu    /* a key that flush took out of the line: no action */

static s32 key_action(u32 k)
{
	u32 type = k >> 16, ev = (k >> 8) & 0xff, val = k & 0xff;
	if (type == K_RDEC)
		return val == 0 ? A_VOLUP : A_VOLDN;
	if (type == K_IO) {
		/* only the power button's long press switches off; the knob's,
		 * held, is its press */
		if (ev == E_LONG)
			return val == 1 ? A_POWER : val == 0 ? A_MUTE : A_NONE;
		if (val == 0) {
			if (ev == E_CLICK) return A_MUTE;   /* the knob's press: mute, on every screen */
			/* two presses: muted and not again; three: one press */
			if (ev == E_TRIPLE) return A_MUTE;
		} else if (ev == E_CLICK || ev == E_DOUBLE || ev == E_TRIPLE) {
			return A_BACK;              /* pressed twice or three times quickly: that many (next_action) */
		}
		return A_NONE;
	}
	if (type == K_AD) {
		/* held for 750 ms: the press is A_HOLD (which is A_OK wherever
		 * holding means nothing more, see next_action), a direction is
		 * that direction, and goes on with E_HOLD while it is held */
		if (ev == E_LONG && val == 4)
			return A_HOLD;
		if (ev == E_UP)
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
static void sleep_set(struct ctx *c, s32 sel);

/* A new screen: the joystick and Back pressed for the one before are not
 * for it. The knob's turn and press and the power button's hold are for the
 * speaker, whatever the screen, and stay in the line. Only places between
 * kt and kh are written, which the key scanner's side (key_hook) leaves
 * alone. */
static void flush(struct ctx *c)
{
	u8 i, h = c->k.kh;
	for (i = c->k.kt; i != h; i = (i + 1) & 15) {
		s32 a = key_action(c->k.kq[i]);
		if (a != A_POWER && a != A_MUTE && a != A_VOLUP && a != A_VOLDN)
			c->k.kq[i] = K_NOTHING;
	}
	/* Back pressed twice quickly is two levels up: the second is for the
	 * screen the first one gave */
	if (c->rep_a != A_BACK)
		c->rep_n = 0;
}

/* Turns of the knob upwards that are still in the line are dropped: they
 * were made while nothing could be heard (the radio starting). */
static void drop_ups(struct ctx *c)
{
	u8 i, h = c->k.kh;
	for (i = c->k.kt; i != h; i = (i + 1) & 15)
		if (key_action(c->k.kq[i]) == A_VOLUP)
			c->k.kq[i] = K_NOTHING;
	c->up_n = 0;
}

static s32 next_action(struct ctx *c)
{
	if (c->rep_n) {
		c->rep_n--;
		return c->rep_a;
	}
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
			if (warn_left(c) >= 0 && a != A_VOLUP && a != A_VOLDN) {
				/* the sleep timer's last minute: a key keeps the
				 * speaker on, and does nothing else; a turn of the
				 * knob is only the volume */
				sleep_set(c, 0);
				if (a != A_MUTE)        /* the knob's press is the mute here too */
					continue;
			}
			if (a == A_HOLD && !c->want_hold)
				a = A_OK;
			if (a == A_BACK && k >> 16 == K_IO && ((k >> 8) & 0xff) != E_CLICK) {
				c->rep_a = A_BACK;
				c->rep_n = ((k >> 8) & 0xff) == E_DOUBLE ? 1 : 2;
			}
			if (k >> 16 == K_AD && a >= A_UP && a <= A_RIGHT) {
				u32 ev = (k >> 8) & 0xff;
				s32 seek = a == A_LEFT || a == A_RIGHT;
				/* where something plays, holding up or down is one
				 * step (the next episode or track), not several */
				if (ev == E_HOLD && c->no_rep && !seek)
					continue;
				/* the scanner makes one event of two or three quick
				 * pushes of the joystick: that many steps, for a
				 * direction (its press is never repeated) */
				if ((ev == E_DOUBLE || ev == E_TRIPLE) && (seek || !c->no_rep)) {
					c->rep_a = (u8)a;
					c->rep_n = ev == E_DOUBLE ? 1 : 2;
				}
			}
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
static void knob_up(struct ctx *c);
static void knob(struct ctx *c, s32 a);

/* The next action for a screen that only waits for "any key" or a yes: the
 * knob is not such a key. Its turn and press do what they do everywhere. */
static s32 next_key(struct ctx *c)
{
	s32 a = next_action(c);
	if (a == A_VOLUP || a == A_VOLDN || a == A_MUTE) {
		knob(c, a);
		a = A_NONE;
	}
	return a;
}

static void housekeeping(struct ctx *c)
{
	u32 t = now();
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
		/* Divoom's own task still switches the speaker off when the
		 * battery is flat, and says so with "poweroff.mp3" at its own
		 * loudness (0x60672e8) unless this setting is 0 (0x60276b0). */
		if (VOICE_CFG)
			VOICE_CFG[VOICE_PCT] = 0;
	}
	/* Bluetooth cannot be switched on in this firmware (mkplayer.py); it
	 * is told to stay off all the same: two seconds after the start, never
	 * sooner than two seconds after the last time (the loader's rule: see
	 * idle() there), and every ten seconds after the first few. */
	if (t - c->bt_ms >= (c->bt_n < 4 ? BT_OFF_MS : 10000)) {
		c->bt_ms = t;
		if (c->bt_n < 4)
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
 * A WAV file that does not exist: 44 bytes of header, then LOOP_BYTES of
 * 16-bit stereo (over two hours at 32 kHz, over four at 16 kHz), made as the
 * decoder reads it, so a sleep sound is one stream with no gap in it.
 * SRC_PCM takes it from one of Divoom's sleep sounds (16 kHz, one channel,
 * raw: its own player gives them to a 16000 Hz, 1-channel decoder,
 * 0x6026048), over and over; SRC_GEN makes white, pink or brown noise.
 */
static u32 wav_bytes(struct ahdl *h) { (void)h; return LOOP_BYTES; }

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

/* The next sample of noise, as loud as the talk in a video is at the same
 * place on the knob. Episodes made by toovii-add measure -24.4 to -24.8 LUFS
 * (ITU-R BS.1770, four of them); with these gains white and pink noise
 * measure -24.6 and brown -25.7. Brown is mostly bass, which that measure
 * counts for little, so it is 9.5 dB up on its v24 samples; it cannot clip
 * (three quarters of a sum kept inside 16 bits). */
static s32 noise(struct ahdl *h)
{
	s32 w = (s32)rnd(h) - 32768, k;
	if (h->gen == 0)
		return (w * 13) >> 8;
	if (h->gen == 1) {
		/* pink: eight white sources, each changed half as often as the last */
		u32 n = ++h->cnt;
		for (k = 0; k < 7 && !(n & 1); k++)
			n >>= 1;
		h->sum += w - h->row[k];
		h->row[k] = w;
		return (h->sum * 13) >> 9;
	}
	/* brown: the sum of small white steps, pulled back to the middle, and
	 * kept inside 16 bits whatever the steps add up to */
	h->brown += (w >> 6) - (h->brown >> 9);
	if (h->brown > 32767)
		h->brown = 32767;
	if (h->brown < -32767)
		h->brown = -32767;
	return (h->brown * 3) >> 2;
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
	if (h->mode == SRC_LOOP) {
		/* the MP3 frames of the file, round and round */
		u8 *b = buf;
		u32 got = 0;
		while (got < len) {
			u32 at = h->pos % h->lspan, want = len - got;
			if (want > h->lspan - at)
				want = h->lspan - at;
			if (h->fpos != at && fseek(h->f, h->lstart + at, 0))
				break;
			n = fread(h->f, b + got, want);
			if (n <= 0) {
				h->fpos = 0xffffffff;
				break;
			}
			got += n;
			h->pos += n;
			h->fpos = at + n;
		}
		return (int)got;
	}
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
	{
		u8 *b = buf;
		u32 got = 0;
		/* the start of a video's sound comes from what audio_start kept */
		while (h->pos < h->clen && got < len)
			b[got++] = h->cache[h->pos++];
		if (got == len || h->pos >= h->size)
			return (int)got;
		if (h->fpos != h->pos)
			fseek(h->f, h->base + h->pos, 0);
		n = fread(h->f, b + got, len - got);
		if (n > 0) {
			h->pos += n;
			h->fpos = h->pos;
			got += n;
		} else {
			h->fpos = 0xffffffff;
		}
		return (int)got;
	}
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
/* Levels taken off each kind of sound so that they are about as loud as each
 * other at one place on the knob. All 0: the made-up noise is matched to a
 * video's talk in its samples instead (noise()), and Divoom's own sleep
 * sounds and the radio have not been measured (they are only on the
 * speaker). */
static const u8 trim[] = { 0 /* videos */, 0 /* music */, 0 /* radio */, 0 /* sleep sounds */ };

/*
 * The level that should be heard now: the knob's, less what the sleep timer
 * has faded and the sound's trim, no higher than a sound that has just
 * started has come up to (ramp), and 0 when muted or paused. The level the
 * knob is at is what Divoom keeps for the next power-on, never the faded one;
 * while the radio is on it is kept only when that is the level heard
 * (app_audio_set_volume also sets the radio's stage), and when the radio
 * goes off.
 */
static void vol_apply(struct ctx *c)
{
	s32 v = c->vol - c->fade;
	if (v > (s32)trim[c->s_kind] + 1)
		v -= trim[c->s_kind];
	if (v > c->ramp)
		v = c->ramp;
	if (v < 0 || c->mute || c->s_paused)
		v = 0;
	if (v != c->lvl) {
		c->lvl = (s8)v;
		if (c->dvol)
			dvol_set(c->dvol, 0xffff, (u32)v);
		if (c->s_kind == S_RADIO && DVOL_LIST)
			dvol_set_named(DVOL_LIST, MUSIC_NAME, (u32)v, 0);
	}
	if (c->s_kind == S_RADIO) {
		u8 m = c->mute || c->fm_hold;
		if (c->fm_muted != m) {
			c->fm_muted = m;
			fm_mute(c->fm, m);
		}
		/* kept for the next power-on only once the stage is at the
		 * knob's level by itself: app_audio_set_volume sets the stage
		 * too, and would jump a level that is still coming up */
		if (c->saved != c->vol && c->lvl == c->vol) {
			c->saved = (s8)c->vol;
			app_audio_set_volume(1, c->vol, 0);
		}
	} else if (c->saved != c->vol) {
		c->saved = (s8)c->vol;
		app_audio_set_volume(1, c->vol, 0);
	}
}

static void set_volume(struct ctx *c, s32 v)
{
	if (v < 0) v = 0;
	if (v > VOL_MAX) v = VOL_MAX;
	/* before anything has been chosen to listen to, the knob sets the
	 * level the first thing will start at, and that is never above the
	 * power-on level: the number shown is the one that will be used */
	if (c->src == 4 && v > VOL_START)
		v = VOL_START;
	c->vol = v;
	vol_apply(c);
}

/* A sound that starts, or comes back from mute or pause, comes up from 0 a
 * level at a time (snd_service). */
static void ramp_start(struct ctx *c)
{
	c->ramp = 0;
	c->ramp_ms = now();
}

/* Videos, music, the radio and the sleep sounds each have their own level
 * while the speaker is on: the knob's level is kept for the kind that is
 * left and the new kind goes on at the level it was left at. The first time
 * a kind is used since power-on it starts no higher than the speaker powers
 * on at, whatever the last thing was turned up to. */
static void source_cap(struct ctx *c, s32 kind)
{
	c->up_n = 0;                    /* clicks still to come were for the other kind */
	c->src_vol[c->src] = (s8)c->vol;
	c->src_new = c->src_vol[kind] < 0;
	if (c->src_vol[kind] >= 0)
		c->vol = c->src_vol[kind];
	else if (c->vol > VOL_START)
		c->vol = VOL_START;
	c->src_vol[kind] = (s8)c->vol;
	c->src_vol[4] = -1;
	c->src = (u8)kind;
	if (kind)
		c->was_video = 0;
}

/* The kind chosen did not start: when that was its first time, it has not
 * been used, and its first time is still to come (capped as ever). */
static void source_undo(struct ctx *c)
{
	if (c->src_new) {
		c->src_vol[c->src] = -1;
		c->src = 4;
		c->src_new = 0;
	}
}

/* Sound of the kind that is on is about to be started. A kind that starts
 * without having been chosen (the next track by itself, after the one
 * chosen would not play) is taken up as if it had been. Whether a first use
 * counts is settled when the decoder says it runs, or that it cannot
 * (source_settle). */
static void source_used(struct ctx *c)
{
	s32 kind = c->s_kind;           /* S_OFF, a video's sound, is kind 0 */
	if (c->src != kind)
		source_cap(c, kind);
}

static void source_settle(struct ctx *c)
{
	if (!c->src_new)
		return;
	if (c->a_err)
		source_undo(c);
	else if (c->afd && c->a_run)
		c->src_new = 0;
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
	source_used(c);
	c->lvl = -1;
	vol_apply(c);
	c->ah.pos = 0;
	c->ah.first_ms = 0;
	FD_FLAG(fd) = 1;                          /* Divoom's "music" audio state, not "tone" (0x60593e0) */
	dec = FD_DEC(fd);
	DEC_TYPE(dec) = type;
	PSET(DEC_EVT(dec), a_evt);
	if (own) {
		PSET(DEC_HDL(dec), &c->ah);
		PSET(DEC_OPS(dec), &audio_ops);
	}
	c->a_end = 0;
	c->afd = fd;
	file_app_open(fd);
}

/* Starts a video's sound at pos_ms, rounded down to an MP3 frame. Returns that position. */
static u32 audio_start(struct ctx *c, u32 pos_ms)
{
	struct tvv *hd = &c->hd;
	u32 fus8 = hd->afr_us / 8, idx, t = now();
	/* the seek to the sound, below, is the longest time nothing feeds the
	 * watchdog (the stock seek does not): fed here, so that two skips
	 * waiting in the line are two such times and not one twice as long
	 * (v27: found with a real 1.5 GiB episode and two quick pushes) */
	wdt_clear();
	audio_stop(c);
	c->a_end = 1;
	c->a_err = 0;
	/* No ramp here for a skip: it goes on at the level that was just
	 * heard, as p10-p20 did on the speaker (the stage fades in by itself,
	 * dvol_cfg), unless finding the place took long enough to be a
	 * silence (below). The video's start, a pause's end (begin_at) and
	 * unmute ramp. */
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
	c->af = fselect(c->lb->fs, FSEL_BY_NUMBER, c->cur);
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
	c->ah.clen = 0;
	if (!fseek(c->ah.f, c->ah.base, 0)) {
		/* and its first bytes are kept: a decoder that looks at the start
		 * and goes back to it (the test program's does, for 44 bytes)
		 * would make the card walk the file from its beginning again,
		 * as long as the seek above, with the picture already running */
		int n = fread(c->ah.f, c->ah.cache, sizeof c->ah.cache);
		if (n > 0) {
			c->ah.clen = (u32)n;
			c->ah.fpos = (u32)n;
		}
	}
	if (now() - t >= 250)
		ramp_start(c);                  /* far into a large file: after that long, up from 0 */
	dec_open(c, BIN_PATH, 1, 1);              /* MP3 */
	return pos_ms;
}

/* ---------- library ---------- */

static int video_open(struct ctx *c, s32 i);
static void video_close(struct ctx *c);
static int read_frame(struct ctx *c, s32 f, u8 *buf);
static void housekeeping(struct ctx *c);

static void snd_stop(struct ctx *c);

/* Makes the videos (L_VIDEO) or the music (L_MUSIC) the library the screen
 * is about; returns the one it was, to go back to. */
static struct lib *lib_use(struct ctx *c, s32 kind)
{
	struct lib *was = c->lb;
	c->lb = &c->libs[kind == L_MUSIC];
	return was;
}

/* Lets go of the library the screen is about, and of what plays from it. */
static void lib_free(struct ctx *c)
{
	if (c->lb == &c->libs[0])
		video_close(c);
	else if (c->s_kind == S_MUSIC)
		snd_stop(c);                /* its file comes from the scan */
	c->lb->kind = L_NONE;
	if (c->lb->fs)
		fscan_release(c->lb->fs);
	c->lb->fs = 0;
	c->lb->nv = 0;
	c->lb->ns = 0;
	c->lb->over = 0;
}

/*
 * One character of a name as the font can draw it. Names are never changed
 * beyond this: a few characters become the ones they look like, and what the
 * font lacks becomes '?'. The font's own are ASCII and Latin-1's letters and
 * signs; 0x80..0x9F is where the icons are.
 */
static u8 glyph(u32 u)
{
	if (u >= 0xFF01 && u <= 0xFF5E)
		u -= 0xFEE0;                    /* full-width forms */
	if ((u >= 32 && u < 127) || (u > 0xA0 && u <= 0xFF && u != 0xAD))
		return (u8)u;
	if (u == 0x2018 || u == 0x2019 || u == 0x2032)
		return '\'';
	if (u == 0x201C || u == 0x201D || u == 0x2033)
		return '"';
	if (u >= 0x2010 && u <= 0x2015)
		return '-';
	if (u == 0x2026)
		return 0x7F;
	if (u == 0xA0)
		return ' ';
	return '?';
}

/* A character for comparing: as a capital, without its accent. */
static s32 plain(char ch)
{
	/* U+00C0..U+00DF, and with 32 more the small ones */
	static const char latin[] = "AAAAAAACEEEEIIIIDNOOOOOXOUUUUYTS";
	u8 u = (u8)ch;
	if (u >= 'a' && u <= 'z')
		return u - 32;
	if (u == 0xFF)
		return 'Y';
	return u >= 0xC0 ? latin[u & 31] : u;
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
	while (*a && plain(*a) == plain(*b))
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
		if (plain(*a) != plain(*b))
			return plain(*a) - plain(*b);
		if (!*a)
			return 0;
		a++, b++;
	}
}

/* Puts a name in the library block; 0 when it is full. */
static u32 lib_str(struct ctx *c, const char *s)
{
	u32 n = slen(s) + 1, at = c->lb->used, i;
	if (at + n + ((u32)c->lb->nv + 1) * sizeof(struct ep) > c->lb->size)
		return 0;
	for (i = 0; i < n; i++)
		c->lb->blk[at + i] = (u8)s[i];
	c->lb->used = at + n;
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
	const char *root = c->lb->kind == L_MUSIC ? "MUSIC" : "VIDEOS";
	void *f = fselect(c->lb->fs, FSEL_BY_NUMBER, (int)num);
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
	fget_path(f, c->lb->fs, path);
	fclose(f);
	name_in(raw, name);
	if (!name[0] || name[0] == '.')
		return;                     /* macOS leaves "._name" files beside the real ones */
	for (i = slen(name); i > 0 && name[i] != '.'; i--)
		;
	if (i > 0) {
		for (type = NEXTS - 1; type > 0; type--)
			if (plain(name[i + 1]) == exts[type].ext[0] && plain(name[i + 2]) == exts[type].ext[1] &&
			    plain(name[i + 3]) == exts[type].ext[2])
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
	if (!shw[0] && c->lb->kind == L_MUSIC)
		scat(shw, "Tracks");        /* music loose in MUSIC is one album */
	if (!shw[0]) {
		/* a video in VIDEOS itself is a show of one */
		so = no = lib_str(c, name);
	} else {
		/* "SHOW - S01E02 - TITLE" in the folder SHOW: the list has the
		 * show's name above it already */
		const char *e = name;
		u32 k = slen(shw);
		for (i = 0; i < k && plain(name[i]) == plain(shw[i]); i++)
			;
		if (i == k && name[k] == ' ' && name[k + 1] == '-' && name[k + 2] == ' ' && name[k + 3])
			e = name + k + 3;
		so = c->lb->nv && same(STR(c, EP(c, c->lb->nv - 1).show), shw) ? EP(c, c->lb->nv - 1).show : lib_str(c, shw);
		no = so ? lib_str(c, e) : 0;
	}
	if (!so || !no) {
		c->lb->over |= 1;           /* the block is full: the rest is left out, and that is said */
		return;
	}
	EP(c, c->lb->nv).num = (u16)num;
	EP(c, c->lb->nv).show = (u16)so;
	EP(c, c->lb->nv).name = (u16)no;
	EP(c, c->lb->nv).type = (u16)type;
	c->lb->nv++;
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
static void *lib_scan(s32 kind)
{
	return kind == L_MUSIC ? fscan(MDIR, M_ARGS, SCAN_DEPTH) : fscan(VDIR, V_ARGS, SCAN_DEPTH);
}

/* The music library is about to go to make room: which track was on. */
static void lib_keep(struct ctx *c)
{
	if (c->lb == &c->libs[1] && c->s_kind == S_MUSIC)
		c->m_keep = (u16)(c->s_item + 1);
}

static s32 lib_load(struct ctx *c, s32 kind)
{
	s32 i, j, total;
	struct lib *other = &c->libs[kind != L_MUSIC];
	lib_use(c, kind);
	if (c->one_lib && other->kind) {
		/* one block for both: the other goes, and its music with it; the
		 * track is remembered, to go back to */
		c->lb = other;
		lib_keep(c);
		lib_free(c);
		lib_use(c, kind);
	}
	lib_free(c);
	c->lb->used = 1;                /* offset 0 means "none" */
	c->lb->shw = 0;
	c->lb->sel = 0;
	c->lb->top = 0;
	c->lb->fs = lib_scan(kind);
	if (!c->lb->fs && other->kind && card_in()) {
		/* the folder may be there and the stock code unable to hold two
		 * scans at once (each is its own block, 0x615547e, but that was
		 * never tried): let the other go and ask again */
		c->lb = other;
		lib_keep(c);
		lib_free(c);
		lib_use(c, kind);
		c->lb->fs = lib_scan(kind);
	}
	c->lb->kind = (u8)kind;
	if (!c->lb->fs) {
		/* no such folder, or no card at all? */
		c->lb->kind = L_NONE;
		return card_in() ? 0 : -1;
	}
	total = FS_COUNT(c->lb->fs);
	if (total > 40)
		message4(c, I_SD, "Reading", 0, 0, 0);
	for (i = 1; i <= total; i++) {
		housekeeping(c);
		lib_add(c, (u32)i);
	}
	/* shows by name, and each show's episodes by name */
	for (i = 1; i < c->lb->nv; i++) {
		struct ep e = EP(c, i);
		for (j = i; j > 0 && ep_before(c, &e, &EP(c, j - 1)); j--)
			EP(c, j) = EP(c, j - 1);
		EP(c, j) = e;
		if (!(i & 31))
			housekeeping(c);
	}
	for (i = 0; i < c->lb->nv; i++) {
		if (i && same(STR(c, EP(c, i).show), STR(c, EP(c, i - 1).show)))
			continue;
		if (c->lb->ns == MAX_SHOWS) {
			c->lb->nv = i;
			c->lb->over |= 1;           /* more folders than the shelf holds */
			break;
		}
		c->lb->sfirst[c->lb->ns++] = (u16)i;
	}
	c->lb->sfirst[c->lb->ns] = (u16)c->lb->nv;
	if (!c->lb->nv)
		lib_free(c);
	return c->lb->nv;
}

/* 1 while the card the library was read from is still in: something on it opens. */
static s32 lib_alive(struct ctx *c)
{
	void *f = c->lb->fs ? fselect(c->lb->fs, FSEL_BY_NUMBER, 1) : 0;
	if (f)
		fclose(f);
	return f != 0;
}

/*
 * The same question for the once-a-second look. While a decoder runs it is
 * reading through a file of one of the scans, in its own task, so the scan
 * is left alone and the card is asked for by a path instead (card_in: the
 * way Divoom's screens open files while its player plays).
 */
static s32 lib_there(struct ctx *c)
{
	if (c->afd && !c->a_end)
		return c->lb->fs && card_in();
	return lib_alive(c);
}

/* The library of this kind, read from the card unless it is the one in memory. */
static s32 lib_want(struct ctx *c, s32 kind)
{
	lib_use(c, kind);
	if (c->lb->kind == kind && lib_there(c))
		return c->lb->nv;
	return lib_load(c, kind);
}

/* Episodes of the show on the shelf: how many, and which video the k-th is. */
static s32 ep_count(struct ctx *c)
{
	return c->lb->sfirst[c->lb->shw + 1] - c->lb->sfirst[c->lb->shw];
}

static s32 ep_video(struct ctx *c, s32 k)
{
	return c->lb->sfirst[c->lb->shw] + k;
}

static const char *show_name(struct ctx *c, s32 show)
{
	return STR(c, EP(c, c->lb->sfirst[show]).show);
}

/* Shows: a shelf of stills, the one in the middle named in a band at the
 * bottom. Episodes: the selected episode's still across the top half, the
 * list below. */
#define SHELF_Y 10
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

/* The knob's level for a moment after it moves, and the mute for as long as
 * it lasts, at the right of row y, over whatever is there. 0 when there is
 * neither. */
static s32 corner(struct ctx *c, u8 *fb, s32 y)
{
	char t[8], *e;
	s32 w;
	if (c->mute) {
		scat(t, I_MUTE);
	} else if ((s32)(c->vol_until - now()) > 0) {
		e = scat(t, I_VOL " ");
		num(e, c->vol, 1);
	} else {
		return 0;
	}
	w = text_w(t, 1);
	fill(fb, W - 9 - w, y - 3, w + 9, 13, C_BLACK);
	text(fb, W - 4 - w, y, t, C_ACCENT, 1, 0);
	return 1;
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
	if (!video_open(c, c->lb->sfirst[show]))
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
	const char *name = show_name(c, c->lb->shw);
	s32 k, y, lines = wrap(0, 0, 0, name, 0, 150, 3);
	WHERE("shelf");
	fill(fb, 0, 0, W, H, C_BLACK);
	fill(fb, 39, SHELF_Y - 1, 82, 66, C_ACCENT);
	fill(fb, 40, SHELF_Y, 80, 64, C_BAR);
	if (c->lb->ns > 1)
		for (k = -1; k <= 1; k += 2)
			card(c, fb, (c->lb->shw + k + c->lb->ns) % c->lb->ns, 40 + k * 84, 1);
	card(c, fb, c->lb->shw, 40, 0);
	/* the name in full: up to three lines, in the middle of what is under the stills */
	y = SHELF_Y + 66;
	fill(fb, 0, y, W, H - y, C_BAR);
	fill(fb, 0, y, W, 1, C_DIM);
	wrap(fb, 5, y + (H - y - lines * LINE) / 2 + 2, name, C_WHITE, 150, 3);
	corner(c, fb, 3);
	show(c);
}

/*
 * The rows of a list: a column for what comes before the label (the number
 * of a track or an episode, a picture, the speaker on the row that is heard),
 * then the labels, all from the same x. The column has room for two digits,
 * so that it is the same in every list; one with longer numbers ("S05E03",
 * "1-02") has a wider one, for all of its rows.
 */
struct cols { s32 x, w, nums; };                /* where the labels start, how wide they can be */
#define NUM_GAP 4                               /* between a number and its label */

/* How many characters of a name are its number, and in *rest the label
 * after it: "02 RING ROAD", "2. RING ROAD", "1-02 RING ROAD",
 * "S05E03 - TITLE", "S05E03". 0 when it does not start with one. */
static s32 name_num(const char *s, const char **rest)
{
	s32 i = 0, k, code = (s[0] | 32) == 's' && digit(s[1]);
	*rest = s;
	if (code) {
		for (i = 1; digit(s[i]); i++)
			;
		if ((s[i] | 32) != 'e' || !digit(s[i + 1]))
			return 0;
		i++;
	}
	for (k = i; digit(s[i]); i++)
		;
	if (!code && i && s[i] == '-' && digit(s[i + 1]))
		for (k = ++i; digit(s[i]); i++)
			;
	if (i == k || i - k > 3 || i > 8)
		return 0;
	k = i;
	if (s[i] == '.' || s[i] == ')')
		i++;
	else if (s[i] && s[i] != ' ' && s[i] != '-')
		return 0;
	while (s[i] == ' ')
		i++;
	if (s[i] == '-' && (s[i + 1] == ' ' || i == k))
		for (i++; s[i] == ' '; i++)
			;
	*rest = s + i;
	return k;
}

/* The columns of a list. Its names are taken apart when most of them start
 * with a number: "7 RINGS" among names without one stays whole. */
static void list_cols(struct ctx *c, struct cols *k,
                      const char *(*name)(struct ctx *c, s32 i), s32 n, s32 nums)
{
	const char *rest;
	s32 i, n1, w, with = 0;
	k->x = COL_X + COL_W;
	k->nums = 0;
	for (i = 0; nums && i < n; i++) {
		const char *s = name(c, i);
		n1 = name_num(s, &rest);
		if (!n1)
			continue;
		with++;
		w = COL_X + NUM_GAP + text(0, 0, 0, s, 0, 1, n1);
		if (w > k->x + 1)               /* two wide digits: a pixel nearer the edge instead */
			k->x = w;
	}
	if (with * 2 > n)
		k->nums = 1;
	else
		k->x = COL_X + COL_W;
	k->w = W - 2 - k->x;
}

/* Draws a row and returns its height; with fb 0 only that. The selected
 * one is shown in full, on up to max lines; when that is not enough beside
 * the column, across the whole row. */
#define ROW 15
static s32 row(u8 *fb, s32 y, const char *s, const struct cols *k, s32 sel, s32 on, s32 max)
{
	const char *t = s;
	s32 x = k->x, w = k->w, h = ROW, num = 0;
	u16 col = sel ? C_WHITE : C_GREY;
	if (is_icon(*s)) {                          /* a picture and a space */
		t = s + 2;
	} else if (k->nums) {
		num = name_num(s, &t);
	}
	if (sel) {
		if (wrap(0, 0, 0, t, 0, w, max + 1) > max)
			t = s, x = 5, w = W - 7, num = on = 0;
		h = wrap(0, 0, 0, t, 0, w, max);
		h = ROW - LINE + LINE * (h ? h : 1);
	}
	if (!fb)
		return h;
	if (sel) {
		fill(fb, 0, y, W, h - 1, C_SEL);
		fill(fb, 0, y, 2, h - 1, C_MARK);
		wrap(fb, x, y + 3, t, col, w, max);
	} else {
		text_cut(fb, x, y + 3, t, col, 1, w);
	}
	if (on) {                                   /* the one that is heard: a speaker, for its number */
		text(fb, x - COL_W, y + 3, I_VOL, C_MARK, 1, 0);
	} else if (t != s && is_icon(*s)) {
		text(fb, x - COL_W, y + 3, s, col, 1, 1);
	} else if (num) {
		for (; *s == '0' && digit(s[1]); s++)
			num--;
		text(fb, x - NUM_GAP - text(0, 0, 0, s, 0, 1, num), y + 3, s, col, 1, num);
	}
	return h;
}

/* The names of the show or album that is open. */
static const char *track_name(struct ctx *c, s32 i) { return STR(c, EP(c, ep_video(c, i)).name); }

/* The episodes: a line each, the selected one in full on up to four, which
 * is the whole list. */
#define B_TOP 66
static s32 ep_row(struct ctx *c, u8 *fb, s32 y, const struct cols *cols, s32 k)
{
	return row(fb, y, track_name(c, k), cols, k == c->lb->sel, 0, 4);
}

static void draw_list(struct ctx *c)
{
	u8 *fb = backbuf(c);
	const char *name = show_name(c, c->lb->shw);
	s32 i, k, y, n = ep_count(c), bar;
	struct cols cols;
	WHERE("episodes");
	list_cols(c, &cols, track_name, n, 1);
	if (c->lb->sel < c->lb->top)
		c->lb->top = c->lb->sel;
	while (B_TOP + (c->lb->sel - c->lb->top) * ROW + ep_row(c, 0, 0, &cols, c->lb->sel) > H)
		c->lb->top++;
	/* the middle of the frame (rows 38..88) under the title bar */
	if (still(c, ep_video(c, c->lb->sel), fb))
		for (i = 0; i < 51 * W * 2; i++)
			fb[i + 13 * W * 2] = fb[i + 38 * W * 2];
	bar = title(0, name);
	fill(fb, 0, 0, W, bar, C_BAR);
	fill(fb, 0, 64, W, H - 64, C_BLACK);
	fill(fb, 0, 64, W, 1, C_DIM);
	title(fb, name);
	for (k = c->lb->top, y = B_TOP; k < n && y + ep_row(c, 0, 0, &cols, k) <= H; k++)
		y += ep_row(c, fb, y, &cols, k);
	corner(c, fb, 3);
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
	/* from silence (the start, a pause, the sound's end) it comes up a
	 * level at a time; a skip while it plays goes on at the level heard */
	if (!c->afd || c->a_end || !c->a_run)
		ramp_start(c);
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
/* The bar of what plays, above the hint strip when there is one (lift). */
static void draw_bar(struct ctx *c, u8 *fb, u32 pos, u32 dur, s32 paused, s32 lift)
{
	char t[24], *e;
	s32 x, w, y = H - 18 - lift;
	fill(fb, 0, y, W, 18, C_BAR);
	/* progress bar */
	if (pos > dur)
		pos = dur;
	w = dur ? (s32)((pos / 100) * (W - 8) / (dur / 100 + 1)) : 0;
	fill(fb, 4, y + 1, W - 8, 2, C_DIM);
	fill(fb, 4, y + 1, w, 2, C_ACCENT);
	text(fb, COL_X, y + 7, paused ? I_PAUSE : I_PLAY, C_WHITE, 1, 0);
	e = clock_str(t, pos);
	if (dur && !c->a_err) {         /* no room for it beside "No sound" */
		e = scat(e, " / ");
		clock_str(e, dur);
	}
	text(fb, COL_X + COL_W, y + 7, t, C_WHITE, 1, 0);
	if (c->a_err) {
		x = W - 4 - text_w("No sound", 1);
		text(fb, x, y + 7, "No sound", C_ACCENT, 1, 0);
		return;
	}
	e = scat(t, c->mute ? I_MUTE : I_VOL " ");
	if (!c->mute)
		num(e, c->vol, 1);
	text(fb, W - 4 - text_w(t, 1), y + 7, t, c->mute ? C_ACCENT : C_GREY, 1, 0);
}

static void draw_sleep(struct ctx *c, u8 *fb, s32 solid, s32 lift);

/* Paused, the bar has the controls over it for a while; playing, it is the bar alone. */
static void draw_osd(struct ctx *c, u8 *fb)
{
	/* the controls only over a video that is paused, and above its bar */
	c->hint_drawn = (u8)hints(c, fb, HINT_VIDEO("Play"), 18, c->paused && hint_on(c));
	if (!c->hint_drawn)
		draw_sleep(c, fb, 1, 0);
	draw_bar(c, fb, play_pos(c), c->hd.duration_ms, c->paused, 0);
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
	WHERE("video");
	c->osd_drawn = osd_wanted(c);
	if (c->osd_drawn) {
		draw_osd(c, fb);
	} else {
		c->hint_drawn = 0;
		hint_said(c, 0);
		if (c->mute)            /* muted, and the bar gone: a small mark says why it is silent */
			corner(c, fb, H - 11);
	}
	show(c);
	c->shown = f;
	c->loaded = -1;
	return 1;
}

static void video_close(struct ctx *c)
{
	/* the decoder is the video's only when no music or sleep sound is on:
	 * the shelf opens videos for their stills while the music plays */
	if (c->s_kind == S_OFF) {
		audio_stop(c);
		c->up_n = 0;                /* clicks still to come were for that sound */
	}
	if (c->vf)
		fclose(c->vf);
	c->vf = 0;
}

static int video_open(struct ctx *c, s32 i)
{
	struct tvv *hd = &c->hd;
	video_close(c);
	if (!c->lb->fs)
		return 0;
	c->cur = EP(c, i).num;
	c->vf = fselect(c->lb->fs, FSEL_BY_NUMBER, c->cur);
	if (!c->vf)
		return 0;
	if (fread(c->vf, hd, sizeof *hd) != sizeof *hd || hd->magic != MAGIC ||
	    hd->w != W || hd->h != H || hd->frame_size != FRAME || !hd->nframes ||
	    !hd->fps_milli) {
		video_close(c);
		return 0;
	}
	/* the stock fseek takes a signed place: nothing past 2 GiB can be
	 * reached, so a file that needs it is not played at all (toovii-add
	 * makes parts of a video that long) */
	if (hd->frame_off > SEEK_MAX || hd->nframes > (SEEK_MAX - hd->frame_off) / FRAME ||
	    (hd->audio_size && (hd->audio_off > SEEK_MAX || hd->audio_size > SEEK_MAX - hd->audio_off))) {
		video_close(c);
		c->too_big = 1;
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

/* A click up of the knob that is still to be taken, when it is time. */
static void knob_up(struct ctx *c)
{
	if (c->up_n && now() - c->up_ms >= RAMP_MS) {
		c->up_n--;
		c->up_ms = now();
		set_volume(c, c->vol + 1);
	}
}

/* The knob while a video plays: its press mutes or unmutes, a turn changes
 * the level and unmutes. */
static void __attribute__((noinline)) knob(struct ctx *c, s32 a)
{
	u8 was = c->mute;
	/* while the radio is held silent (a scan) a turn up would not be
	 * heard, and what is not heard is not turned up */
	if (a == A_VOLUP && c->s_kind == S_RADIO && c->fm_hold) {
#ifdef HOST
		printf("knob mute=%d level=%d\n", c->mute, c->vol);
#endif
		return;
	}
	c->mute = a == A_MUTE && !c->mute;
	if (was && !c->mute)
		ramp_start(c);              /* back from mute: up from 0, not at once */
	if (a == A_VOLUP) {
		/* a fast spin goes up a level every 40 ms at most: the clicks
		 * are kept and taken one at a time (knob_up). Down is at once. */
		if (c->up_n < VOL_MAX)
			c->up_n++;
		knob_up(c);
		vol_apply(c);
#ifdef HOST
		printf("knob mute=%d level=%d\n", c->mute, c->vol + c->up_n);
#endif
		return;
	}
	c->up_n = 0;
	set_volume(c, c->vol + a - A_MUTE);
#ifdef HOST
	printf("knob mute=%d level=%d\n", c->mute, c->vol);
#endif
}

static s32 play(struct ctx *c, s32 i)
{
	s32 a, f, last = -1;
	/* a video after anything else (or the first thing since power-on) is
	 * something new to listen to; the next episode is not */
	snd_stop(c);                    /* a video has its own sound */
	if (!c->was_video)
		source_cap(c, 0);
	c->was_video = 1;
	c->too_big = 0;
	if (!video_open(c, i)) {
		source_undo(c);
		return P_ERROR;
	}
	c->src_new = 0;                 /* a video without sound has been used too */
	flush(c);
	ramp_start(c);
	c->shown = -1;
	c->loaded = -1;
	c->paused = 0;
	c->osd_until = 0;
	touch_osd(c);
	begin_at(c, 0);
	for (;;) {
		u32 pos;
		housekeeping(c);
		hint_gone(c);
		while ((a = next_action(c)) != A_NONE) {
			if (a != A_MUTE && a != A_VOLUP && a != A_VOLDN)
				hint_touch(c);
			switch (a) {
			case A_OK:
				if (c->paused) {
					begin_at(c, c->pause_pos);      /* up from 0: begin_at */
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
				/* nothing after the last episode: stay in this one */
				if (c->lb->sel + 1 >= ep_count(c))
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
		if (f != c->shown || last == -1 || c->osd_drawn != osd_wanted(c) ||
		    c->hint_drawn != (c->paused && hint_on(c)) || warn_due(c)) {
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
	message4(c, I_POWER, 0, 0, 0, 0);
	lcd_wait(c);
	if (VOICE_CFG)
		VOICE_CFG[VOICE_PCT] = 0;
	/* Message 313 (0x60661fa), which goes straight to the power-off
	 * (0x602b4c2 -> 0x602938e -> 0x6050e48): no voice is played on this
	 * way. Divoom's own menu and its flat-battery path go through
	 * 0x60672e8 instead, which plays "poweroff.mp3" first. */
	divoom_power_off();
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
		c->lb->sel = k;
		c->no_rep = 1;
		r = play(c, ep_video(c, k));
		c->no_rep = 0;
		c->key_ms = now();      /* a video is not time without a key */
		flush(c);
		if (r == P_ERROR) {
			u8 *fb = backbuf(c);
			fill(fb, 0, 0, W, H, C_BLACK);
			center(fb, 16, c->too_big ? "Too long" : "Can't play", C_WHITE, 2);
			wrap(fb, 5, 44, STR(c, EP(c, ep_video(c, k)).name), C_GREY, 150, 5);
			center(fb, 114, c->too_big ? "Run toovii-add again" : I_SD " ?", C_GREY, 1);
			show(c);
			wait_ms(c, 2500);
			flush(c);
			if (!c->too_big)
				lib_load(c, L_VIDEO);
			break;
		}
		if (r == P_LIBRARY)
			break;
		if (r == P_PREV)
			k = k > 0 ? k - 1 : 0;
		else if (k + 1 < n)
			k++;
		else
			break;          /* the end of the show */
	}
	/* back on the shelf: the next video chosen is a new thing to listen to */
	c->was_video = 0;
}

/* ---------- the sound that plays on: music, sleep sounds, radio ---------- */

static void radio_off(struct ctx *c);
static const char *playing(struct ctx *c);

/* Stops whatever is on, gently: the level goes to 0 before the stream does. */
static void snd_stop(struct ctx *c)
{
	c->up_n = 0;                    /* clicks still to come were for the sound that stops */
	if (c->s_kind == S_RADIO)
		radio_off(c);
	if (c->afd && !c->a_end && c->dvol && c->s_kind != S_OFF && !c->s_paused && c->lvl) {
		c->lvl = 0;
		dvol_set(c->dvol, 0xffff, 0);
		sleep_ms(120);
	}
	if (c->s_kind != S_OFF)
		audio_stop(c);              /* not a video's sound: that is video_close's */
	c->s_kind = S_OFF;
	c->s_paused = 0;
	c->a_end = 1;
	vol_apply(c);                   /* Divoom keeps the knob's level for the next power-on */
}

/* ---- music ---- */

/* The album (a "show" of the library) a file is in. */
static s32 album_of(struct ctx *c, s32 v)
{
	s32 s = 0;
	while (s + 1 < c->lb->ns && c->lb->sfirst[s + 1] <= v)
		s++;
	return s;
}

static void music_play(struct ctx *c, s32 v)
{
	snd_stop(c);
	if (c->lb->kind != L_MUSIC || v < 0 || v >= c->lb->nv)
		return;
	c->s_kind = S_MUSIC;
	c->s_item = v;
	c->s_sec = 0;
	c->a_err = 0;
	ramp_start(c);
	c->af = fselect(c->lb->fs, FSEL_BY_NUMBER, EP(c, v).num);
	if (!c->af) {
		c->a_err = 1;
		return;
	}
	c->ah.mode = SRC_FILE;
	c->ah.f = c->af;
	c->ah.clen = 0;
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
	if (v < c->lb->sfirst[s] || v >= c->lb->sfirst[s + 1])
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

/*
 * Pause and resume, as the stock code does to this kind of decoder
 * (0x61999ec..0x6199a1e and 0x61999c0..0x61999e8): the decoder, then its
 * mixer channel, and the 0x100 mark in its state, which is all that tells
 * the stock code it is paused. Stock stops a paused decoder as it is
 * (0x619907e never looks at the mark), and so does snd_stop.
 */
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
		DEC_STATE(dec) |= 0x100;
	} else {
		DEC_STATE(dec) &= ~0x100u;
		mix_ch_pause(DEC_MIX(dec), 0);
		dec_start(DEC_DECODER(dec));
		c->s_paused = 0;
		ramp_start(c);
		vol_apply(c);
	}
}

/*
 * About 9 s on or back, with the stock calls Divoom's own player uses
 * (0x61923b8, 0x61923ce): each asks the decoder for 3 s and does nothing,
 * giving -22, when that decoder has no such thing (AAC) or has not found
 * its first frame yet (MP3: 0x618b346). The MP3 decoder counts the calls
 * (0x618b368), so three make 9 s.
 */
static void dec_skip(DECP dec, s32 back)
{
	s32 i;
	for (i = 0; i < 3; i++)
		if ((back ? dec_rewind(DEC_DECODER(dec)) : dec_forward(DEC_DECODER(dec))) < 0)
			break;
}

/* ---- sleep sounds ---- */

static const char *const gen_names[] = { "White Noise", "Pink Noise", "Brown Noise" };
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

/* "Sleep_City_Rain.mp3" and "5_rain_sound.pcm" as "City Rain" and "Rain Sound" */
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
		*d++ = *s == '_' ? ' ' : d == c->tmp || d[-1] == ' ' ? (char)plain(*s) : *s;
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

#define MP3_TAIL 3072
/* Bytes in the MPEG audio frame that starts at b; 0 when it is not one. */
static u32 mp3_frame(const u8 *b)
{
	static const u8 kb8[2][15] = {
		{ 0, 4, 5, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 32, 40 },   /* MPEG 1, layer III, kbit/s / 8 */
		{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 18, 20 },      /* MPEG 2 and 2.5 */
	};
	static const u16 hz[3] = { 44100, 48000, 32000 };
	u32 ver = (b[1] >> 3) & 3, br = b[2] >> 4, sr = (b[2] >> 2) & 3, rate;
	if (b[0] != 0xff || (b[1] & 0xe6) != 0xe2 || ver == 1 || !br || br == 15 || sr == 3)
		return 0;
	rate = hz[sr] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
	return (ver == 3 ? 144000u : 72000u) * kb8[ver != 3][br] * 8 / rate + ((b[2] >> 1) & 1);
}

/*
 * The part of an MP3 file that is sound: after an ID3v2 tag and the frame
 * that only describes the file ("Xing", "Info"), before an ID3v1 tag. Played
 * round and round it is one stream of frames. 0 when it is not such a file.
 */
static s32 mp3_span(struct ahdl *h)
{
	u8 *b = SCRATCH;
	u32 size = (u32)flen(h->f), start = 0, end = size, n, i;
	if (size < 1024 || fseek(h->f, 0, 0) || fread(h->f, b, 10) != 10)
		return 0;
	if (b[0] == 'I' && b[1] == 'D' && b[2] == '3')
		start = 10 + (((u32)b[6] & 127) << 21 | ((u32)b[7] & 127) << 14 | ((u32)b[8] & 127) << 7 | (b[9] & 127)) +
		        (b[5] & 0x10 ? 10 : 0);
	if (start + 512 > size || fseek(h->f, start, 0) || fread(h->f, b, 64) != 64)
		return 0;
	n = mp3_frame(b);
	if (!n)
		return 0;
	for (i = 4; i < 44; i++)
		if ((b[i] == 'X' && b[i + 1] == 'i' && b[i + 2] == 'n' && b[i + 3] == 'g') ||
		    (b[i] == 'I' && b[i + 1] == 'n' && b[i + 2] == 'f' && b[i + 3] == 'o')) {
			start += n;
			break;
		}
	if (!fseek(h->f, size - 128, 0) && fread(h->f, b, 3) == 3 && b[0] == 'T' && b[1] == 'A' && b[2] == 'G')
		end = size - 128;
	/*
	 * Other things can follow the last frame (an APE or Lyrics3 tag, a
	 * frame cut short): the end is where the last whole frame ends. Found
	 * in the last 3 KB: the first place from which frame follows frame,
	 * three or more of the same kind, up to where no frame follows. More
	 * than 3 KB of other things: not looped (played by its path).
	 */
	if (end - start > MP3_TAIL) {
		u32 at = end - MP3_TAIL, good = 0;
		if (fseek(h->f, at, 0) || fread(h->f, b, MP3_TAIL) != MP3_TAIL)
			return 0;
		for (i = 0; i + 4 <= MP3_TAIL && !good; i++) {
			u32 p = i, last = i, frames = 0;
			while (p + 4 <= MP3_TAIL && (n = mp3_frame(b + p)) != 0 && b[p + 1] == b[i + 1] &&
			       ((b[p + 2] ^ b[i + 2]) & 0x0c) == 0 && p + n <= MP3_TAIL) {
				last = p;
				p += n;
				frames++;
			}
			/* a frame is whole when the next one follows it or it ends
			 * where the sound does; one with something else after it
			 * may be cut short, and is left out */
			if (frames && p != MP3_TAIL && (p + 4 > MP3_TAIL || !mp3_frame(b + p))) {
				p = last;
				frames--;
			}
			if (frames >= 3)
				good = at + p;
		}
		if (!good)
			return 0;
		end = good;
	}
	if (start + 512 > end)
		return 0;
	h->lstart = start;
	h->lspan = end - start;
	return 1;
}

/*
 * Starts a sleep sound, as one stream hours long with no gap where the
 * sound comes round again: noise and Divoom's PCM sounds are a WAV file
 * made up as the decoder reads it (a_read), Divoom's MP3 sounds are their
 * frames over and over. The decoder still wants a real file to open first:
 * the player's own on the card, or with no card in, one of the speaker's
 * sounds other than the one read here. An MP3 that is not what it should be
 * is played the way Divoom plays it, by its path (0x60275d2), and starts
 * again when it ends.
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
	ramp_start(c);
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
	h->base = 0;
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
	if (id >= N_GEN + N_PCM) {
		if (path[0] && mp3_span(h)) {
			h->mode = SRC_LOOP;
			h->size = LOOP_BYTES;
			dec_open(c, path, 1, 1);        /* MP3 */
			return;
		}
		fclose(c->af);
		c->af = 0;
		scat(path, noise_path(c, id));
		dec_open(c, path, 1, 0);
		return;
	}
	h->size = 44 + wav_bytes(h);
	dec_open(c, path[0] ? path : 0, 4, 1);      /* WAV */
}

/*
 * Called on every pass of every loop (housekeeping): a sound that has just
 * started coming up a level at a time, the next track when one ends, a sleep
 * sound again when it ends, the card going while music plays, and the sleep
 * timer, which takes the level down to 0 over its last minute and then
 * switches the speaker off.
 */
static void snd_service(struct ctx *c)
{
	u32 t = now();
	knob_up(c);
	source_settle(c);               /* before a track that will not play is passed over, below */
	if (c->ramp < VOL_MAX && t - c->ramp_ms >= RAMP_MS &&
	    (c->s_kind == S_RADIO || (c->afd && c->a_run))) {
		c->ramp_ms = t;
		c->ramp++;
		vol_apply(c);
	}
	if (c->s_kind == S_MUSIC && t - c->alive_ms >= 1000) {
		struct lib *was = lib_use(c, L_MUSIC);
		c->alive_ms = t;
		if (!lib_there(c))
			lib_free(c);                /* the card is gone: the music with it */
		c->lb = was;
	}
	if (c->a_end && !c->s_paused) {
		if (c->s_kind == S_MUSIC) {
			struct lib *was = lib_use(c, L_MUSIC);
			/* a track that will not play is passed over; three in a row stop it */
			c->s_bad = c->a_err ? c->s_bad + 1 : 0;
			if (c->a_err && !lib_alive(c))
				lib_free(c);            /* not a bad file: the card is gone */
			else if (c->s_bad >= 3)
				snd_stop(c);
			else
				music_step(c, 1);
			c->lb = was;
		} else if (c->s_kind == S_NOISE) {
			if (c->a_err)
				snd_stop(c);
			else
				noise_play(c, c->s_item);
		}
	}
	if (c->sleep_end) {
		s32 left = (s32)(c->sleep_end - t), f = 0;
		if (left <= 0) {
			c->sleep_end = 0;
			power_off(c);
		}
		/* from the level it is at down to 0, evenly over the last minute */
		if (left < FADE_MS)
			f = c->vol - (c->vol * (left / 100) + FADE_MS / 100 - 1) / (FADE_MS / 100);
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
		/* back from the fade: up a level at a time from where it is */
		c->fade = 0;
		c->ramp = c->lvl > 0 ? (u8)c->lvl : 0;
		c->ramp_ms = now();
		vol_apply(c);
	}
}

/* ---- radio ---- */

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
	*(u32 *)(d + 428) = timer_get_ms() | 1;     /* its id: any number */
	n = (u32)out_channels() & 15;
	*(u16 *)(d + 4) = (u16)(2 | (n << 4));      /* two channels in, n out */
	*(u32 *)(d + 432) = 0x18;                   /* the FM input */
	d[436] = (u8)n;
	*(u32 *)(d + 8) = 44100;
	d[172] = 2;                                 /* priority */
	d[173] = 8;
	PSET(d + 180, linein_wait);
	clock_add(256);
	dec_add_wait(DEC_TASK, d + 164);
	return LINEIN_DEC != 0;                     /* the handler frees it when it fails */
}

static char *freq_str(char *d, u32 f)
{
	d = num(d, f / 100, 1);
	*d++ = '.';
	return num(d, f % 100 / 10, 1);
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

#define FM_BYTES 256
/*
 * The saved stations: a text file on the card, a frequency in MHz at the
 * start of each line ("89.1", "89.1 BBC"). Only its first 256 bytes count,
 * and only lines that start with a frequency of the band. Saving writes the
 * numbers alone: what the owner wrote after them is not kept.
 */
static void radio_load(struct ctx *c)
{
	void *f = fopen(FM_FILE, "r");
	u8 *b = SCRATCH;
	s32 n, i;
	u32 ip, nd, fr, nf, bad;
	if (!f)
		return;                     /* no card: keep what is in memory */
	n = fread(f, b, FM_BYTES);
	fclose(f);
	c->fm_n = 0;
	for (i = 0; i < n; ) {
		/* the number a line starts with; anything after it on the line
		 * is the owner's ("89.1 BBC") */
		while (i < n && (b[i] == ' ' || b[i] == '\t'))
			i++;
		ip = nd = fr = 0;
		while (i < n && digit((char)b[i]) && nd < 4) {
			ip = ip * 10 + (b[i++] - '0');
			nd++;
		}
		if (i + 1 < n && b[i] == '.' && digit((char)b[i + 1])) {
			fr = b[i + 1] - '0';
			i += 2;
		}
		bad = i < n && (digit((char)b[i]) || b[i] == '.');   /* "95.55", "1.2.3": not ours */
		nf = ip * 100 + fr * 10;
		if (!bad && nd >= 2 && nd <= 3 && nf >= FM_LOW && nf <= FM_HIGH)
			radio_add(c, nf);
		while (i < n && b[i] != '\n' && b[i] != '\r')
			i++;
		while (i < n && (b[i] == '\n' || b[i] == '\r'))
			i++;
	}
	c->fm_unsaved = 0;
}

/*
 * Written whole each time and always 256 bytes from the start of the file,
 * the rest of them line ends, so it does not matter whether the stock "w+"
 * empties a file that is there (0x60151fc only ever writes new ones): what
 * an older list leaves behind is written over. Read back to see that it is
 * there; if not, the screen says the stations are not kept.
 */
static void radio_save(struct ctx *c)
{
	char *b = (char *)SCRATCH, *e = b;
	void *f;
	s32 i, ok = 0;
	for (i = 0; i < c->fm_n; i++) {
		e = freq_str(e, c->fm_pre[i]);
		*e++ = '\n';
	}
	while (e < b + FM_BYTES)
		*e++ = '\n';
	c->fm_unsaved = 1;
	f = fopen(FM_FILE, "w+");
	if (!f)
		return;
	fseek(f, 0, 0);
	ok = fwrite(f, b, FM_BYTES) == FM_BYTES;
	fclose(f);
	f = ok ? fopen(FM_FILE, "r") : 0;
	if (!f)
		return;
	if (fread(f, b + FM_BYTES, FM_BYTES) == FM_BYTES) {
		for (i = 0; i < FM_BYTES && b[i] == b[FM_BYTES + i]; i++)
			;
		c->fm_unsaved = i < FM_BYTES;
	}
	fclose(f);
}

static void radio_tune(struct ctx *c, u32 f)
{
	if (f < FM_LOW)
		f = FM_HIGH;
	if (f > FM_HIGH)
		f = FM_LOW;
	c->fm_freq = (u16)f;
	c->fm_hold = 1;                 /* no noise while the chip moves, whatever the knob does */
	vol_apply(c);
	fm_set_fre(c->fm, (u16)f);
	c->fm_hold = 0;
	vol_apply(c);
}

/* Off, in the order Divoom's radio leaves (0x6054a32): the stream, its "radio
 * is on" mark, the amplifier back, the chip's power. */
static void radio_off(struct ctx *c)
{
	/* gently, as every other sound stops: the stage to 0, a moment for
	 * its fade, and only then the chip's mute and the stream */
	if (c->s_kind == S_RADIO && DVOL_LIST && c->lvl > 0 && !c->fm_muted) {
		c->lvl = 0;
		dvol_set_named(DVOL_LIST, MUSIC_NAME, 0, 0);
		sleep_ms(120);
	}
	c->fm_hold = 0;
	fm_mute(c->fm, 1);
	c->fm_muted = 1;
	if (LINEIN_DEC)
		linein_close();
	fm_close(c->fm);
	FM_ON = 0;
	fm_amp(1);
	fm_power(0);
	c->s_kind = S_OFF;
}

/*
 * Switches the radio on, in the order Divoom's own radio does (0x6054368):
 * power, its "radio is on" mark (which keeps the chip from sleeping,
 * 0x6056398), the system clock to 192 MHz as every Divoom app sets it on
 * entry (0x6054388), the bus, ask the chip who it is, set it up, the
 * amplifier's FM setting, then the stream.
 *
 * The chip is asked who it is before anything that plays is stopped, with
 * that sound taken down to 0 for the moment (the power, the clock and the
 * bus change under it): with no chip it comes back up and plays on.
 *
 * Nothing is heard until the stream's volume stage is there and at 0: the
 * chip stays muted through all of it. The stage is made at full level and
 * given the saved music level by the stock handler (0x6058c3c); that level
 * is saved as 0 first, so the stage never holds more than 0 before the
 * player takes the chip's mute off and brings the level up a step at a time
 * (snd_service). The knob's level is saved again when the stage has reached
 * it (vol_apply).
 * 0: the chip does not answer. -1: the stream did not start.
 */
static s32 radio_on(struct ctx *c)
{
	u32 t;
	if (c->s_kind == S_RADIO)
		snd_stop(c);
	if (c->afd && !c->a_end && c->lvl > 0) {
		c->ramp = 0;
		vol_apply(c);
		sleep_ms(120);
	}
	zero(c->fm, sizeof c->fm);
	c->fm[1] = 50;                  /* the bus delay Divoom's board file gives (0x60b6da5) */
	fm_power(1);
	FM_ON = 1;
	app_clock_192();
	sleep_ms(100);
	soft_iic_init(0);
	if (!fm_read_id(c->fm)) {
		FM_ON = 0;
		fm_power(0);
		ramp_start(c);              /* what was playing plays on, up from 0 */
		return 0;
	}
	snd_stop(c);
	source_cap(c, S_RADIO);
	fm_init(c->fm);
	fm_mute(c->fm, 1);
	c->fm_muted = 1;
	FM_BAND = 0;
	if (c->fm_freq < FM_LOW || c->fm_freq > FM_HIGH)
		c->fm_freq = c->fm_n ? c->fm_pre[0] : FM_LOW;
	fm_set_fre(c->fm, c->fm_freq);
	fm_amp(0);
	c->saved = 0;
	app_audio_set_volume(1, 0, 0);
	if (!linein_open())
		goto fail;
	for (t = now(); !DVOL_LIST || !dvol_find(DVOL_LIST, LINEIN_NAME); nap())
		if (now() - t > 2000 || !LINEIN_DEC)
			goto fail;
	/* the stock handler sets the stage to the saved level right after it
	 * has made it (0x6058c3c): let it, before the chip's mute comes off */
	for (t = now(); now() - t < 100; nap())
		wdt_clear();
	if (!LINEIN_DEC)
		goto fail;
	c->s_kind = S_RADIO;
	drop_ups(c);                    /* the knob turned up while it started, unheard, is not a level */
	c->src_new = 0;                 /* the radio has been used now */
	c->lvl = -1;
	ramp_start(c);
	vol_apply(c);                   /* the stage to 0, then the chip's mute off */
	return 1;
fail:
	radio_off(c);
	source_undo(c);
	vol_apply(c);                   /* Divoom keeps the knob's level again, not 0 */
	return -1;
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
	if (c->s_kind == S_MUSIC) {
		struct lib *was = lib_use(c, L_MUSIC);
		const char *name = STR(c, EP(c, c->s_item).name);
		c->lb = was;
		return name;
	}
	if (c->s_kind == S_NOISE)
		return noise_name(c, c->s_item);
	if (c->s_kind != S_RADIO)
		return 0;
	e = scat(e, "FM ");
	freq_str(e, c->fm_freq);
	return c->tmp;
}

/* The moon and "14m": what is left of the sleep timer, for a corner of a screen. 0 when it is not set. */
static char *sleep_str(struct ctx *c, char *d)
{
	char *e;
	if (!c->sleep_end)
		return 0;
	e = scat(d, I_MOON);
	e = num(e, (c->sleep_end - now() + 59999) / 60000, 1);
	scat(e, "m");
	return d;
}

#define M_BIG 24

/* Row k: draws it at y (not with fb 0) and returns its height. */
static s32 menu_row(struct ctx *c, u8 *fb, s32 y, struct menu *m, const struct cols *cols, s32 k)
{
	s32 h, sel = k == m->sel, on = m->mark && m->mark(c, k);
	const char *t = m->name(c, k);
	if (!m->big) {
		h = row(fb, y, t, cols, sel, on, 4);
		if (!sel || k || !m->note)
			return h;
		if (fb) {
			s32 end;
			fill(fb, 0, y + h - 1, W, 15, C_SEL);
			fill(fb, 0, y + h - 1, 2, 15, C_MARK);
			hint_run(fb, COL_X, y + h + 2, m->note, &end);
		}
		return h + 15;
	}
	if (fb) {
		if (sel) {
			fill(fb, 0, y, W, M_BIG - 1, C_SEL);
			fill(fb, 0, y, 2, M_BIG - 1, C_MARK);
		}
		text(fb, COL_X + COL_W, y + 8, t, sel ? C_WHITE : C_GREY, 1, 0);
		if (on)
			text(fb, COL_X, y + 8, I_VOL, C_MARK, 1, 0);
	}
	return M_BIG;
}

/* A list. Without a title or a corner it has no title row: the rows start at
 * the top, and the knob's level, when it moves, is drawn over them. */
static void draw_menu(struct ctx *c, struct menu *m)
{
	u8 *fb = backbuf(c);
	s32 k, y, end, y0 = 0, bottom = H - (m->foot || m->foot_r ? 15 : 0) - (m->hint ? hint_h(m->hint) : 0);
	struct cols cols;
	list_cols(c, &cols, m->name, m->n, m->nums);
	fill(fb, 0, 0, W, H, C_BLACK);
	if (m->title || m->corner) {
		y0 = m->title && !m->plain ? title(fb, m->title) : 1 + LINE;
		if (m->title && m->plain)
			hint_run(fb, COL_X, 3, m->title, &end);       /* Home: what the Back button does there */
		if (m->corner && !corner(c, fb, 3))
			text(fb, W - 5 - text_w(m->corner, 1), 3, m->corner, C_GREY, 1, 0);
		fill(fb, 0, y0, W, 1, C_DIM);
	}
	y0 += 2;
	if (m->sel < m->top)
		m->top = m->sel;
	while (y0 + (m->sel - m->top) * (m->big ? M_BIG : ROW) + menu_row(c, 0, 0, m, &cols, m->sel) > bottom)
		m->top++;
	for (k = m->top, y = y0; k < m->n && y + menu_row(c, 0, 0, m, &cols, k) <= bottom; k++)
		y += menu_row(c, fb, y, m, &cols, k);
	if (!m->corner)
		corner(c, fb, 3);
	y = bottom;
	if (m->foot || m->foot_r) {
		s32 w = m->foot_r ? text_w(m->foot_r, 1) + 8 : 0;
		fill(fb, 0, y, W, 1, C_DIM);
		if (m->foot) {
			text(fb, COL_X, y + 5, I_VOL, C_MARK, 1, 0);
			text_cut(fb, COL_X + COL_W, y + 5, m->foot, C_GREY, 1, W - 4 - COL_X - COL_W - w);
		}
		if (m->foot_r)
			text(fb, W - 4 - text_w(m->foot_r, 1), y + 5, m->foot_r, C_GREY, 1, 0);
	}
	if (m->hint)
		hint_strip(fb, m->hint);
	show(c);
}

static s32 saver(struct ctx *c);
/*
 * One pass of a screen's loop: the housekeeping, the screensaver when no key
 * has come for a while, the knob (a turn is the volume, its press is mute,
 * here as everywhere; shown for a moment), and the next key. *redraw is set
 * when the screen is stale.
 */
static s32 menu_wait(struct ctx *c, s32 *redraw)
{
	s32 a;
	housekeeping(c);
	if (c->vol_until && (s32)(c->vol_until - now()) <= 0) {
		c->vol_until = 0;
		*redraw = 1;
	}
	if (warn_due(c) || hint_gone(c))
		*redraw = 1;
	if (now() - c->key_ms >= SAVER_MS) {
		a = saver(c);
		*redraw = 1;                /* whatever woke it, the screen behind is drawn again */
		if (a == A_NONE)
			hint_touch(c);          /* a key woke it, and that is all the key did */
	} else {
		a = next_action(c);
	}
	if (a == A_VOLUP || a == A_VOLDN || a == A_MUTE) {
		knob(c, a);
		c->vol_until = now() + 1500;
		a = A_NONE;
		*redraw = 1;
	} else if (a == A_NONE) {
		nap();
	} else {
		hint_touch(c);
		*redraw = 1;
	}
	return a;
}

/* A message until a key or for a few seconds. */
/* A message until Back or for a few seconds. */
static void notice(struct ctx *c, const char *big, const char *l1, const char *l2)
{
	u32 t = now();
	flush(c);
	message4(c, 0, big, l1, l2, HINT_CLOSE);
	while (now() - t < 3000) {
		housekeeping(c);
		if (next_key(c) == A_BACK)
			break;
		if (warn_due(c))
			message4(c, 0, big, l1, l2, HINT_CLOSE);
		nap();
	}
	flush(c);
}

/*
 * The videos or the music of the card, read now. With no card in, or none of
 * that kind on it, says so and waits for a card that has some; Back goes
 * back (0). A card with more on it than the player can hold is shown as far
 * as it goes, and that is said once.
 */
static s32 lib_wait(struct ctx *c, s32 kind)
{
	s32 n, shown = 2, redraw = 0;
	u32 t = 0;
	flush(c);
	for (;;) {
		if (!t || now() - t >= 1000) {
			n = lib_want(c, kind);
			t = now() | 1;
			if (n > 0) {
				if (c->lb->over == 1) {
					c->lb->over = 2;
					if (c->lb->ns >= MAX_SHOWS)
						notice(c, "Too many", "Only the first 200", "folders are shown");
					else
						notice(c, "Too many", "More files on the card", "than can be shown");
				}
				return n;
			}
			if (shown != n) {
				if (n)
					message4(c, I_SD, "Insert card", kind == L_MUSIC ? "With a Music folder" : "With a Videos folder",
					         0, HINT_CLOSE);
				else if (kind == L_MUSIC)
					message4(c, I_SD, "No music", "Put a folder per album", "in Music on the card", HINT_CLOSE);
				else
					message4(c, I_SD, "No videos", "Put a folder per show", "in Videos on the card", HINT_CLOSE);
				shown = n;
			}
		}
		if (menu_wait(c, &redraw) == A_BACK) {
			flush(c);
			return 0;
		}
		if (redraw)
			shown = 2;
		redraw = 0;
	}
}

/* ---------- screensaver ---------- */

static const char *const months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
	"Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

/*
 * The screen dimmed, with the time (when the clock has been set), what is
 * playing and the sleep timer; it all moves a little every minute. The
 * backlight goes to Divoom's lowest step, for a dark room, so everything is
 * drawn white on black and the time as large as fits: that is as readable
 * as a dim screen gets. Any key brings the screen back; the knob's turn or
 * press is returned, to do what the knob does, and nothing else is.
 */
static s32 saver(struct ctx *c)
{
	u8 keep = c->bright;
	u32 drawn = 0, key = c->key_ms;
	s32 a;
	if (keep > SAVER_DIM)
		c->bright = SAVER_DIM;
	for (;;) {
		u32 t = now();
		housekeeping(c);
		a = next_action(c);
		/* also the key that only stopped the sleep timer (next_action) */
		if (a != A_NONE || c->key_ms != key)
			break;
		if (!drawn || t - drawn >= 5000 || warn_due(c)) {
			u8 *fb = backbuf(c);
			struct sys_time st;
			const char *what = playing(c);
			char line[48], *e;
			s32 step = (s32)(t / 60000 % 8), x = step % 4 * 3, y = 4 + step / 2 * 8;
			drawn = t | 1;
			WHERE("saver");
			fill(fb, 0, 0, W, H, C_BLACK);
			now_clock(c, &st);
			if (clock_ok(&st)) {
				hhmm(line, &st);
				text(fb, 4 + x, y + 4, line, C_WHITE, 4, 0);
				e = num(line, st.day, 1);
				*e++ = ' ';
				e = scat(e, months[st.month - 1]);
				*e++ = ' ';
				num(e, st.year, 4);
				text(fb, 5 + x, y + 43, line, C_WHITE, 1, 0);
				y += 56;
			} else if (!what && !c->sleep_end) {
				/* nothing to say: a mark that the speaker is on */
				fill(fb, 5 + x, y + 10, 3, 3, C_WHITE);
			}
			if (what) {
				scopy(line, what, sizeof line - 1);
				text(fb, 5 + x, y, c->s_paused ? I_PAUSE : I_PLAY, C_MARK, 1, 0);
				wrap(fb, 5 + COL_W + x, y, line, C_WHITE, W - 5 - COL_W - 11, 2);
				y += 2 * LINE + 2;
			}
			if (sleep_str(c, line))
				text(fb, 5 + x, y, line, C_WHITE, 1, 0);
			show(c);
		}
		nap();
	}
	flush(c);                       /* the rest of that key press is not for the screen behind */
	c->rep_n = 0;
	c->bright = keep;
	c->key_ms = now();
	return a == A_VOLUP || a == A_VOLDN || a == A_MUTE ? a : A_NONE;
}

/* ---------- music ---------- */

static const char *album_name(struct ctx *c, s32 i) { return show_name(c, i); }
static s32 album_mark(struct ctx *c, s32 i) { return c->s_kind == S_MUSIC && album_of(c, c->s_item) == i; }
static s32 track_mark(struct ctx *c, s32 i) { return c->s_kind == S_MUSIC && c->s_item == ep_video(c, i); }

/* The sleep timer's time left, at the right, just above a screen's bar. */
static void draw_sleep(struct ctx *c, u8 *fb, s32 solid, s32 lift)
{
	char t[16];
	if (!sleep_str(c, t))
		return;
	if (solid)
		fill(fb, W - 8 - text_w(t, 1), H - 31 - lift, text_w(t, 1) + 8, 13, C_BAR);
	text(fb, W - 4 - text_w(t, 1), H - 28 - lift, t, C_GREY, 1, 0);
}

static void draw_playing(struct ctx *c)
{
	u8 *fb = backbuf(c);
	s32 s = album_of(c, c->s_item), y;
	const char *album = show_name(c, s);
	WHERE("track");
	fill(fb, 0, 0, W, H, C_BLACK);
	y = title(fb, album);
	corner(c, fb, 3);
	fill(fb, 0, y, W, 1, C_DIM);
	/* the name, large when it fits like that, down to the bar */
	{
		const char *name = STR(c, EP(c, c->s_item).name);
		s32 big = (H - 18 - y - 4) / (2 * LINE);
		if (wrapx(0, 0, 0, name, 0, W - 8, big + 1, 2) <= big)
			wrapx(fb, 5, y + 8, name, C_WHITE, W - 8, big, 2);
		else
			wrap(fb, 5, y + 7, name, C_WHITE, W - 9, (H - 18 - y - 6) / LINE);
	}
	if (!hints(c, fb, c->s_paused ? HINT_TRACK("Play") : HINT_TRACK("Pause"), 18, hint_on(c)))
		draw_sleep(c, fb, 0, 0);
	draw_bar(c, fb, (u32)music_sec(c) * 1000, music_total(c) * 1000, c->s_paused, 0);
	show(c);
}

/* The track that plays, until Back (the music goes on) or it stops. */
static void music_screen(struct ctx *c)
{
	s32 a, redraw = 1, item = -1;
	u32 drawn = 0;
	flush(c);
	hint_touch(c);
	c->no_rep = 1;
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
		case A_LEFT:
		case A_RIGHT:
			if (c->afd && c->a_run && !c->a_end && !c->s_paused)
				dec_skip(FD_DEC(c->afd), a == A_LEFT);
			break;
		case A_UP:
			/* past the first 3 s, "previous" starts this track again */
			if (music_sec(c) > 3 || c->s_item == c->lb->sfirst[album_of(c, c->s_item)])
				music_play(c, c->s_item);
			else
				music_step(c, -1);
			break;
		case A_DOWN:
			if (c->s_item + 1 < c->lb->sfirst[album_of(c, c->s_item) + 1])
				music_step(c, 1);
			break;
		case A_BACK:
			c->no_rep = 0;
			flush(c);
			return;
		}
	}
	c->no_rep = 0;
	flush(c);
	if (c->s_bad >= 3) {
		c->s_bad = 0;
		notice(c, "Can't play", "These are not music", "files the speaker knows");
	}
}

/* Albums (the folders in MUSIC), then an album's tracks, then the track. */
static void music(struct ctx *c)
{
	struct menu m;
	s32 a, n, list = 0, redraw = 1;
	u32 poll = now();
	lib_use(c, L_MUSIC);
	if (c->s_kind == S_MUSIC) {
		/* straight to what is playing; Back from there is its album */
		c->lb->shw = album_of(c, c->s_item);
		c->lb->sel = c->s_item - c->lb->sfirst[c->lb->shw];
		list = 1;
		music_screen(c);
	} else {
		if (lib_wait(c, L_MUSIC) <= 0)
			return;
		if (c->m_keep && c->m_keep <= c->lb->nv) {
			/* the track that was on when the videos took the music's place */
			c->lb->shw = album_of(c, c->m_keep - 1);
			c->lb->sel = c->m_keep - 1 - c->lb->sfirst[c->lb->shw];
			c->lb->top = 0;
			list = 1;
		}
		c->m_keep = 0;
	}
	zero(&m, sizeof m);
	for (;;) {
		if (c->lb->kind != L_MUSIC)
			return;
		if (redraw) {
			m.title = list ? show_name(c, c->lb->shw) : 0;
			m.n = list ? ep_count(c) : c->lb->ns;
			m.sel = list ? c->lb->sel : c->lb->shw;
			m.top = list ? c->lb->top : 0;
			m.name = list ? track_name : album_name;
			m.mark = list ? track_mark : album_mark;
			m.nums = (u8)list;
			WHERE(list ? "tracks" : "albums");
			draw_menu(c, &m);
			if (list)
				c->lb->top = m.top;
			redraw = 0;
		}
		a = menu_wait(c, &redraw);
		if (a == A_NONE) {
			if (now() - poll > 1000) {
				poll = now();
				if (!lib_there(c)) {
					lib_free(c);
					return;
				}
			}
			continue;
		}
		n = m.n;
		if (!list) {
			switch (a) {
			case A_UP:
				c->lb->shw = (c->lb->shw + n - 1) % n;
				break;
			case A_DOWN:
				c->lb->shw = (c->lb->shw + 1) % n;
				break;
			case A_OK:
				list = 1;
				c->lb->sel = 0;
				c->lb->top = 0;
				break;
			case A_BACK:
				return;
			}
		} else {
			switch (a) {
			case A_UP:
				c->lb->sel = (c->lb->sel + n - 1) % n;
				break;
			case A_DOWN:
				c->lb->sel = (c->lb->sel + 1) % n;
				break;
			case A_OK:
				if (!track_mark(c, c->lb->sel)) {
					c->s_bad = 0;
					if (c->s_kind != S_MUSIC) {
						snd_stop(c);
						source_cap(c, S_MUSIC);     /* music after something else, or after nothing */
					}
					music_play(c, ep_video(c, c->lb->sel));
					if (c->a_err)
						source_undo(c);
				}
				music_screen(c);
				if (c->s_kind == S_MUSIC && album_of(c, c->s_item) == c->lb->shw)
					c->lb->sel = c->s_item - c->lb->sfirst[c->lb->shw];
				break;
			case A_BACK:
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
	e = scat(c->tmp, I_MOON " Timer: ");
	if (!c->sleep_end)
		return scat(e, "off"), c->tmp;
	e = num(e, (c->sleep_end - now() + 59999) / 60000, 1);
	scat(e, " min");
	return c->tmp;
}

static s32 sleep_mark(struct ctx *c, s32 i)
{
	return i > 0 && c->s_kind == S_NOISE && c->s_item == c->noise_id[i - 1];
}

static void noise_start(struct ctx *c, s32 id)
{
	snd_stop(c);
	source_cap(c, S_NOISE);
	noise_play(c, id);
	if (c->a_err)
		source_undo(c);
}

/*
 * A sleep sound, playing or stopped: a playing screen as the others are.
 * Up and down are the sound before and the next one, press starts and
 * stops, left and right have nothing to do. Returns the sound it was left on.
 */
static s32 sleep_screen(struct ctx *c, s32 i)
{
	s32 a, redraw = 1, on = -1;
	u32 drawn = 0;
	flush(c);
	hint_touch(c);
	c->no_rep = 1;
	for (;;) {
		s32 is = c->s_kind == S_NOISE && c->s_item == c->noise_id[i];
		if (redraw || is != on || (c->sleep_end && now() - drawn >= 5000)) {
			u8 *fb = backbuf(c);
			const char *name = noise_name(c, c->noise_id[i]);
			char t[16];
			on = is;
			WHERE("sleep sound");
			fill(fb, 0, 0, W, H, C_BLACK);
			/* in the middle of the screen; the controls come under it */
			center(fb, 30, on ? "Playing" : "Stopped", on ? C_MARK : C_GREY, 1);
			if (text_w(name, 2) <= W - 4)
				center(fb, 48, name, C_WHITE, 2);
			else if (text_w(name, 1) <= W - 4)
				center(fb, 50, name, C_WHITE, 1);
			else
				wrap(fb, 5, 46, name, C_WHITE, W - 9, 2);
			if (sleep_str(c, t))
				center(fb, 80, t, C_GREY, 1);
			corner(c, fb, 3);
			hints(c, fb, on ? HINT_SOUND("Stop") : HINT_SOUND("Play"), 0, hint_on(c));
			show(c);
			drawn = now();
			redraw = 0;
		}
		a = menu_wait(c, &redraw);
		switch (a) {
		case A_UP:
		case A_DOWN:
			if (a == A_UP ? i > 0 : i + 1 < c->noise_n) {
				i += a == A_UP ? -1 : 1;
				noise_start(c, c->noise_id[i]);
			}
			break;
		case A_OK:
			if (c->s_kind == S_NOISE && c->s_item == c->noise_id[i])
				snd_stop(c);
			else
				noise_start(c, c->noise_id[i]);
			break;
		case A_BACK:
			c->no_rep = 0;
			flush(c);
			return i;
		}
	}
}

/* The timer on the first row (press: the next length), then the sounds;
 * press starts one and shows it. */
static void sleep_sounds(struct ctx *c)
{
	struct menu m;
	s32 a, i, redraw = 1;
	u32 drawn = 0;
	noise_find(c);
	zero(&m, sizeof m);
	m.n = c->noise_n + 1;
	m.sel = c->noise_sel;
	m.top = c->noise_top;
	m.name = sleep_row;
	m.mark = sleep_mark;
	m.note = I_JOY " Press: Change";
	flush(c);
	/* straight to the sound that plays; Back from there is this list */
	for (i = 0; i < c->noise_n; i++)
		if (sleep_mark(c, i + 1)) {
			m.sel = sleep_screen(c, i) + 1;
			break;                  /* whatever plays by now: Back was for that screen */
		}
	for (;;) {
		if (redraw || (c->sleep_end && now() - drawn >= 5000)) {
			WHERE("sleep list");
			draw_menu(c, &m);
			drawn = now();
			redraw = 0;
		}
		a = menu_wait(c, &redraw);
		switch (a) {
		case A_UP:
			m.sel = (m.sel + m.n - 1) % m.n;
			break;
		case A_DOWN:
			m.sel = (m.sel + 1) % m.n;
			break;
		case A_OK:
			if (!m.sel) {
				sleep_set(c, (c->sleep_sel + 1) % (s32)sizeof sleep_min);
				break;
			}
			if (!sleep_mark(c, m.sel))
				noise_start(c, c->noise_id[m.sel - 1]);
			m.sel = sleep_screen(c, m.sel - 1) + 1;
			redraw = 1;
			break;
		case A_BACK:
			c->noise_sel = (u8)m.sel;
			c->noise_top = (u8)m.top;
			return;
		}
	}
}

/* ---------- radio ---------- */

static s32 radio_is_on(struct ctx *c) { return c->s_kind == S_RADIO; }

/* The rows of the radio's list: the saved stations, tuning by hand, the scan. */
static const char *radio_row(struct ctx *c, s32 i)
{
	if (i < c->fm_n) {
		freq_str(c->tmp, c->fm_pre[i]);
		return c->tmp;
	}
	return i == c->fm_n ? "Tune" : "Scan";
}

static s32 radio_mark(struct ctx *c, s32 i) { return radio_is_on(c) && i < c->fm_n && c->fm_pre[i] == c->fm_freq; }

/* The saved station next below (d < 0) or above the frequency that is on; 0 when there is none. */
static u32 radio_near(struct ctx *c, s32 d)
{
	u32 best = 0, f;
	s32 i;
	for (i = 0; i < c->fm_n; i++) {
		f = c->fm_pre[i];
		if (d < 0 ? f < c->fm_freq && f > best : f > c->fm_freq && (!best || f < best))
			best = f;
	}
	return best;
}

/* The radio's playing screen: the frequency, large; how strong the station
 * is; whether it is kept; the controls. Grey when the radio is off. */
static void radio_draw(struct ctx *c)
{
	u8 *fb = backbuf(c);
	char t[16];
	s32 x, i, on = radio_is_on(c), bars = on ? FM_RSSI / 12 : 0, kept = radio_find(c, c->fm_freq) >= 0;
	WHERE("radio");
	fill(fb, 0, 0, W, H, C_BLACK);
	freq_str(t, c->fm_freq);
	x = text(fb, 6, 32, t, on ? C_WHITE : C_DIM, 3, 0);
	text(fb, x + 2, 48, "MHz", C_GREY, 1, 0);
	for (i = 0; i < 4 && on; i++)
		fill(fb, W - 30 + i * 6, 70 - i * 3, 4, 4 + i * 3, i < bars ? C_ACCENT : C_SEL);
	if (!on)
		text(fb, 8, 10, "Radio off", C_GREY, 1, 0);
	else if (kept)
		text(fb, 8, 10, c->fm_unsaved ? "Saved " I_SD " ?" : "Saved", C_MARK, 1, 0);
	if (sleep_str(c, t))
		text(fb, 8, 66, t, C_GREY, 1, 0);
	/* the dial: the band, a tick for each saved station, and where it is tuned */
	fill(fb, 10, 91, 141, 1, C_DIM);
	for (i = 0; i < c->fm_n; i++)
		fill(fb, 10 + (c->fm_pre[i] - FM_LOW) * 140 / (FM_HIGH - FM_LOW), 86, 1, 5, C_GREY);
	fill(fb, 9 + (c->fm_freq - FM_LOW) * 140 / (FM_HIGH - FM_LOW), 80, 3, 12, on ? C_MARK : C_DIM);
	text(fb, 6, 97, "88", C_DIM, 1, 0);
	text(fb, W - 6 - text_w("108", 1), 97, "108", C_DIM, 1, 0);
	corner(c, fb, 10);
	/* with the list full there is nothing a held press can save */
	hints(c, fb, !on ? HINT_RADIO_OFF : kept ? HINT_RADIO("Delete") :
	      c->fm_n < FM_MAX ? HINT_RADIO("Save") : HINT_RADIO_FULL, 0, hint_on(c));
	show(c);
}

/*
 * Every 100 kHz of the band; what the chip calls a station is kept. The
 * stations found replace the saved ones only when the scan gets to the end
 * of the band and has found some: stopped by a key, or with nothing found,
 * the saved ones stay as they were.
 */
static s32 radio_start(struct ctx *c, u32 f);

static void radio_scan(struct ctx *c)
{
	u16 keep[FM_MAX], back;
	s32 mine = 0;
	u32 f;
	s32 i, kept = c->fm_n, done = 0, found = 0;
	char l1[24], *e;
	if (!radio_is_on(c)) {
		if (!radio_start(c, 0))
			return;
		mine = 1;                   /* the scan switched the radio on */
	}
	for (i = 0; i < kept; i++)
		keep[i] = c->fm_pre[i];
	back = c->fm_freq;
	c->fm_n = 0;
	flush(c);
	c->fm_hold = 1;                 /* muted until it is tuned again, whatever the knob does */
	vol_apply(c);
	for (f = FM_LOW; !done; f += 10) {
		housekeeping(c);
		if (c->s_kind != S_RADIO)
			return;                 /* the sleep timer is not this function's to outlive */
		if (next_key(c) == A_BACK)
			break;                  /* Back: stop, and nothing changes */
		if (fm_set_fre(c->fm, (u16)f))
			radio_add(c, f);
		nap();
		done = f >= FM_HIGH;
		if (f % 50 == 0 || done) {
			e = freq_str(l1, f);
			scat(e, " MHz");
			message4(c, 0, "Scanning", l1, 0, I_BACK " Stop");
		}
	}
	if (done && c->fm_n) {
		radio_save(c);
		back = c->fm_pre[0];
		e = num(l1, c->fm_n, 1);
		scat(e, " found");
		found = 1;
	} else {
		c->fm_n = (u8)kept;
		for (i = 0; i < kept; i++)
			c->fm_pre[i] = keep[i];
		/* a scan that switched the radio on and found nothing to play
		 * does not leave it on, hissing between stations */
		if (mine && c->s_kind == S_RADIO)
			snd_stop(c);
		if (done)                   /* stopped by Back: straight back, no notice */
			notice(c, "None found", "The saved stations", "are as they were");
	}
	flush(c);
	if (c->s_kind == S_RADIO) {
		ramp_start(c);              /* after that long a silence, up from 0 */
		radio_tune(c, back);
	}
	if (found)                      /* how many, with the first of them on by now */
		notice(c, l1, 0, 0);
}

/* Yes (the joystick's press: 1) or no (Back, or ten seconds) to what a held
 * press asks for: taking a station off the list, or putting it on. */
static s32 radio_ask(struct ctx *c, const char *what, u32 f)
{
	char l1[24], *e;
	u32 t = now();
	s32 a;
	e = freq_str(l1, f);
	scat(e, " MHz");
	flush(c);
	message4(c, 0, what, l1, 0, HINT_ASK);
	while (now() - t < 10000) {
		housekeeping(c);
		a = next_key(c);
		if (a == A_OK || a == A_BACK)
			return a == A_OK;
		if (warn_due(c))            /* the sleep timer's last minute is said here too */
			message4(c, 0, what, l1, 0, HINT_ASK);
		nap();
	}
	return 0;
}

/* Switches the radio on, at f when that is a frequency; says so when it
 * will not start. */
static s32 radio_start(struct ctx *c, u32 f)
{
	s32 r;
	if (f)
		c->fm_freq = (u16)f;
	r = radio_on(c);
	if (r > 0)
		return 1;
	if (r)
		notice(c, "No radio", "Its sound did", "not start");
	else
		notice(c, "No radio", "The FM chip did", "not answer");
	flush(c);
	return 0;
}

/*
 * The station that is on (or the radio, off): a playing screen. Left and
 * right tune by hand, up and down are the saved station above and below
 * on the dial (up is up),
 * press switches the radio off and on, press held saves the station or
 * takes it off the list (after asking). Back leaves the radio as it is.
 */
static void radio_screen(struct ctx *c)
{
	s32 a, redraw = 1, on, i;
	u32 drawn = 0, f;
	flush(c);
	hint_touch(c);
	c->no_rep = 1;
	for (;;) {
		on = radio_is_on(c);
		if (redraw || now() - drawn >= 1000) {
			radio_draw(c);
			drawn = now();
			redraw = 0;
		}
		c->want_hold = on;
		a = menu_wait(c, &redraw);
		c->want_hold = 0;
		if (on != radio_is_on(c)) {
			redraw = 1;             /* the sleep timer, or the chip going */
			continue;
		}
		switch (a) {
		case A_LEFT:
		case A_RIGHT:
			if (on)
				radio_tune(c, c->fm_freq + (a == A_LEFT ? -10 : 10));
			break;
		case A_UP:
		case A_DOWN:
			/* up: the next station up the dial */
			f = radio_near(c, a == A_UP ? 1 : -1);
			if (on && f)
				radio_tune(c, f);
			break;
		case A_OK:
			if (on)
				snd_stop(c);
			else
				radio_start(c, 0);
			break;
		case A_HOLD:
			i = radio_find(c, c->fm_freq);
			if (i >= 0) {
				if (radio_ask(c, "Delete?", c->fm_freq)) {
					for (c->fm_n--; i < c->fm_n; i++)
						c->fm_pre[i] = c->fm_pre[i + 1];
					radio_save(c);
				}
			} else if (c->fm_n >= FM_MAX) {
				notice(c, "List full", "Delete a station", "to save this one");
			} else if (radio_ask(c, "Save?", c->fm_freq)) {
				radio_add(c, c->fm_freq);
				radio_save(c);
			}
			flush(c);
			hint_touch(c);          /* back on this screen */
			redraw = 1;
			break;
		case A_BACK:
			c->no_rep = 0;
			flush(c);
			return;
		}
	}
}

/*
 * The radio: a list, as music is. The saved stations, "tune" (the radio at
 * the frequency it was left on) and "scan". Press on a station plays it and
 * shows it; nothing that plays is stopped before that. With the radio on
 * it opens on the station's own screen, and Back from there is this list.
 */
static void radio(struct ctx *c)
{
	struct menu m;
	s32 a, redraw = 1, i, on;
	radio_load(c);
	flush(c);
	zero(&m, sizeof m);
	m.name = radio_row;
	m.mark = radio_mark;
	m.sel = c->fm_sel;
	m.top = c->fm_top;
	if (radio_is_on(c)) {
		radio_screen(c);
		i = radio_find(c, c->fm_freq);
		m.sel = i >= 0 ? i : c->fm_n;
	}
	for (;;) {
		m.n = c->fm_n + 2;
		if (m.sel >= m.n)
			m.sel = m.n - 1;
		if (redraw) {
			WHERE("radio list");
			draw_menu(c, &m);
			redraw = 0;
		}
		on = radio_is_on(c);
		a = menu_wait(c, &redraw);
		if (on != radio_is_on(c))
			redraw = 1;
		switch (a) {
		case A_UP:
			m.sel = (m.sel + m.n - 1) % m.n;
			break;
		case A_DOWN:
			m.sel = (m.sel + 1) % m.n;
			break;
		case A_OK:
			if (m.sel > c->fm_n) {
				radio_scan(c);
				m.sel = 0;
			} else {
				u32 f = m.sel < c->fm_n ? c->fm_pre[m.sel] : 0;
				if (!radio_is_on(c)) {
					if (!radio_start(c, f))
						break;
				} else if (f && f != c->fm_freq) {
					radio_tune(c, f);
				}
				radio_screen(c);
				i = radio_find(c, c->fm_freq);
				m.sel = i >= 0 ? i : c->fm_n;
			}
			redraw = 1;
			break;
		case A_BACK:
			c->fm_sel = (u8)m.sel;
			c->fm_top = (u8)m.top;
			return;
		}
	}
}

/* ---------- videos ---------- */

/* Shows on a shelf (left/right), then a show's episodes (up/down). Back on
 * the shelf is the way to the home menu; up and down do nothing there. Music, a sleep sound or the
 * radio plays on until a video is started. */
static void library(struct ctx *c)
{
	s32 a, n, list = 0, redraw = 1;
	u32 poll = now();
	c->lb->sel = 0;
	flush(c);
	for (;;) {
		lib_use(c, L_VIDEO);
		if (c->lb->kind != L_VIDEO || c->lb->nv <= 0)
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
				if (!lib_there(c)) {
					lib_free(c);
					return;
				}
			}
			continue;
		}
		n = ep_count(c);
		if (!list) {
			switch (a) {
			case A_LEFT:
				c->lb->shw = (c->lb->shw + c->lb->ns - 1) % c->lb->ns;
				break;
			case A_RIGHT:
				c->lb->shw = (c->lb->shw + 1) % c->lb->ns;
				break;
			case A_OK:
				if (n == 1) {
					play_from(c, 0);
				} else {
					list = 1;
					c->lb->sel = 0;
					c->lb->top = 0;
				}
				break;
			case A_BACK:
				return;
			}
		} else {
			switch (a) {
			case A_UP:
				c->lb->sel = (c->lb->sel + n - 1) % n;
				break;
			case A_DOWN:
				c->lb->sel = (c->lb->sel + 1) % n;
				break;
			case A_OK:
				play_from(c, c->lb->sel);
				break;
			case A_BACK:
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

static const char *const home_names[] = { "Videos", "Music", "Radio", "Sleep Sounds" };
static const char *home_row(struct ctx *c, s32 i) { (void)c; return home_names[i]; }
static s32 home_mark(struct ctx *c, s32 i) { return i > 0 && c->s_kind == i; }

/* The four things the speaker does, and where it starts. Returns the one
 * chosen. The first row says what the Back button does here (held: off;
 * pressed: nothing, this is the top) and then has the date and the clock; the last line what
 * plays and the sleep timer's time left. */
static s32 home(struct ctx *c)
{
	struct menu m;
	struct sys_time st;
	char top[24], foot[40], moon[16], date[16], *e;
	s32 a, redraw = 1;
	u32 drawn = 0;
	zero(&m, sizeof m);
	/* "!": started again after a crash (the loader's ARG_OPEN) */
	m.n = 4;
	m.sel = c->home_sel;
	m.name = home_row;
	m.mark = home_mark;
	m.big = 1;
	flush(c);
	hint_touch(c);
	for (;;) {
		if (redraw || now() - drawn >= 5000) {
			const char *what = playing(c);
			m.foot = what ? (scopy(foot, what, sizeof foot - 1), foot) : 0;
			m.foot_r = sleep_str(c, moon);
			top[0] = date[0] = 0;
			now_clock(c, &st);
			e = date;
			if (clock_ok(&st)) {
				hhmm(top, &st);
				e = num(e, st.day, 1);
				*e++ = ' ';
				e = scat(e, months[st.month - 1]);
			}
			/* "!": started again after a crash (the loader's ARG_OPEN) */
			if (c->open)
				scat(e, " !");
			/* what the Back button does here, for a while; then the date */
			m.title = hint_on(c) ? HINT_OFF : date[0] ? date : 0;
			m.plain = 1;
			hint_said(c, hint_on(c));
			m.corner = top[0] && !hint_on(c) ? top : " ";  /* no room for both */
			WHERE("home");
			draw_menu(c, &m);
			drawn = now();
			redraw = 0;
		}
		a = menu_wait(c, &redraw);
		switch (a) {
		case A_UP:
			m.sel = (m.sel + 3) % 4;
			break;
		case A_DOWN:
			m.sel = (m.sel + 1) % 4;
			break;
		case A_OK:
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
	u32 bl;
	/* First thing on screen, before any allocation can fail. */
	fill(sb, 0, 0, W, H, C_BLACK);
	lcd_send(sb);
	bl = saved_brightness();
	if (bl < 10 || bl > 100)
		bl = 60;
	c = zalloc(sizeof(struct ctx));
	if (c) {
		struct lib *v = &c->libs[0], *m = &c->libs[1];
		c->lb = v;
		v->size = m->size = LIB_BYTES;
		v->blk = alloc(LIB_BYTES);
		if (!v->blk) {
			v->size = LIB_SMALL;
			v->blk = malloc(LIB_SMALL);
		}
		/* a block each for the videos and the music; failing that they share one */
		m->blk = v->size == LIB_BYTES ? alloc(LIB_BYTES) : 0;
		if (!m->blk) {
			m->blk = v->blk;
			m->size = v->size;
			c->one_lib = 1;
		}
	}
	if (!c || !c->libs[0].blk) {
		imd_wait();
		center(sb, 72, "Out of memory", C_GREY, 1);
		lcd_send(sb);
		for (;;)
			nap();
	}
	c->k.magic = MAGIC;
	c->open = (u32)(unsigned long)arg == ARG_OPEN;
	c->bright = bl;
	c->fb = sb;
	c->dma = 1;             /* the splash above may still be sending */
	c->a_end = 1;
	c->warn = -1;
	c->lvl = -1;
	c->saved = -1;
	c->ramp = VOL_MAX;
	c->src = 4;
	for (n = 0; n < 5; n++)
		c->src_vol[n] = -1;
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
	/* Home is where the speaker starts, and where Back ends. */
	sec = home(c);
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
