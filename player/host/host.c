/*
 * Offline test for player.c: runs the player on a Mac against a folder that
 * stands in for the microSD card, with simulated time, keys, screen and MP3
 * decoder. Usage: host <card-dir> <script>
 *
 * Script lines (times in ms of simulated time):
 *   key  <t> <type> <event> <value>   type 0 io, 1 ad, 6 knob; event 0 click, 1 long, 4 double
 *   shot <t> <file.ppm>               save the screen
 *   eject <t>                         take the card out
 *   end  <t>
 * Every screen push is logged as "push t=.. tag=.." where tag is the first
 * pixel (the test video writes the frame number there), "audio" is the
 * position heard and "gain" how loud it is (16384 = full scale).
 *
 * Sound is modelled as the stock firmware does it (findings/06, "Volume"):
 * the decoder asks its event callback for stream stages (event 10) before it
 * starts and announces the stream's end (event 8) when it is stopped. What is
 * heard is the gain of the volume stage in that stream, or full scale when
 * there is none, which the test refuses ("NO VOLUME STAGE").
 * app_audio_set_volume changes nothing that is heard.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int s32;

struct ctx *host_ctx;
u8 *host_sbuf, *host_sbuf2;
u32 host_bl;
void set_brightness(u32 p) { host_bl = p; printf("brightness %u\n", p); }
u8 saved_brightness(void) { return 0; }
void *divoom_malloc(u32 n, const char *func, u32 line) { (void)func; (void)line; return getenv("HOST_NO_DHEAP") ? 0 : malloc(n); }
u32 *host_idle;
static u32 idle_state[8];
static const char *card;
static int ejected;
static unsigned long long now_us;
static u8 screen[160 * 128 * 2];
static unsigned long long dma_end;
struct hdec { u32 type; void *evt; void *hdl; const void *ops; };
struct dvol;
struct fdec { struct hdec *dec; u32 flag; FILE *file; struct dvol *stage; int opened; };
static struct fdec *active;
static u32 heard(void);
int player_key(void *e);
void player_main(void *arg);

/* ---- time ---- */
u32 timer_get_ms(void) { return (u32)(now_us / 10000) * 10; }

static void audio_tick(void);
static void script_tick(void);

void os_time_dly(u32 ticks)
{
	while (ticks--) {
		now_us += 10000;
		audio_tick();
		script_tick();
	}
}

/* ---- files: 1 MB/s like the 1-bit 12 MHz card ---- */
static const char *map(const char *path)
{
	static char buf[512];
	const char *p = "storage/sd1/C/";
	if (ejected || strncmp(path, p, strlen(p)))
		return 0;
	snprintf(buf, sizeof buf, "%s/%s", card, path + strlen(p));
	return buf;
}

void *h_fopen(const char *path, const char *mode)
{
	const char *m = map(path);
	now_us += 3000;
	return m ? fopen(m, "rb") : 0;
}

int h_fread(void *f, void *buf, u32 len)
{
	size_t n = fread(buf, 1, len, f);
	now_us += n + 300;
	return (int)n;
}

/*
 * Stock f_seek (0x6159de0), as its code reads: 0 when done; 137 with the
 * position left alone when the target is past the end (0x6159e10); never
 * negative. A target behind the position rewinds and walks the cluster chain
 * from the first cluster (0x6159f90), which pause and its redraw use on the
 * speaker. A target ahead walks on from the current cluster (0x6159fa4 with
 * a position that is not 0): only a skip forward goes far that way.
 * HOST_FWD_SEEK_FAILS makes a walk of more than 1 MB from a position that is
 * not 0 fail the 137 way, to show what the player does if that path is the
 * one that fails on the speaker. Each megabyte walked costs time.
 */
int h_fseek(void *f, int off, int orig)
{
	long cur = ftell(f), size, to = off;
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	if (orig)
		to += cur;
	now_us += 200;
	if (to < 0 || to > size) {
		fseek(f, cur, SEEK_SET);
		printf("seek past the end: %ld of %ld\n", to, size);
		return 137;
	}
	if (to > cur && cur && to - cur > (1 << 20)) {
		printf("seek forward from %ld to %ld\n", cur, to);
		if (getenv("HOST_FWD_SEEK_FAILS")) {
			fseek(f, cur, SEEK_SET);
			return 137;
		}
	}
	now_us += (to < cur ? to : to - cur) / 1024;   /* about 1 ms a megabyte */
	fseek(f, to, SEEK_SET);
	return 0;
}
int h_fclose(void *f) { return fclose(f); }
void *zalloc(u32 n) { return calloc(1, n); }
void *h_malloc(u32 n) { return malloc(n); }
void h_free(void *p) { free(p); }

