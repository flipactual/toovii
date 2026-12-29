/* Stand-ins for the stock firmware functions, so player.c runs on a Mac. */
#define fopen h_fopen
#define fread h_fread
#define fseek h_fseek
#define fclose h_fclose
#define fwrite h_fwrite
#define flen h_flen
#define malloc h_malloc
#define free h_free
void *h_fopen(const char *path, const char *mode);
int h_fread(void *f, void *buf, u32 len);
int h_fseek(void *f, int off, int orig);
int h_fclose(void *f);
int h_fwrite(void *f, const void *buf, u32 len);
int h_flen(void *f);
/* the stock folder scan, over the card folder (see host.c) */
void *fscan(const char *path, const char *args, u32 depth);
void fscan_release(void *fs);
void *fselect(void *fs, int mode, int arg);
int fget_name(void *f, u8 *buf, int len);
int fget_path(void *f, void *fs, u8 *buf);
#define FS_COUNT(fs) (*(u16 *)((u8 *)(fs) + 68))
void *zalloc(u32 n);
void *h_malloc(u32 n);
void h_free(void *p);
void os_time_dly(u32 ticks);
u32 timer_get_ms(void);
void app_audio_set_volume(u8 state, s32 vol, u8 fade);
s32 app_audio_get_volume(u8 state);
void *dvol_open(const void *cfg);
int dvol_set(void *dvol, u32 channels, u32 level);
void dvol_close(void *dvol);
void stream_del_entry(void *entry);
#define DVOL_ENTRY(d) ((void *)((u8 *)(d) + 24))
extern const u16 host_vol_table[];
#define VOL_TABLE host_vol_table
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
void set_brightness(u32 percent);
u8 saved_brightness(void);
void *divoom_malloc(u32 n, const char *func, u32 line);
extern u8 *host_sbuf;
#define SCREEN_BUF host_sbuf
/* where the loader puts TOOVII.BIN, and the scratch space after it */
extern u8 *host_code, *host_scratch;
#define CODE_BASE host_code
#define SCRATCH host_scratch
void player_main(void *arg);
#define BIN_ENTRY(h) player_main
void imd_wait(void);
void imd_area(u32 x0, u32 x1, u32 y0, u32 y1);
void imd_draw(void *buf);
void wdt_clear(void);
int os_taskq_accept(int argc, u32 *argv);
struct keyq;
extern struct keyq *host_ctx;
extern u32 *host_idle;
#define CTX_SLOT host_ctx
extern u32 host_bl;
#define BL_LEVEL host_bl
#define IDLE_STATE host_idle
/* the stock blocks: toovii.h's offsets, with a number in place of each pointer */
u32 h_put(void *p);
void *h_get(u32 h);
#define PSET(addr, v) (*(u32 *)(addr) = h_put((void *)(v)))
#define PGET(addr) h_get(*(u32 *)(addr))
/* the decoder's position, pause and skip (see host.c) */
int dec_play_time(void *decoder);
int dec_pause(void *decoder);
int dec_start(void *decoder);
int dec_forward(void *decoder);
int dec_rewind(void *decoder);
void mix_ch_pause(void *ch, u32 pause);
/* the clock, the FM chip and Divoom's line-in stream */
void rtc_now(void *sys_time);
u8 fm_read_id(void *dev);
u8 fm_init(void *dev);
u8 fm_close(void *dev);
u8 fm_set_fre(void *dev, u16 fre);
u8 fm_mute(void *dev, u8 mute);
void soft_iic_init(u32 bus);
void fm_power(u32 on);
void fm_amp(u32 normal);
void linein_close(void);
void linein_wait(void);
void clock_add(u32 what);
int dec_add_wait(void *task, void *wait);
int out_channels(void);
void app_clock_192(void);
void dvol_set_named(void *list, const char *name, u32 level, u32 fade);
void *dvol_find(void *list, const char *name);
extern u8 *host_linein, host_dec_task[], host_fm_on, *host_voice_cfg;
extern void *host_dvol_list;
#define LINEIN_DEC host_linein
#define DEC_TASK ((void *)host_dec_task)
#define FM_ON host_fm_on
#define DVOL_LIST host_dvol_list
#define MUSIC_NAME "music"
#define LINEIN_NAME "music_linein"
#define VOICE_CFG host_voice_cfg
extern u32 host_fm_band;
u32 host_fm_rssi(void);
#define FM_BAND host_fm_band
#define FM_RSSI host_fm_rssi()
extern const char *const host_pcm_names[], *const host_tone_names[];
#define PCM_NAMES host_pcm_names
#define TONE_NAMES host_tone_names
