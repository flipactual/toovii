/*
 * Offline test for loader.c and player.c: runs them on a Mac against a
 * folder that stands in for the microSD card, with simulated time, keys,
 * screen, folder scan and MP3 decoder. Usage: host <card-dir> <script>
 *
 * The loader runs first, as on the speaker: it reads TOOVII.BIN from the
 * card folder (the real file, as build.sh makes it), checks its header,
 * length and sum, and only then starts the player. The player it starts is
 * the one compiled into this program, since a Mac cannot run pi32v2 code.
 *
 * Script lines (times in ms of simulated time):
 *   key  <t> <type> <event> <value>   type 0 io, 1 ad, 6 knob; event 0 click, 1 long, 4 double
 *   shot <t> <file.ppm>               save the screen
 *   eject <t>                         take the card out
 *   insert <t> [card-dir]             put it, or another card, in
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
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int s32;

struct keyq *host_ctx;
u8 *host_sbuf, *host_code, *host_scratch;
u32 host_bl;
void set_brightness(u32 p) { host_bl = p; printf("brightness %u\n", p); }
u8 saved_brightness(void) { return 0; }
static int dheap_n;
/* What the player holds: blocks of memory and open files (its own; what the
 * stock code opens for itself is not counted). Printed when a script ends
 * and at power-off; checks.py compares scripts that do a thing once and many
 * times. */
static int n_alloc, n_files, most_alloc, most_files;
static void *counted(void *p) { if (p && ++n_alloc > most_alloc) most_alloc = n_alloc; return p; }
static void *opened(void *f) { if (f && ++n_files > most_files) most_files = n_files; return f; }
/* HOST_NO_DHEAP: Divoom's heap gives nothing. HOST_ONE_DHEAP: one block only. */
void *divoom_malloc(u32 n, const char *func, u32 line)
{
	(void)func; (void)line;
	if (getenv("HOST_NO_DHEAP") || (getenv("HOST_ONE_DHEAP") && dheap_n))
		return 0;
	dheap_n++;
	return counted(malloc(n));
}
/* the loader's two questions */
s32 host_crashed(void) { return getenv("HOST_RESET") != 0; }
void host_lim_open(void) { printf("limit open\n"); }
u32 *host_idle;
static u32 idle_state[8];
static const char *card;
static int ejected;
static unsigned long long now_us;
static unsigned long long wdt_fed, wdt_gap, seek_max;
static void wdt_stock(void);
static u8 screen[160 * 128 * 2];
static unsigned long long dma_end;
/*
 * The stock decoder block (struct audio_dec_app_hdl), as the disassembly has
 * it: the decoder object at +20 (its total time at +28), the mixer channel
 * at +188, the state word at +420 (0x100: paused by the app), the coding at
 * +432, the event callback at +452, the file handle and ops at +496 and
 * +500. Pointers in it are 32 bits, as on the speaker: numbers from h_put.
 */
#define D_SIZE 512
#define D_DECODER 20
#define D_TOTAL 48
#define D_MIX 188
#define D_STATE 420
#define D_TYPE 432
#define D_EVT 452
#define D_HDL 496
#define D_OPS 500
static void *hptr[4096];
static u32 nhptr;
u32 h_put(void *p)
{
	u32 i;
	if (!p)
		return 0;
	for (i = 0; i < nhptr; i++)
		if (hptr[i] == p)
			return i + 1;
	if (nhptr == 4096) {
		printf("TOO MANY POINTERS\n");
		exit(1);
	}
	hptr[nhptr++] = p;
	return nhptr;
}
void *h_get(u32 h) { return h ? hptr[h - 1] : 0; }
static u32 d32(u8 *d, int off) { u32 v; memcpy(&v, d + off, 4); return v; }
static void *dptr(u8 *d, int off) { return h_get(d32(d, off)); }

struct dvol;
struct fdec { u32 dec; u32 pad; u32 flag; u32 pad2; FILE *file; struct dvol *stage; int opened;
	int paused, mix_paused, ended; u32 rate, data; long long peak, sumsq, nsamp; };
#define FDEC(fd) ((u8 *)h_get((fd)->dec))
static struct fdec *active;
static u32 heard(void);
static int in_audio;
static u32 video_level;         /* the level a video's sound was last heard at */
static int is_video;            /* the decoder that runs is a video's */
/*
 * Two more rules about loudness.
 * LOUD REOPEN: a stream that opens after 300 ms or more of silence opens at
 * level 0 and comes up in steps, a video's too (after a pause, or when its
 * sound had ended).
 * LOUD CAP: videos, music, radio and sleep sounds each have a highest level
 * they may be heard at: 4 the first time that kind is heard since power-on,
 * then one more for every click up of the knob while that kind is the one
 * that plays, or was the last to. (Clicks down are not taken off: the rule
 * is an upper bound.)
 */
static unsigned long long last_heard_us;
static int allowed[4] = { -1, -1, -1, -1 }, cur_kind = -1;
static const char *const kind_names[] = { "video", "music", "radio", "sleep sound" };
static void kind_is(int k)
{
	if (allowed[k] < 0)
		allowed[k] = 4;
	cur_kind = k;
}
static void cap_check(int level, const char *what)
{
	if (cur_kind >= 0 && level > allowed[cur_kind]) {
		printf("LOUD CAP: %s at level %d, may be %d (%s)\n", kind_names[cur_kind], level, allowed[cur_kind], what);
		exit(1);
	}
}
int player_key(void *e);
void loader_main(void *arg);
void player_main(void *arg);

/* ---- time ---- */
u32 timer_get_ms(void) { return (u32)(now_us / 10000) * 10; }

static void audio_tick(void);
/* The decoder runs in a task of its own, above the player's: whenever the
 * player is inside the file system (which takes time), the decoder may read
 * its next block through the player's ops. */
static void decoder_runs(void) { audio_tick(); }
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
	const char *p = "storage/sd1/C/", *q = "storage/sd0/D/";
	/* the speaker's own storage: the folder HOST_SD0 names, card or no card */
	if (!strncmp(path, q, strlen(q)) && getenv("HOST_SD0")) {
		snprintf(buf, sizeof buf, "%s/%s", getenv("HOST_SD0"), path + strlen(q));
		return buf;
	}
	if (ejected || strncmp(path, p, strlen(p)))
		return 0;
	snprintf(buf, sizeof buf, "%s/%s", card, path + strlen(p));
	return buf;
}

int bin_opens;
void *h_fopen(const char *path, const char *mode)
{
	const char *m = map(path);
	if (!strcmp(path, "storage/sd1/C/TOOVII.BIN"))
		bin_opens++;
	now_us += 3000;
	if (strcmp(mode, "r") && strcmp(mode, "w+")) {
		printf("BAD OPEN MODE\n");
		exit(1);
	}
	if (m && !strcmp(mode, "w+")) {
		if (strncmp(path, "storage/sd1/C/", 14) || strchr(path + 14, '/') || getenv("HOST_READ_ONLY"))
			return 0;
		printf("write %s\n", path);
	}
	/* HOST_W_KEEPS: "w+" on a file that is there leaves what is in it (it
	 * is not proven that the stock one empties it) */
	if (m && mode[0] == 'w' && getenv("HOST_W_KEEPS")) {
		FILE *f = fopen(m, "r+b");
		if (f)
			return opened(f);
	}
	return m ? opened(fopen(m, mode[0] == 'w' ? "w+b" : "rb")) : 0;
}