static u32 a_heard;      /* bytes into the sound of the block the decoder read last */

/* ---- screen ---- */
static int win_ok;
static u32 gpio;
void lcd_cmd(u8 c) { if (c == 0x2C) win_ok = 1; }
void lcd_data(u8 d) { (void)d; }
volatile u32 *gpio_out_reg(u32 g) { (void)g; return &gpio; }
void lcd_cs(u32 high) { (void)high; }
void lcd_dma_clear(void) {}
int lcd_dma_done(void) { now_us += 100; return now_us >= dma_end; }

void lcd_dma_send(void *buf, u32 len)
{
	if (len == 128) {           /* start-up mark: an 8x8 square */
		win_ok = 0;
		dma_end = now_us + 200;
		return;
	}
	if (!win_ok || len != sizeof screen || !(gpio & 0x40)) {
		printf("BAD PUSH\n");
		exit(1);
	}
	if (now_us < dma_end) {
		printf("PUSH WHILE BUSY\n");
		exit(1);
	}
	memcpy(screen, buf, len);
	dma_end = now_us + 14000;
	printf("push t=%llu tag=%u", now_us / 1000, (screen[0] << 8) | screen[1]);
	if (active) {
		u32 *h = active->dec->hdl;
		/* sound heard now = bytes read, less ~60 ms the decoder holds */
		(void)h;
		printf(" audio=%u", a_heard / 384 * 24 - 60);
		printf(" gain=%u", heard());
	}
	printf("\n");
}

static u32 area_px;
void wdt_clear(void) {}
int os_taskq_accept(int argc, u32 *argv) { (void)argc; (void)argv; return 0; }
void imd_wait(void) { if (now_us < dma_end) now_us = dma_end; }
void imd_area(u32 x0, u32 x1, u32 y0, u32 y1) { area_px = (x1 - x0 + 1) * (y1 - y0 + 1); }
void imd_draw(void *buf)
{
	if (now_us < dma_end) {
		printf("PUSH WHILE BUSY\n");
		exit(1);
	}
	if (area_px == 64) {        /* start-up mark */
		dma_end = now_us + 200;
		return;
	}
	if (area_px != sizeof screen / 2) {
		printf("BAD PUSH\n");
		exit(1);
	}
	win_ok = 1;
	gpio = 0x40;
	dma_end = 0;
	lcd_dma_send(buf, sizeof screen);
}

static void save(const char *name)
{
	FILE *f = fopen(name, "wb");
	int i;
	fprintf(f, "P6\n160 128\n255\n");
	for (i = 0; i < 160 * 128; i++) {
		u16 c = (screen[i * 2] << 8) | screen[i * 2 + 1];
		fputc(((c >> 11) & 31) * 255 / 31, f);
		fputc(((c >> 5) & 63) * 255 / 63, f);
		fputc((c & 31) * 255 / 31, f);
	}
	fclose(f);
}

/* ---- sound: a decoder that reads 16 KB/s through the player's file ops ---- */
static s32 volume = 9;      /* Divoom's saved music level: louder than the player may start */
void app_audio_set_volume(u8 st, s32 v, u8 fade)
{
	if (st != 1) {
		printf("BAD VOLUME STATE %d\n", st);
		exit(1);
	}
	printf("divoom volume %d\n", v);
	volume = v;
}
s32 app_audio_get_volume(u8 st) { return st == 1 ? volume : 16; }

/* Divoom's music curve, read from the stock image at 0x60c24f0 */
const u16 host_vol_table[17] = { 0, 82, 164, 327, 652, 1301, 2063, 3269, 5181, 8211,
	13014, 13534, 14074, 14619, 15185, 15773, 16384 };

/* The volume stage, as 0x13f634 / 0x13f6f8 / 0x13f84a / 0x142ecc treat it:
 * the stream entry is 24 bytes into the handle. */
struct dvol_cfg { u8 level, max, channels, fade; u16 fade_points, fade_step; const u16 *gains; u32 wide; };
struct dvol { u32 magic; u32 level; int linked; struct dvol_cfg cfg; char pad[64]; };
#define DVOL_MAGIC 0x64766f6c
static int dvols;

