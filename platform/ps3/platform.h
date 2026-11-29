/* Livello di piattaforma di LAIKA 64 PS3: tutto ciò che è specifico della console passa da qui.
 * platform_ps3.c lo implementa con PSL1GHT, platform_host.c per i test su PC (senza finestra). */
#ifndef LAIKA_PLATFORM_H
#define LAIKA_PLATFORM_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SCREEN_W 1280
#define SCREEN_H 720

typedef struct {
    int w, h;
    uint32_t *px; /* 0x00RRGGBB, pitch = w */
} fb_t;

/* Pulsanti logici dell'interfaccia (Croce/Cerchio già scambiati se la console conferma con Cerchio) */
enum {
    BTN_UP = 1 << 0, BTN_DOWN = 1 << 1, BTN_LEFT = 1 << 2, BTN_RIGHT = 1 << 3,
    BTN_OK = 1 << 4, BTN_BACK = 1 << 5, BTN_SQUARE = 1 << 6, BTN_TRIANGLE = 1 << 7,
    BTN_L1 = 1 << 8, BTN_R1 = 1 << 9, BTN_L2 = 1 << 10, BTN_R2 = 1 << 11,
    BTN_START = 1 << 12, BTN_SELECT = 1 << 13, BTN_L3 = 1 << 14, BTN_R3 = 1 << 15,
    BTN_PS = 1 << 16,
};

/* Tasti fisici del controller (non scambiati), per il gioco */
enum {
    PAD_UP = 1 << 0, PAD_DOWN = 1 << 1, PAD_LEFT = 1 << 2, PAD_RIGHT = 1 << 3,
    PAD_CROSS = 1 << 4, PAD_CIRCLE = 1 << 5, PAD_SQUARE = 1 << 6, PAD_TRIANGLE = 1 << 7,
    PAD_L1 = 1 << 8, PAD_R1 = 1 << 9, PAD_L2 = 1 << 10, PAD_R2 = 1 << 11,
    PAD_START = 1 << 12, PAD_SELECT = 1 << 13, PAD_L3 = 1 << 14, PAD_R3 = 1 << 15,
};

typedef struct {
    int connected;
    uint32_t buttons;       /* PAD_* */
    int lx, ly, rx, ry;     /* levette: -128..127 (y positivo = in basso, come sul controller) */
} plat_pad_t;

int plat_init(void);
void plat_shutdown(void);
fb_t *plat_backbuffer(void);
void plat_present(void);         /* interfaccia: copia il backbuffer 1280x720 sullo schermo */
uint32_t plat_buttons(void);     /* stato dei pulsanti logici (tutti i controller) */
int plat_enter_is_circle(void);
int plat_should_exit(void);
void plat_request_exit(void);
uint64_t plat_ticks_ms(void);
uint64_t plat_ticks_us(void);
void plat_sleep_ms(int ms);
void plat_sleep_us(int us);
void plat_idle(int ms);          /* attesa senza disegnare (gestisce gli eventi di sistema) */
void plat_poll_events(void);

/* ---- Modalità gioco: il fotogramma dell'N64 viene scalato dalla GPU (RSX) ---- */
#define GAME_MAX_W 1024
#define GAME_MAX_H 640
void plat_game_begin(void);
/* Buffer (XRGB, pitch GAME_MAX_W) dove scrivere il prossimo fotogramma */
uint32_t *plat_game_buffer(void);
/* Mostra w x h pixel del buffer nel rettangolo (x,y,dw,dh) delle coordinate 1280x720.
 * smooth: filtro bilineare. vsync: aspetta il ritorno verticale (altrimenti non aspetta se la GPU è libera). */
void plat_game_present(int w, int h, int x, int y, int dw, int dh, int smooth, int vsync);
void plat_game_end(void);
/* Refresh del televisore (50 o 60) */
int plat_display_hz(void);