int h_fwrite(void *f, const void *buf, u32 len)
{
	now_us += len + 3000;
	return ejected ? 0 : (int)fwrite(buf, 1, len, f);
}

int h_flen(void *f)
{
	long cur = ftell(f), size;
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, cur, SEEK_SET);
	return (int)size;
}

/*
 * ---- the stock folder scan ----
 * As the stock FAT code does it (findings/06, "Folder scan"):
 *  - fscan lists the files of the wanted type under a folder, each folder's
 *    files before its sub-folders, in the order the entries are on the card
 *    (here: by a hash of the name, so nothing can lean on alphabetical
 *    order). The count is the u16 at +68.
 *  - a name has a long entry unless it is a capital 8.3 name (as macOS
 *    writes cards).
 *  - fget_name (0x615a258) gives "\\U" and UTF-16 for a long name and
 *    NAME.EXT for a short one, and treats a long name of under 7 characters
 *    as a short one, which ruins it; asked for 15 bytes or fewer it gives
 *    the short name.
 *  - fget_path (0x615a352) gives the folders from the scan's folder down to
 *    the file the scan is at: "/", then each folder and a "/"; a long name
 *    as "\\U", UTF-16 and a 16-bit "/". The buffer is 2048 bytes, all
 *    of which it clears.
 * A file selected from a scan is an ordinary open file.
 */
struct hent { char dir[512]; char name[256]; };
struct hscan {
	u8 pad[68];
	u16 count;              /* +68, as the stock struct vfscan */
	u8 pad2[34];
	u32 magic;
	struct hent *e;
	int cur, cap;
	char root[512];
};
#define HSCAN_MAGIC 0x6673636e
static struct { FILE *f; struct hscan *fs; int n; } hopen[16];
static int scans;

static unsigned hash(const char *s)
{
	unsigned h = 2166136261u;
	while (*s)
		h = (h ^ (u8)*s++) * 16777619u;
	return h;
}

static int by_hash(const void *a, const void *b)
{
	unsigned x = hash(*(char *const *)a), y = hash(*(char *const *)b);
	return x < y ? -1 : x > y;
}

static const char *scan_types;      /* "TVV" or "MP1MP2MP3...": three letters a type */
static int wanted(const char *name)
{
	/* by the short name's extension: the first three letters after the last dot */
	const char *dot = strrchr(name, '.');
	size_t i;
	if (!dot || dot == name || strlen(dot + 1) < 3)
		return 0;
	for (i = 0; i + 3 <= strlen(scan_types); i += 3)
		if (!strncasecmp(dot + 1, scan_types + i, 3))
			return 1;
	return 0;
}

static void scan_dir(struct hscan *fs, const char *rel, u32 depth)
{
	char path[1024], *names[2048];
	struct dirent *de;
	struct stat st;
	int n = 0, i, pass;
	DIR *d;
	snprintf(path, sizeof path, "%s/%s", fs->root, rel);
	d = opendir(path);
	if (!d)
		return;
	while ((de = readdir(d)) && n < 2048)
		if (strcmp(de->d_name, ".") && strcmp(de->d_name, ".."))
			names[n++] = strdup(de->d_name);
	closedir(d);
	qsort(names, n, sizeof *names, by_hash);
	for (pass = 0; pass < 2; pass++)
		for (i = 0; i < n; i++) {
			size_t len = strlen(names[i]);
			snprintf(path, sizeof path, "%s/%s/%s", fs->root, rel, names[i]);
			if (stat(path, &st))
				continue;
			if (!pass && S_ISREG(st.st_mode) && len > 4 && wanted(names[i])) {
				if (fs->count == fs->cap)
					fs->e = realloc(fs->e, (fs->cap += 64) * sizeof *fs->e);
				snprintf(fs->e[fs->count].dir, 512, "%s", rel);
				snprintf(fs->e[fs->count].name, 256, "%s", names[i]);
				fs->count++;
			}
			if (pass && S_ISDIR(st.st_mode) && depth > 1) {
				char sub[1024];
				snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", names[i]);
				scan_dir(fs, sub, depth - 1);
			}
		}
	for (i = 0; i < n; i++)
		free(names[i]);
}

void *fscan(const char *path, const char *args, u32 depth)
{
	const char *m = map(path);
	struct hscan *fs;
	struct stat st;
	wdt_stock();                /* the time before the scan is checked like any other */
	now_us += 5000;
	if (!strcmp(args, "-tTVV -sn -r"))
		scan_types = "TVV";
	else if (!strcmp(args, "-tMP1MP2MP3WMAWAVDTSFLAAPEM4AAACMP4AMR -sn -r"))
		scan_types = "MP1MP2MP3WMAWAVDTSFLAAPEM4AAACMP4AMR";
	else
		scan_types = 0;
	if (!scan_types || depth != 9) {
		printf("BAD SCAN ARGUMENTS\n");
		exit(1);
	}
	if (!m || stat(m, &st) || !S_ISDIR(st.st_mode))
		return 0;
	if (scans && getenv("HOST_ONE_SCAN")) {
		printf("scan refused: one is open\n");
		return 0;
	}
	fs = calloc(1, sizeof *fs);
	fs->magic = HSCAN_MAGIC;
	snprintf(fs->root, sizeof fs->root, "%s", m);
	scan_dir(fs, "", depth);
	wdt_stock();                /* as each entry is read, so before this time is counted */
	now_us += fs->count * 1000ull;
	wdt_fed = now_us;
	scans++;
	printf("scan t=%llu files=%u\n", now_us / 1000, fs->count);
	return fs;
}

static struct hscan *scan_check(void *p, const char *what)
{
	struct hscan *fs = p;
	if (!fs || fs->magic != HSCAN_MAGIC) {
		printf("BAD SCAN in %s\n", what);
		exit(1);
	}
	return fs;
}

void fscan_release(void *p)
{
	struct hscan *fs = scan_check(p, "fscan_release");
	int i;
	for (i = 0; i < 16; i++)
		if (hopen[i].f && hopen[i].fs == fs) {
			printf("SCAN RELEASED WITH A FILE OPEN\n");
			exit(1);
		}
	fs->magic = 0;
	free(fs->e);
	free(fs);
	scans--;
}

static void scan_busy(void *fs);
void *fselect(void *p, int mode, int arg)
{
	struct hscan *fs = scan_check(p, "fselect");
	char path[1100];
	FILE *f;
	int i;
	if (mode != 5) {
		printf("BAD SELECT MODE\n");
		exit(1);
	}
	wdt_stock();                /* fed as each entry is read: the time before it is checked, */
	now_us += 2000;
	wdt_fed = now_us;           /* and the time in it is not counted */
	scan_busy(fs);
	decoder_runs();
	if (ejected || arg < 1 || arg > fs->count)
		return 0;
	snprintf(path, sizeof path, "%s/%s/%s", fs->root, fs->e[arg - 1].dir, fs->e[arg - 1].name);
	f = fopen(path, "rb");
	if (!f)
		return 0;
	for (i = 0; i < 16 && hopen[i].f; i++)
		;
	if (i == 16) {
		printf("TOO MANY FILES OPEN\n");
		exit(1);
	}
	hopen[i].f = f;
	hopen[i].fs = fs;
	hopen[i].n = arg;
	fs->cur = arg;
	return opened(f);
}