static struct dvol *dvol_check(void *p, const char *what)
{
	struct dvol *d = p;
	if (!d || d->magic != DVOL_MAGIC) {
		printf("BAD DVOL in %s\n", what);
		exit(1);
	}
	return d;
}

void *dvol_open(const void *cfg)
{
	struct dvol *d;
	if (getenv("HOST_NO_DVOL"))
		return 0;
	d = calloc(1, sizeof *d);
	d->magic = DVOL_MAGIC;
	d->cfg = *(const struct dvol_cfg *)cfg;
	if (d->cfg.max != 16 || d->cfg.channels != 2 || d->cfg.wide || d->cfg.gains != host_vol_table) {
		printf("BAD DVOL CONFIG\n");
		exit(1);
	}
	d->level = d->cfg.level < d->cfg.max ? d->cfg.level : d->cfg.max;
	dvols++;
	return d;
}

int dvol_set(void *p, u32 channels, u32 level)
{
	struct dvol *d = dvol_check(p, "dvol_set");
	if ((channels & 3) != 3) {
		printf("BAD DVOL CHANNELS\n");
		exit(1);
	}
	d->level = level < d->cfg.max ? level : d->cfg.max;
	printf("stage level %u gain %u\n", d->level, d->cfg.gains[d->level]);
	return 0;
}

void dvol_close(void *p)
{
	struct dvol *d;
	if (!p)
		return;
	d = dvol_check(p, "dvol_close");
	if (d->linked) {
		printf("DVOL FREED WHILE IN A STREAM\n");
		exit(1);
	}
	d->magic = 0;
	dvols--;
	free(d);
}

void stream_del_entry(void *entry)
{
	struct dvol *d = dvol_check((char *)entry - 24, "stream_del_entry");
	if (!d->linked) {
		printf("ENTRY NOT IN A STREAM\n");
		exit(1);
	}
	d->linked = 0;
}

static u32 heard(void)
{
	if (!active)
		return 0;
	return active->stage ? active->stage->cfg.gains[active->stage->level] : 16384;
}

struct ops { int (*read)(void *, void *, u32); int (*seek)(void *, int, int); int (*len)(void *); };
static unsigned long long a_start, a_bytes;

void *file_app_create(const char *name, u8 mix)
{
	struct fdec *fd;
	const char *m = map(name);
	if (!m)
		return 0;
	fd = calloc(1, sizeof *fd);
	fd->dec = calloc(1, sizeof *fd->dec);
	fd->file = fopen(m, "rb");
	fd->dec->hdl = fd->file;
	return fd;
}

int file_app_open(void *p)
{
	struct fdec *fd = p;
	void *entries[8] = { fd };      /* the decoder's own stage comes first */
	struct { void **entry; u16 n, max; } list = { entries, 1, 8 };
	int (*evt)(void *, int, int *) = (int (*)(void *, int, int *))fd->dec->evt;
	if (fd->dec->type != 1 || fd->flag != 1) {
		printf("BAD AUDIO SETUP\n");
		exit(1);
	}
	fd->opened = 1;
	if (getenv("HOST_START_FAILS")) {   /* as 0x61997ee: no stream, event 7 */
		printf("audio start fails t=%llu\n", now_us / 1000);
		evt(fd, 7, 0);
		fd->opened = 0;
		return 0;
	}
	evt(fd, 10, (int *)&list);
	if (list.n == 2) {
		fd->stage = dvol_check((char *)entries[1] - 24, "stream");
		fd->stage->linked = 1;
	}
	if (list.n != 2 || !fd->stage) {
		printf("NO VOLUME STAGE\n");
		exit(1);
	}
	evt(fd, 5, 0);
	active = fd;
	a_start = now_us;
	a_bytes = 0; a_heard = 0;
	printf("audio open t=%llu gain=%u\n", now_us / 1000, heard());
	evt(fd, 6, 0);
	return 1;
}