/* ---- Controller ---- */
int plat_pad_read(int port, plat_pad_t *p);   /* port 0..6: 1 se collegato */
void plat_pad_rumble(int port, int on);

/* ---- Audio: 48 kHz stereo 16 bit ---- */
#define AUDIO_RATE 48000
int plat_audio_open(void);
void plat_audio_close(void);
/* accoda campioni (coppie L/R); ritorna quanti ne ha accettati */
int plat_audio_push(const int16_t *lr, int frames);
int plat_audio_queued(void);      /* coppie in attesa di essere suonate */
int plat_audio_capacity(void);
void plat_audio_clear(void);

/* ---- Thread e sincronizzazione ---- */
typedef struct { uint64_t handle; } plat_mutex_t;
typedef struct { uint64_t handle; } plat_sem_t;
typedef struct { uint64_t handle; } plat_thread_t;
int plat_thread_start(void (*fn)(void *), void *arg, const char *name, int stack_kb);
/* thread che si può aspettare con plat_thread_join; prio: 0 normale, 1 alta */
int plat_thread_start_joinable(plat_thread_t *t, void (*fn)(void *), void *arg, const char *name, int stack_kb, int prio);
void plat_thread_join(plat_thread_t *t);
void plat_mutex_init(plat_mutex_t *m);
void plat_mutex_destroy(plat_mutex_t *m);
void plat_mutex_lock(plat_mutex_t *m);
void plat_mutex_unlock(plat_mutex_t *m);
void plat_sem_init(plat_sem_t *s, int initial);
void plat_sem_destroy(plat_sem_t *s);
void plat_sem_post(plat_sem_t *s);
int plat_sem_wait(plat_sem_t *s, int timeout_ms); /* 0 ok, -1 scaduto; timeout_ms < 0: per sempre */

/* ---- File system ---- */
typedef void (*plat_dir_cb)(const char *name, int is_dir, uint64_t size, void *ctx);
int plat_mkdir(const char *path);
int plat_mkdirs(const char *path);
int plat_exists(const char *path);
int plat_is_dir(const char *path);
int64_t plat_file_size(const char *path);
int plat_list_dir(const char *path, plat_dir_cb cb, void *ctx);
int plat_rename(const char *from, const char *to);
int plat_unlink(const char *path);
int plat_rmdir(const char *path);
uint64_t plat_free_space(const char *path);

/* ---- Percorsi ---- */
const char *plat_data_dir(void);      /* impostazioni, salvataggi, stati */
const char *plat_app_dir(void);       /* USRDIR dell'app */
const char *plat_hdd_root(void);      /* /dev_hdd0 */
const char *plat_usb_root(int index); /* /dev_usb000 ... */
int plat_usb_count(void);

/* ---- Memoria eseguibile per il ricompilatore (solo CFW/HEN con PS3MAPI) ---- */
/* *size: richiesta in ingresso, ottenuta in uscita (si prova anche con meno). 0 ok; *why descrive l'esito */
int plat_exec_alloc(uint32_t *size, void **mem, const char **why);
void plat_exec_free(void);
void plat_flush_icache(void *addr, uint32_t len);

/* Info di sistema */
int plat_firmware(char *buf, size_t len);

/* ---- RSX per il renderer GPU (solo PS3, vedi compat/d3d9rsx.cpp) ---- */
void *plat_rsx_context(void);                     /* gcmContextData* */
void plat_rsx_back(uint32_t *offset, uint32_t *pitch, int *w, int *h, void **cpu);
void plat_rsx_flip(void);                         /* mostra il back buffer; il prossimo è l'altro */
/* memoria principale vista dalla GPU (texture lette dalla CPU, anelli di vertici e programmi) */
void *plat_rsx_main_alloc(uint32_t size, uint32_t align, uint32_t *offset);
void plat_rsx_main_free(void *p);
int plat_rsx_is_main(const void *p);

#ifdef __cplusplus
}
#endif

#endif