/* UTF-8 to UTF-16LE; returns bytes */
static int utf16(const char *s, u8 *out)
{
	int n = 0;
	while (*s) {
		u32 c = (u8)*s++;
		if (c >= 0xF0) {
			c = (c & 7) << 18 | (s[0] & 63) << 12 | (s[1] & 63) << 6 | (s[2] & 63);
			s += 3;
		} else if (c >= 0xE0) {
			c = (c & 15) << 12 | (s[0] & 63) << 6 | (s[1] & 63);
			s += 2;
		} else if (c >= 0xC0) {
			c = (c & 31) << 6 | (s[0] & 63);
			s += 1;
		}
		if (c >= 0x10000) {
			c -= 0x10000;
			out[n++] = (u8)(c >> 10);
			out[n++] = 0xD8 | (u8)(c >> 18);
			c = 0xDC00 | (c & 0x3FF);
		}
		out[n++] = (u8)c;
		out[n++] = (u8)(c >> 8);
	}
	return n;
}

/* The 11-byte short name a Mac gives; returns 1 when there is no long name. */
static int short_name(const char *name, char *raw)
{
	const char *dot = strrchr(name, '.'), *p;
	int nb = 0, ne = 0, lossy = 0, exact = 1;
	char base[16], ext[8];
	if (dot == name)
		dot = 0;
	for (p = name; *p && p != dot; p++) {
		u8 ch = (u8)*p;
		if (ch == ' ' || ch == '.') { lossy = 1; continue; }
		if (ch >= 128 || strchr("+,;=[]", ch)) { ch = '_'; lossy = 1; }
		if (islower(ch)) exact = 0;
		if (nb < 8) base[nb++] = (char)toupper(ch); else lossy = 1;
	}
	for (p = dot ? dot + 1 : ""; *p; p++) {
		u8 ch = (u8)*p;
		if (ch >= 128 || ch == ' ') { ch = '_'; lossy = 1; }
		if (islower(ch)) exact = 0;
		if (ne < 3) ext[ne++] = (char)toupper(ch); else lossy = 1;
	}
	if (lossy) {
		if (nb > 6) nb = 6;
		base[nb++] = '~';
		base[nb++] = '1';
	}
	memset(raw, ' ', 11);
	memcpy(raw, base, nb);
	memcpy(raw + 8, ext, ne);
	raw[11] = 0;
	return exact && !lossy;
}

/* 0x615a2c4: an 11-byte short name in buf becomes NAME.EXT */
static int short_format(u8 *b)
{
	int i, r0, r1;
	for (i = 0; i <= 7 && b[i] != ' '; i++)
		;
	if (i == 8) {
		b[11] = b[10]; b[10] = b[9]; b[9] = b[8]; b[8] = '.';
		r1 = 12;
	} else {
		b[i] = '.';
		b[i + 1] = b[8]; b[i + 2] = b[9]; b[i + 3] = b[10];
		r1 = i + 4;
	}
	for (r0 = r1 - 3; r0 < r1; r0++)
		if (b[r0] == ' ') {
			r1 = r0;
			break;
		}
	r0 = r1 - 1;
	if (b[r0] != '.')
		r0 = r1;
	b[r0] = 0;
	return r0;
}

int fget_name(void *f, u8 *buf, int len)
{
	char raw[12];
	u8 w[1024];
	int i, n, ret, nolfn;
	for (i = 0; i < 16 && hopen[i].f != f; i++)
		;
	if (i == 16) {
		printf("NAME OF A FILE THAT IS NOT FROM A SCAN\n");
		exit(1);
	}
	now_us += 1500;
	nolfn = short_name(hopen[i].fs->e[hopen[i].n - 1].name, raw);
	if (len <= 15) {
		memcpy(buf, raw, len < 12 ? len : 12);
		ret = short_format(buf);
	} else if (nolfn) {
		memcpy(buf, raw, 11);
		ret = short_format(buf);
	} else {
		n = utf16(hopen[i].fs->e[hopen[i].n - 1].name, w);
		if (n + 2 >= len) {
			printf("fget_name: buf is not enough\n");
			ret = short_format(buf);
		} else {
			buf[0] = '\\';
			buf[1] = 'U';
			memcpy(buf + 2, w, n);
			ret = n + 2;
			if (ret < 16)
				ret = short_format(buf);    /* the stock code's mistake */
			else
				buf[ret] = buf[ret + 1] = 0;
		}
	}
	if (ret)
		buf[ret < len - 1 ? ret : len - 1] = 0;
	return ret;
}

int fget_path(void *f, void *p, u8 *buf)
{
	struct hscan *fs = scan_check(p, "fget_path");
	char dir[512], *part, *save, raw[12];
	int i, n = 0;
	for (i = 0; i < 16 && hopen[i].f != f; i++)
		;
	if (i == 16 || hopen[i].fs != fs || hopen[i].n != fs->cur) {
		/* the stock code answers for the file the scan is at, whatever f is */
		printf("PATH OF A FILE THE SCAN IS NOT AT\n");
		exit(1);
	}
	now_us += 3000;
	memset(buf, 0, 2048);
	buf[n++] = '/';
	snprintf(dir, sizeof dir, "%s", fs->e[fs->cur - 1].dir);
	for (part = strtok_r(dir, "/", &save); part; part = strtok_r(0, "/", &save)) {
		if (short_name(part, raw)) {
			for (i = 0; i < 11 && raw[i] != ' '; i++)
				buf[n++] = (u8)raw[i];
			buf[n++] = '/';
		} else {
			buf[n++] = '\\';
			buf[n++] = 'U';
			n += utf16(part, buf + n);
			buf[n++] = '/';
			buf[n++] = 0;
		}
	}
	buf[n < 2047 ? n : 2047] = 0;
	return n;
}