void file_app_stop(void *p)
{
	struct fdec *fd = p;
	int (*evt)(void *, int, int *) = (int (*)(void *, int, int *))fd->dec->evt;
	if (active == fd)
		active = 0;
	if (fd->opened) {
		int before = dvols;
		evt(fd, 8, 0);              /* then the stream is closed */
		if (fd->stage && dvols != before - 1) {
			printf("STAGE LEFT IN A CLOSED STREAM\n");
			exit(1);
		}
		evt(fd, 11, 0);
	}
	fclose(fd->file);
	free(fd->dec);
	free(fd);
	printf("audio stop t=%llu stages=%d\n", now_us / 1000, dvols);
}

int file_app_evt(void *priv, int ev, int *param) { return 0; }

static void audio_tick(void)
{
	u8 buf[160];
	struct ops *o;
	void *h;
	int (*evt)(void *, int, int *);
	if (!active || now_us - a_start < 60000)
		return;
	o = (struct ops *)active->dec->ops;
	h = active->dec->hdl;
	evt = (int (*)(void *, int, int *))active->dec->evt;
	/* 16 000 bytes a second, however long the player kept the "CPU" */
	while (a_bytes < (now_us - a_start - 60000) * 16 / 1000) {
		int n;
		/* The MP3 decoder keeps its own offset, from 0, and asks for
		 * each block by address (mp3_input_data, 0x60e90b8); the file
		 * decoder's ops (table at 0x6199c5c) seek there, then read. */
		o->seek(h, (int)a_bytes, 0);
		n = o->read(h, buf, sizeof buf);
		if (n > 0) {
			FILE *f = *(FILE **)h;
			long at = ftell(f);
			u32 off = 0;
			fseek(f, 24, SEEK_SET);
			if (fread(&off, 4, 1, f) != 1)
				off = 0;
			fseek(f, at, SEEK_SET);
			a_heard = (u32)(at - off);
		}
		if (n <= 0) {
			struct fdec *fd = active;
			active = 0;
			evt(fd, 9, 0);
			return;
		}
		a_bytes += n;
	}
}

/* ---- the rest of the stock firmware ---- */
void backlight_on(void) {}
void power_on_pic_over(void) { printf("pic_over\n"); }
void divoom_power_off(void) { printf("power off t=%llu\n", now_us / 1000); exit(0); }
void soft_poweroff(u32 a) { exit(0); }
void hci_connectable_control(u8 en) {}
void hci_discoverable_control(u8 en) {}
static int bt_calls;
void ble_adv_enable(u8 en) { if (!bt_calls++) printf("bluetooth off t=%llu\n", now_us / 1000); }

/* ---- script ---- */
struct step { u32 t; char kind[8]; int a, b, c; char file[256]; };
static struct step steps[256];
static int nsteps, next_step;

static void script_tick(void)
{
	u32 t = timer_get_ms();
	while (next_step < nsteps && steps[next_step].t <= t) {
		struct step *s = &steps[next_step++];
		if (!strcmp(s->kind, "key")) {
			u8 e[8] = { 0, (u8)s->a, (u8)s->b, 0, (u8)s->c, 0, 0, 0 };
			printf("key t=%u %d %d %d -> %s\n", t, s->a, s->b, s->c,
			       player_key(e) ? "divoom" : "player");
		} else if (!strcmp(s->kind, "shot")) {
			save(s->file);
			printf("shot %s\n", s->file);
		} else if (!strcmp(s->kind, "eject")) {
			ejected = 1;
			printf("eject\n");
		} else if (!strcmp(s->kind, "end")) {
			printf("end t=%u idle=%u stages=%d\n", t, idle_state[3], dvols);
			exit(0);
		}
	}
	idle_state[3]++;
}

int main(int argc, char **argv)
{
	FILE *f;
	char line[512];
	if (argc < 3) {
		fprintf(stderr, "usage: host <card-dir> <script>\n");
		return 2;
	}
	card = argv[1];
	f = fopen(argv[2], "r");
	while (f && fgets(line, sizeof line, f)) {
		struct step *s = &steps[nsteps];
		if (line[0] == '#' || sscanf(line, "%7s %u", s->kind, &s->t) < 2)
			continue;
		if (!strcmp(s->kind, "key"))
			sscanf(line, "%*s %*u %d %d %d", &s->a, &s->b, &s->c);
		else if (!strcmp(s->kind, "shot"))
			sscanf(line, "%*s %*u %255s", s->file);
		nsteps++;
	}
	host_idle = idle_state;
	host_sbuf = calloc(1, 41088);
	host_sbuf2 = calloc(1, 41088);
	player_main(0);
	return 0;
}