int h_fread(void *f, void *buf, u32 len)
{
	size_t n;
	long at;
	decoder_runs();
	at = ftell(f);
	n = ejected ? 0 : fread(buf, 1, len, f);            /* a card that is out reads nothing */
	now_us += n + 300;
	(void)at;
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
	long cur, size, to = off;
	decoder_runs();
	cur = ftell(f);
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
	{
		/* The FAT's chain is walked a cluster at a time, from where the
		 * file is for a seek forward and from its start for one back:
		 * 128 clusters to a 512-byte sector of a FAT32 table, each sector
		 * taken as one read of 2.5 ms. HOST_CLUSTER is the card's
		 * cluster size in bytes (16 KB when not given: 2 MiB a sector). */
		const char *e = getenv("HOST_CLUSTER");
		unsigned long long cl = e ? strtoull(e, 0, 0) : 16384, walked = to < cur ? to : to - cur;
		unsigned long long cost = (walked / cl + 127) / 128 * 2500;
		if (to < cur && cost >= 500000)     /* going back is a walk from the file's start */
			printf("seek back from %ld to %ld: %llu ms\n", cur, to, cost / 1000);
		if (cost > seek_max)
			seek_max = cost;
		now_us += cost;
	}
	fseek(f, to, SEEK_SET);
	return 0;
}
int h_fclose(void *f)
{
	int i;
	for (i = 0; i < 16; i++)
		if (hopen[i].f == f)
			hopen[i].f = 0;
	n_files--;
	return fclose(f);
}
void *zalloc(u32 n) { return counted(calloc(1, n)); }
void *h_malloc(u32 n) { return counted(malloc(n)); }
void h_free(void *p) { if (p) n_alloc--; free(p); }

static u32 a_heard;      /* bytes into the sound of the block the decoder read last */

/* ---- screen ---- */
static void pushed(void *buf)
{
	if (now_us < dma_end) {
		printf("PUSH WHILE BUSY\n");
		exit(1);
	}
	memcpy(screen, buf, sizeof screen);
	dma_end = now_us + 14000;       /* 40960 bytes at 24 MHz */
	printf("push t=%llu tag=%u", now_us / 1000, (screen[0] << 8) | screen[1]);
	if (active) {
		/* sound heard now = bytes read, less ~60 ms the decoder holds */
		printf(" audio=%u", a_heard / 384 * 24 - 60);
		printf(" gain=%u", heard());
	}
	printf("\n");
}

static u32 area_px;
/* The watchdog: the longest the player or the loader went without feeding
 * it, in this program's time (which counts what the card costs here, not
 * what the processor does). The stock scan and file selection feed it
 * themselves, once for every directory entry they read (0x615af36); the
 * stock seek does not, and what this program charges for a seek (h_fseek:
 * 2.5 ms for each sector of the FAT walked) is the longest gap there is:
 * 2.6 s to the end of a 2 GiB file on a card with 16 KB clusters, four times
 * that with 4 KB ones. The chip's own limit is 16.4 s (0x6021022, table
 * 0x60b6198); 4 s is taken as too long. */
static void wdt_stock(void)
{
	if (now_us - wdt_fed > wdt_gap)
		wdt_gap = now_us - wdt_fed;
	if (now_us - wdt_fed > 4000000) {
		printf("WATCHDOG NOT FED for %llu ms (BAD)\n", (now_us - wdt_fed) / 1000);
		exit(1);
	}
	wdt_fed = now_us;
}
void wdt_clear(void) { wdt_stock(); }
/* The decoder tells the task that started it of the end through that task's
 * queue; the stock os_taskq_accept runs such a message itself. */
static struct fdec *end_pending;
int os_taskq_accept(int argc, u32 *argv)
{
	(void)argc; (void)argv;
	if (end_pending) {
		struct fdec *fd = end_pending;
		end_pending = 0;
		printf("audio end t=%llu\n", now_us / 1000);
		((int (*)(void *, int, int *))dptr(FDEC(fd), D_EVT))(fd, 9, 0);
	}
	return 0;
}
void imd_wait(void) { if (now_us < dma_end) now_us = dma_end; }
void imd_area(u32 x0, u32 x1, u32 y0, u32 y1) { area_px = (x1 - x0 + 1) * (y1 - y0 + 1); }
void imd_draw(void *buf)
{
	if (area_px != sizeof screen / 2 || buf != host_sbuf) {
		printf("BAD PUSH\n");     /* the screen buffer is the only one the panel is sent */
		exit(1);
	}
	pushed(buf);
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
static int fm_linein, fm_level, fm_heard_level;
static void fm_audible(void);
static s32 volume = 9;      /* Divoom's saved music level: louder than the player may start */
static void fm_set_level(int v, const char *who);
void app_audio_set_volume(u8 st, s32 v, u8 fade)
{
	if (st != 1) {
		printf("BAD VOLUME STATE %d\n", st);
		exit(1);
	}
	printf("divoom volume %d\n", v);
	volume = v;
	/* it also sets every stage called "music..." (0x602232a) */
	if (fm_linein)
		fm_set_level(v, "app_audio_set_volume");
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

/* What is heard never goes up by more than a level at a time: a sound that
 * starts, or comes back from mute or pause, is brought up in steps. */
int dvol_set(void *p, u32 channels, u32 level)
{
	struct dvol *d = dvol_check(p, "dvol_set");
	if ((channels & 3) != 3) {
		printf("BAD DVOL CHANNELS\n");
		exit(1);
	}
	if (level > d->cfg.max)
		level = d->cfg.max;
	if (active && active->stage == d && !active->paused && level > d->level + 1) {
		printf("LOUD STEP: %u to %u\n", d->level, level);
		exit(1);
	}
	d->level = level;
	if (active && active->stage == d && !active->paused)
		cap_check((int)level, "stage");
	if (active && active->stage == d && is_video)
		video_level = level;
	printf("stage level %u gain %u t=%llu\n", d->level, d->cfg.gains[d->level], now_us / 1000);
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
/* the start of the player's struct ahdl: base is not 0 only for a video's sound */
struct ahead { FILE *f; u32 base, size, pos, fpos; };
static unsigned long long a_start, a_played, a_paused_us, a_last_tick;
static long long a_shift;       /* bytes skipped forward, or back when negative */
static FILE *wav_dump, *mp3_dump;
static void end_stats(struct fdec *fd);

/*
 * The stock decoder for a file (audio_dec_file_app). It opens the file it is
 * named, so that file must exist; everything it reads then comes through the
 * ops the player set. The type is the coding the player says the data is:
 * one bit of the stock decoder list, or M4A with ALAC.
 *  - MP3 and the rest: 16 000 bytes a second; the length is the file's.
 *    Data that starts "BAD!" is something the decoder cannot make sense of:
 *    the start fails (event 7), as audio_dec_app_start does at 0x61997ee.
 *    HOST_MP3_DUMP names a file that gets every byte the decoder is given
 *    (HOST_VIDEO_DUMP: the same for a video's sound).
 *  - WAV: the 44-byte header is read and checked first; the rate is its
 *    byte rate, and every sample is measured (peak and RMS are logged when
 *    the stream stops; HOST_WAV_DUMP names a file that gets every byte).
 * The end of the data is told to the player's task through its queue
 * (os_taskq_accept), not from the decoder's own.
 * Every sound must start with its stage at level 0.
 */
static int s_read(void *f, void *buf, u32 len) { return (int)fread(buf, 1, len, f); }
static int s_seek(void *f, int off, int orig) { return fseek(f, off, orig); }
static int s_len(void *f) { return h_flen(f); }
static const struct ops stock_ops = { s_read, s_seek, s_len };

/* The decoder reads, in its own task, through a file the player opened from
 * a folder scan: the player's task leaves that scan alone meanwhile. */
static void scan_busy(void *fs)
{
	struct ops *o;
	FILE *df;
	int i;
	if (!active || in_audio)
		return;
	o = (struct ops *)dptr(FDEC(active), D_OPS);
	if (o == &stock_ops)
		return;
	df = ((struct ahead *)dptr(FDEC(active), D_HDL))->f;
	for (i = 0; i < 16; i++)
		if (df && hopen[i].f == df && hopen[i].fs == fs) {
			printf("SCAN BUSY: used while the decoder reads through it\n");
			exit(1);
		}
}

void *file_app_create(const char *name, u8 mix)
{
	struct fdec *fd;
	u8 *d;
	const char *m = map(name);
	FILE *f = m ? fopen(m, "rb") : 0;
	printf("decoder file %s%s\n", name, f ? "" : " MISSING");
	if (!f)
		return 0;
	fd = calloc(1, sizeof *fd);
	d = calloc(1, D_SIZE);
	fd->dec = h_put(d);
	fd->file = f;
	/* the stock ops read the file itself, until others are set */
	*(u32 *)(d + D_HDL) = h_put(fd->file);
	*(u32 *)(d + D_OPS) = h_put((void *)&stock_ops);
	return fd;
}

static u32 le32(const u8 *b) { return b[0] | b[1] << 8 | b[2] << 16 | (u32)b[3] << 24; }

int file_app_open(void *p)
{
	struct fdec *fd = p;
	u8 *d = FDEC(fd);
	void *entries[8] = { fd };      /* the decoder's own stage comes first */
	struct { void **entry; u16 n, max; } list = { entries, 1, 8 };
	int (*evt)(void *, int, int *) = (int (*)(void *, int, int *))dptr(d, D_EVT);
	struct ops *o = (struct ops *)dptr(d, D_OPS);
	void *h = dptr(d, D_HDL);
	u32 t = d32(d, D_TYPE);
	u8 head[44];
	int n, bad = 0, video;
	if ((t != 1 && t != 2 && t != 4 && t != 0x200 && t != 0x800 && t != 0x1000 && t != 0x402000 &&
	     t != 0x4000 && t != 0x8000) || fd->flag != 1 || !evt) {
		printf("BAD AUDIO SETUP\n");
		exit(1);
	}
	if (active || fm_linein) {
		printf("TWO DECODERS AT ONCE\n");
		exit(1);
	}
	video = o != &stock_ops && ((struct ahead *)h)->base;
	fd->opened = 1;
	memset(head, 0, sizeof head);
	o->seek(h, 0, 0);
	n = o->read(h, head, sizeof head);
	o->seek(h, 0, 0);
	fd->rate = 16000;
	fd->data = (u32)o->len(h);
	if (n >= 4 && !memcmp(head, "BAD!", 4))
		bad = 1;
	if (t == 4) {
		if (n != 44 || memcmp(head, "RIFF", 4) || memcmp(head + 8, "WAVEfmt ", 8) || le32(head + 16) != 16 ||
		    le32(head + 20) != 0x00020001 || le32(head + 32) != 0x00100004 || memcmp(head + 36, "data", 4) ||
		    le32(head + 28) != le32(head + 24) * 4 || le32(head + 4) != le32(head + 40) + 36 ||
		    le32(head + 40) + 44 != fd->data || (int)fd->data < 0) {
			printf("BAD WAV HEADER\n");
			exit(1);
		}
		fd->rate = le32(head + 28);
		printf("wav rate=%u seconds=%u\n", le32(head + 24), le32(head + 40) / fd->rate);
		if (getenv("HOST_WAV_DUMP") && !wav_dump)
			wav_dump = fopen(getenv("HOST_WAV_DUMP"), "wb");
	}
	if (t == 1 && !video && getenv("HOST_MP3_DUMP") && !mp3_dump)
		mp3_dump = fopen(getenv("HOST_MP3_DUMP"), "wb");
	if (t == 1 && video && getenv("HOST_VIDEO_DUMP") && !mp3_dump)   /* a video's sound, as the decoder gets it */
		mp3_dump = fopen(getenv("HOST_VIDEO_DUMP"), "wb");
	*(u32 *)(d + D_TOTAL) = fd->data / fd->rate;
	if (getenv("HOST_START_FAILS") || bad) {   /* as 0x61997ee: no stream, event 7 */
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
	/* Every sound starts with its stage at 0, but a video's after a skip
	 * or a pause: that may go on at no more than a video was last heard at. */
	if (fd->stage->level > (video ? video_level : 0)) {
		printf("LOUD START: level %u\n", fd->stage->level);
		exit(1);
	}
	if (fd->stage->level && now_us - last_heard_us >= 300000) {
		printf("LOUD REOPEN: level %u after %llu ms of silence\n", fd->stage->level, (now_us - last_heard_us) / 1000);
		exit(1);
	}
	kind_is(video ? 0 : o == &stock_ops || ((struct ahead *)h)->size >= 0x40000000u ? 3 : 1);
	cap_check((int)fd->stage->level, "open");
	if (!video)
		video_level = 0;
	is_video = video;
	evt(fd, 5, 0);
	active = fd;
	a_start = a_last_tick = now_us;
	a_played = 0; a_heard = 0; a_shift = 0; a_paused_us = 0;
	printf("audio open t=%llu type=%#x %s gain=%u\n", now_us / 1000, t, o == &stock_ops ? "its own file" : "the player's data", heard());
	evt(fd, 6, 0);
	return 1;
}

static void end_stats(struct fdec *fd)
{
	if (fd->nsamp) {
		double rms = 0;
		long long v = fd->sumsq / fd->nsamp, r = 0;
		while ((r + 1) * (r + 1) <= v)
			r++;
		rms = (double)r;
		printf("wav heard samples=%lld peak=%lld rms=%.0f\n", fd->nsamp, fd->peak, rms);
		fd->nsamp = 0;
	}
}

/* As 0x619907e: a decoder that is paused is closed as it is; what says it
 * is paused is the 0x100 in its state, which the player must keep as the
 * stock pause does. */
void file_app_stop(void *p)
{
	struct fdec *fd = p;
	u8 *d = FDEC(fd);
	int (*evt)(void *, int, int *) = (int (*)(void *, int, int *))dptr(d, D_EVT);
	if (!!(d32(d, D_STATE) & 0x100) != !!fd->paused) {
		printf("BAD PAUSE MARK at stop\n");
		exit(1);
	}
	if (active == fd) {
		if (heard() && !fd->paused)
			last_heard_us = now_us;
		if (heard() && !fd->paused)
			printf("stopped at gain=%u\n", heard());
		if (fd->paused)
			printf("stopped while paused\n");
		active = 0;
	}
	if (end_pending == fd)
		end_pending = 0;
	end_stats(fd);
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
	free(d);
	hptr[fd->dec - 1] = 0;
	free(fd);
	printf("audio stop t=%llu stages=%d\n", now_us / 1000, dvols);
}

int file_app_evt(void *priv, int ev, int *param) { return 0; }

static struct fdec *dec_fd(void *p, int off, const char *what)
{
	if (!active || (void *)(FDEC(active) + off) != p) {
		printf("BAD DECODER in %s\n", what);
		exit(1);
	}
	return active;
}

/* audio_decoder_get_play_time: whole seconds of what has been decoded */
int dec_play_time(void *decoder)
{
	struct fdec *fd = dec_fd(decoder, D_DECODER, "dec_play_time");
	long long at = (long long)a_played + a_shift;
	return (int)((at < 0 ? 0 : at) / fd->rate);
}

int dec_pause(void *decoder)
{
	struct fdec *fd = dec_fd(decoder, D_DECODER, "dec_pause");
	if (heard()) {
		printf("PAUSED WHILE HEARD\n");     /* a click: fade first */
		exit(1);
	}
	fd->paused = 1;
	printf("decoder pause t=%llu at=%d s\n", now_us / 1000, dec_play_time(decoder));
	return 0;
}

int dec_start(void *decoder)
{
	struct fdec *fd = dec_fd(decoder, D_DECODER, "dec_start");
	if (fd->mix_paused || heard() || (d32(FDEC(fd), D_STATE) & 0x100)) {
		printf("BAD RESUME ORDER\n");       /* the mark, the mixer channel, then this, still silent */
		exit(1);
	}
	fd->paused = 0;
	printf("decoder resume t=%llu\n", now_us / 1000);
	return 0;
}

void mix_ch_pause(void *ch, u32 pause)
{
	struct fdec *fd = dec_fd(ch, D_MIX, "mix_ch_pause");
	if (pause && !fd->paused) {
		printf("BAD PAUSE ORDER\n");        /* decoder first */
		exit(1);
	}
	fd->mix_paused = (int)pause;
}

/* audio_decoder_forward and _rewind (0x61923b8, 0x61923ce): 3 s through the
 * codec's own entry; -22 from a codec that has none (AAC here). */
static int dec_seek3(void *decoder, int back)
{
	struct fdec *fd = dec_fd(decoder, D_DECODER, "dec_forward");
	long long d = 3ll * fd->rate, at = (long long)a_played + a_shift;
	if (d32(FDEC(fd), D_TYPE) == 0x200) {
		printf("skip: this decoder has none\n");
		return -22;
	}
	if (fd->paused) {
		printf("SKIP WHILE PAUSED\n");
		exit(1);
	}
	if (back)
		d = at < d ? -at : -d;
	a_shift += d;
	printf("skip %s t=%llu to %lld s\n", back ? "back" : "on", now_us / 1000, (at + d) / fd->rate);
	return 0;
}
int dec_forward(void *decoder) { return dec_seek3(decoder, 0); }
int dec_rewind(void *decoder) { return dec_seek3(decoder, 1); }

static void linein_handler(void);
static void audio_run(void)
{
	u8 buf[2048];
	struct ops *o;
	void *h;
	unsigned long long since = now_us - a_last_tick;
	a_last_tick = now_us;
	linein_handler();
	if (!active)
		return;
	if (active->paused) {
		a_paused_us += since;
		return;
	}
	if (now_us - a_start - a_paused_us < 60000)
		return;
	o = (struct ops *)dptr(FDEC(active), D_OPS);
	h = dptr(FDEC(active), D_HDL);
	/* the data's own rate, however long the player kept the "CPU" */
	while (a_played < (now_us - a_start - a_paused_us - 60000) * (active->rate / 1000) / 1000) {
		long long at = (long long)a_played + a_shift;
		u32 want = active->rate / 100 < sizeof buf ? active->rate / 100 : sizeof buf;
		u32 type = d32(FDEC(active), D_TYPE);
		int n;
		/* The MP3 decoder keeps its own offset, from 0, and asks for
		 * each block by address (mp3_input_data, 0x60e90b8); the file
		 * decoder's ops (table at 0x6199c5c) seek there, then read. */
		o->seek(h, (int)at, 0);
		n = o->read(h, buf, want);
		if (n > 0 && o != &stock_ops && ((struct ahead *)h)->base) {
			FILE *f = ((struct ahead *)h)->f;
			long pos = ftell(f);
			u32 off = 0;
			fseek(f, 24, SEEK_SET);
			if (fread(&off, 4, 1, f) != 1)
				off = 0;
			fseek(f, pos, SEEK_SET);
			a_heard = (u32)(pos - off);
		}
		if (n > 0 && type == 1 && mp3_dump && !a_shift)
			fwrite(buf, 1, n, mp3_dump), fflush(mp3_dump);
		if (n > 0 && type == 4) {
			int i;
			if (wav_dump)
				fwrite(buf, 1, n, wav_dump), fflush(wav_dump);
			for (i = (at < 44 ? 44 - (int)at : 0); i + 1 < n; i += 2) {
				long long s = (short)(buf[i] | buf[i + 1] << 8);
				if (s < 0) s = -s;
				if (s > active->peak) active->peak = s;
				active->sumsq += s * s;
				active->nsamp++;
			}
		}
		if (n <= 0) {
			/* the end goes to the player's task through its queue */
			end_pending = active;
			end_stats(active);
			active = 0;
			return;
		}
		a_played += n;
	}
}

static void audio_tick(void)
{
	if (in_audio)
		return;
	in_audio = 1;
	if (active && !active->paused && heard())
		last_heard_us = now_us;
	audio_run();
	in_audio = 0;
}

/* ---- the clock: what HOST_RTC says ("2026-12-23 21:58"), running; unset, the
 * chip's default after it lost power, 2020-01-01 ---- */
void rtc_now(void *p)
{
	struct { u16 year; u8 month, day, hour, min, sec; } *t = p;
	unsigned y = 2020, mo = 1, d = 1, h = 0, mi = 0;
	unsigned long long s = now_us / 1000000;
	if (getenv("HOST_RTC"))
		sscanf(getenv("HOST_RTC"), "%u-%u-%u %u:%u", &y, &mo, &d, &h, &mi);
	s += h * 3600 + mi * 60;
	/* days roll into the next month and year, as the chip's calendar does */
	for (d += (unsigned)(s / 86400);;) {
		static const u8 len[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
		unsigned n = len[mo - 1] + (mo == 2 && y % 4 == 0 && (y % 100 || y % 400 == 0));
		if (d <= n)
			break;
		d -= n;
		if (++mo > 12) {
			mo = 1;
			y++;
		}
	}
	t->year = (u16)y; t->month = (u8)mo; t->day = (u8)d;
	t->hour = (u8)(s / 3600 % 24); t->min = (u8)(s / 60 % 60); t->sec = (u8)(s % 60);
}

/*
 * ---- the radio ----
 * The RDA5807 driver as the stock code has it: the chip answers only with
 * its power on and the bus set up; it must be asked who it is before it is
 * set up; set up, it is NOT muted; tuning takes 55 ms and says whether a
 * station is there (HOST_FM lists them, in 10 kHz units). HOST_NO_FM is a
 * speaker without the chip. The sound comes through Divoom's line-in
 * stream, whose volume stage is given Divoom's saved music level when the
 * stream starts and follows app_audio_set_volume after that; the chip must
 * be muted while the stream opens.
 */
u32 host_fm_band = 99;
u8 *host_linein, host_dec_task[16], host_fm_on, *host_voice_cfg;
static int list_head;
void *host_dvol_list = &list_head;
static int fm_pwr, fm_bus, fm_id, fm_on, fm_muted = 1, fm_freq, fm_heard, clk192;
static unsigned long long fm_tuned_us;
static unsigned long long linein_due, linein_set;
static int fm_station(int f)
{
	const char *s = getenv("HOST_FM");
	while (s && *s) {
		if (atoi(s) == f)
			return 1;
		s = strchr(s, ',');
		if (s) s++;
	}
	return 0;
}
static void fm_need(int ok, const char *what)
{
	if (!ok) {
		printf("BAD FM ORDER: %s\n", what);
		exit(1);
	}
}
static void fm_dev(void *dev)
{
	u8 *d = dev;
	fm_need(d[0] == 0 && d[1] == 50, "device block");
}
/* The radio is heard when the chip is set up and not muted and the stream
 * runs. When it comes to be heard the stage must be no higher than it was
 * when the radio was last heard (0 the first time), and it never goes up by
 * more than a level at a time while it is heard. */
static void fm_audible(void)
{
	int on = fm_on && !fm_muted && fm_linein;
	if (on && !fm_heard && fm_level > fm_heard_level) {
		printf("RADIO LOUD: heard at level %d\n", fm_level);
		exit(1);
	}
	/* back after more than a moment of silence (a scan, a mute): from 0 */
	if (on && !fm_heard && fm_level > 0 && now_us - last_heard_us >= 300000) {
		printf("LOUD REOPEN (radio): level %d after %llu ms of silence\n", fm_level, (now_us - last_heard_us) / 1000);
		exit(1);
	}
	if ((on || fm_heard) && fm_level > 0)
		last_heard_us = now_us;
	if (on != fm_heard || on)
		printf("radio %s t=%llu freq=%d level=%d\n", on ? "heard" : "silent", now_us / 1000, fm_freq, fm_level);
	fm_heard = on;
	if (on) {
		fm_heard_level = fm_level;
		kind_is(2);
		cap_check(fm_level, "radio");
	}
}
static void fm_set_level(int v, const char *who)
{
	if (fm_heard && v > fm_level + 1) {
		printf("LOUD STEP (radio, %s): %d to %d\n", who, fm_level, v);
		exit(1);
	}
	fm_level = v;
	fm_audible();
}
/* 0x13f7ac and 0x13f808: the list is the one at Divoom's +512; the only
 * named stage there can be is the radio's. */
void dvol_set_named(void *list, const char *name, u32 level, u32 fade)
{
	fm_need(list == host_dvol_list && !strcmp(name, "music") && !fade && level <= 16, "named stage call");
	if (fm_linein)
		fm_set_level((int)level, "dvol_set_named");
}
void *dvol_find(void *list, const char *name)
{
	fm_need(list == host_dvol_list && !strcmp(name, "music_linein"), "named stage lookup");
	return fm_linein ? &fm_level : 0;
}
u32 host_fm_rssi(void) { return fm_station(fm_freq) ? 50 : 9; }
void fm_power(u32 on) { fm_pwr = (int)on; printf("fm power %u\n", on); if (!on) { fm_need(!host_fm_on, "power off with the radio mark set"); fm_on = fm_bus = 0; } }
void fm_amp(u32 normal) { printf("fm amp %u\n", normal); }
void app_clock_192(void) { clk192 = 1; }
void soft_iic_init(u32 bus) { fm_need(fm_pwr && bus == 0, "bus before power"); fm_bus = 1; }
u8 fm_read_id(void *dev)
{
	fm_dev(dev);
	fm_need(fm_pwr && fm_bus && host_fm_on == 1 && clk192, "chip asked without power, bus, the radio mark or the clock");
	now_us += 20000;
	fm_id = !getenv("HOST_NO_FM");
	printf("fm chip %s\n", fm_id ? "answers" : "does not answer");
	return (u8)fm_id;
}
u8 fm_init(void *dev)
{
	fm_dev(dev);
	fm_need(fm_id && !fm_linein, "set up before it was asked who it is, or with the stream open");
	fm_on = 1;
	fm_muted = 0;
	now_us += 100000;
	return 1;
}
u8 fm_close(void *dev)
{
	fm_dev(dev);
	fm_need(fm_pwr && (!fm_on || fm_muted) && !fm_linein, "closed unmuted or with the stream open");
	fm_on = fm_id = 0;
	return 1;
}
u8 fm_mute(void *dev, u8 mute)
{
	fm_dev(dev);
	fm_need(fm_on, "mute of a chip that is not set up");
	fm_muted = mute;
	fm_audible();
	return 1;
}
u8 fm_set_fre(void *dev, u16 fre)
{
	fm_dev(dev);
	fm_need(fm_on && fm_muted && host_fm_band == 0, "tuned unmuted, or the band not set");
	if (fre < 8750 || fre > 10800 || fre % 10) {
		printf("BAD FM FREQUENCY %u\n", fre);
		exit(1);
	}
	fm_freq = fre;
	fm_tuned_us = now_us;
	now_us += 55000;
	return (u8)fm_station(fre);
}
/*
 * The line-in stream. The player fills a 444-byte block as Divoom's radio
 * does (0x60544e8..0x60545f4) and hands its "wait" part to the decoder task;
 * the stock handler runs in that task a little later (here: 30 ms), opens
 * the input, makes the stage "music_linein" at full level and at once gives
 * it Divoom's saved music level (app_audio_state_switch(1, 16), 0x6058c3c ->
 * 0x6022448). HOST_LINEIN_FAILS: the handler frees the block instead, as
 * the stock one does when it cannot start.
 */
int out_channels(void) { return 2; }
void linein_wait(void) {}
void clock_add(u32 what) { fm_need(what == 256, "clock_add"); }
int dec_add_wait(void *task, void *wait)
{
	u8 *d = (u8 *)wait - 164;
	u16 ch;
	memcpy(&ch, d + 4, 2);
	fm_need(task == (void *)host_dec_task && host_linein && d == host_linein, "wait handed over without its block");
	fm_need(ch == (2 | 2 << 4) && d32(d, 8) == 44100 && d[172] == 2 && d[173] == 8 &&
	        dptr(d, 180) == (void *)linein_wait && d32(d, 428) && d32(d, 432) == 0x18 && d[436] == 2,
	        "the line-in block is not as Divoom's radio fills it");
	fm_need(fm_on && fm_muted && !fm_linein && clk192, "stream opened with the chip unmuted");
	linein_due = now_us + 30000;
	return 0;
}
static void linein_handler(void)
{
	if (linein_set && now_us >= linein_set) {
		/* app_audio_state_switch(1, 16): the saved music level, whatever
		 * the stage was set to since. Fatal if the radio is heard by now. */
		linein_set = 0;
		if (fm_linein) {
			printf("linein level set by its handler t=%llu\n", now_us / 1000);
			/* the chip is still muted, but the stage is not the
			 * player's yet: it must not hold a level to be heard at */
			if (volume) {
				printf("BAD LINEIN LEVEL: the stock handler gave the stream's stage level %d, not 0\n", volume);
				exit(1);
			}
			fm_set_level(volume, "the stock handler");
		}
	}
	if (!linein_due || now_us < linein_due)
		return;
	linein_due = 0;
	if (getenv("HOST_LINEIN_FAILS")) {
		free(host_linein);
		n_alloc--;                  /* the stock handler frees the player's block */
		host_linein = 0;
		printf("linein fails t=%llu\n", now_us / 1000);
		return;
	}
	if (active) {
		printf("TWO DECODERS AT ONCE\n");
		exit(1);
	}
	fm_linein = 1;
	fm_level = 16;
	video_level = 0;
	fm_audible();               /* at full level: fatal if the chip is not muted */
	printf("linein open t=%llu level=%d\n", now_us / 1000, fm_level);
	linein_set = now_us + 60000;    /* the rest of the handler has not run yet */
}
void linein_close(void)
{
	fm_need(host_linein && (!fm_on || fm_muted), "stream closed unmuted");
	linein_due = linein_set = 0;
	fm_linein = 0;
	free(host_linein);
	n_alloc--;
	host_linein = 0;
	printf("linein close t=%llu\n", now_us / 1000);
}
const char *const host_pcm_names[] = { "1_fengce.pcm", "2_frog_sound.pcm", "3_firewood.pcm", "4_sea_wave.pcm",
	"5_rain_sound.pcm", "6_stream.pcm", "7_bird_sound.pcm", "8_song_bowl.pcm" };
const char *const host_tone_names[] = { "Sleep_White_Noise.mp3", "Sleep_Whisper.mp3", "Sleep_Water_Drop.mp3",
	"Sleep_Under_Water.mp3", "Sleep_Thunder.mp3", "Sleep_Summer.mp3", "Sleep_Snowstorm.mp3", "Sleep_Seashore.mp3",
	"Sleep_Rosa_Creek.mp3", "Sleep_Relax.mp3", "Sleep_Night_Fall.mp3", "Sleep_Music_Box.mp3", "Sleep_Midsummer.mp3",
	"Sleep_Meditate.mp3", "Sleep_Lullaby.mp3", "Sleep_Garden.mp3", "Sleep_Frogs.mp3", "Sleep_Diving.mp3",
	"Sleep_Countryside.mp3", "Sleep_City_Rain.mp3", "Sleep_Campfire.mp3", "Sleep_Bird_Chirping.mp3", "Clock_Whale.mp3",
	"Clock_Urban.mp3", "Clock_Rainstorm.mp3", "Clock_Ocean_Waves.mp3", "Clock_Forest.mp3" };

/* ---- the rest of the stock firmware ---- */
void backlight_on(void) {}
void power_on_pic_over(void) { printf("pic_over\n"); }
void divoom_power_off(void)
{
	if (active || fm_linein || fm_pwr || host_fm_on) {
		printf("POWER OFF WITH SOUND ON\n");
		exit(1);
	}
	if (host_voice_cfg[257]) {
		printf("POWER OFF WITH DIVOOM'S VOICES ON\n");
		exit(1);
	}
	printf("power off t=%llu kept volume=%d bin opens=%d mallocs=%d files=%d most=%d,%d\n", now_us / 1000, volume, bin_opens,
	       n_alloc, n_files, most_alloc, most_files);
	exit(0);
}
void soft_poweroff(u32 a) { exit(0); }
static void bt_arg(u8 en) { if (en) { printf("BAD BLUETOOTH CALL: switched on\n"); exit(1); } }
void hci_connectable_control(u8 en) { bt_arg(en); }
void hci_discoverable_control(u8 en) { bt_arg(en); }
static int bt_calls;
/* The three calls come together, this one last. The controller's queue is
 * not this program's to fill: never in the first two seconds, never twice
 * within two. */
void ble_adv_enable(u8 en)
{
	static u32 last;
	u32 t = timer_get_ms();         /* the clock the player and the loader count by */
	bt_arg(en);
	if (t < 2000 || (bt_calls && t - last < 2000)) {
		printf("BAD BLUETOOTH TIMING: t=%u, the last at %u\n", t, last);
		exit(1);
	}
	last = t;
	bt_calls++;
	printf("bluetooth off t=%u\n", t);
}

/* ---- script ---- */
struct step { u32 t; char kind[8]; int a, b, c; char file[256]; };
static struct step steps[8192];
static int nsteps, next_step;

static void script_tick(void)
{
	u32 t = timer_get_ms();
	while (next_step < nsteps && steps[next_step].t <= t) {
		struct step *s = &steps[next_step++];
		if (!strcmp(s->kind, "key")) {
			u8 e[8] = { 0, (u8)s->a, (u8)s->b, 0, (u8)s->c, 0, 0, 0 };
			/* a click up counts for the kind that is on, but not while the
			 * radio is silent and being tuned (a scan): what is not heard
			 * is not turned up */
			if (s->a == 6 && s->c == 0 && cur_kind >= 0 && allowed[cur_kind] < 16 &&
			    !(cur_kind == 2 && fm_on && !fm_heard && now_us - fm_tuned_us < 500000))
				allowed[cur_kind]++;
			printf("key t=%u %d %d %d -> %s\n", t, s->a, s->b, s->c,
			       player_key(e) ? "divoom" : "player");
		} else if (!strcmp(s->kind, "shot")) {
			save(s->file);
			printf("shot %s\n", s->file);
		} else if (!strcmp(s->kind, "eject")) {
			ejected = 1;
			printf("eject t=%u\n", t);
		} else if (!strcmp(s->kind, "insert")) {
			if (s->file[0])
				card = s->file;
			ejected = 0;
			printf("insert t=%u %s\n", t, card);
		} else if (!strcmp(s->kind, "end")) {
			printf("end t=%u idle=%u stages=%d scans=%d mallocs=%d files=%d most=%d,%d wdt=%llu ms seek=%llu ms\n", t, idle_state[3], dvols, scans,
			       n_alloc, n_files, most_alloc, most_files, wdt_gap / 1000, seek_max / 1000);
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
		if (nsteps == (int)(sizeof steps / sizeof steps[0]) - 1) {
			printf("BAD SCRIPT: too many steps\n");
			exit(1);
		}
		char ek[64], ev[256];
		if (sscanf(line, "env %63s %255[^\n]", ek, ev) == 2) {
			setenv(ek, ev, 1);
			continue;
		}
		if (line[0] == '#' || sscanf(line, "%7s %u", s->kind, &s->t) < 2)
			continue;
		if (!strcmp(s->kind, "key"))
			sscanf(line, "%*s %*u %d %d %d", &s->a, &s->b, &s->c);
		else if (!strcmp(s->kind, "shot") || !strcmp(s->kind, "insert"))
			sscanf(line, "%*s %*u %255s", s->file);
		nsteps++;
	}
	host_idle = idle_state;
	host_voice_cfg = calloc(1, 512);
	host_voice_cfg[257] = 100;
	host_sbuf = calloc(1, 40960);
	host_code = calloc(1, 0x8FF0);          /* CODE_MAX */
	host_scratch = calloc(1, 4096);
	loader_main(0);
	return 0;
}
