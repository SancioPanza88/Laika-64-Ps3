/* Piattaforma "host" per i test su PC Linux: nessuna finestra, nessun audio reale.
 * I fotogrammi possono essere salvati come PPM e i tasti arrivano da uno script
 * (variabile LAIKA_SCRIPT). Formato: righe "<fotogramma> <tasto|SHOT nome|QUIT>",
 * es. "10 DOWN", "20 OK", "300 SHOT gioco". I tasti valgono per l'interfaccia e,
 * con il prefisso "P:" (es. "P:CROSS"), come tasti fisici del controller 1. */
#define _GNU_SOURCE
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>

static fb_t back;
static int presents;
static int exit_req;
static int frame;
static char data_dir[512], app_dir[512], hdd_dir[512], usb_dir[8][512];
static uint32_t game_buf[GAME_MAX_W * GAME_MAX_H];

typedef struct { int frame, len; uint32_t buttons, pad; char shot[128]; int quit; } step_t;
static step_t steps[1024];
static int nsteps;

static uint32_t parse_btn(const char *t, uint32_t *pad)
{
    static const struct { const char *n; uint32_t b; } ui[] = {
        { "UP", BTN_UP }, { "DOWN", BTN_DOWN }, { "LEFT", BTN_LEFT }, { "RIGHT", BTN_RIGHT },
        { "OK", BTN_OK }, { "BACK", BTN_BACK }, { "SQUARE", BTN_SQUARE }, { "TRIANGLE", BTN_TRIANGLE },
        { "L1", BTN_L1 }, { "R1", BTN_R1 }, { "L2", BTN_L2 }, { "R2", BTN_R2 },
        { "START", BTN_START }, { "SELECT", BTN_SELECT },
    };
    static const struct { const char *n; uint32_t b; } phys[] = {
        { "UP", PAD_UP }, { "DOWN", PAD_DOWN }, { "LEFT", PAD_LEFT }, { "RIGHT", PAD_RIGHT },
        { "CROSS", PAD_CROSS }, { "CIRCLE", PAD_CIRCLE }, { "SQUARE", PAD_SQUARE }, { "TRIANGLE", PAD_TRIANGLE },
        { "L1", PAD_L1 }, { "R1", PAD_R1 }, { "L2", PAD_L2 }, { "R2", PAD_R2 },
        { "START", PAD_START }, { "SELECT", PAD_SELECT },
    };
    if (!strncmp(t, "P:", 2)) {
        for (size_t i = 0; i < sizeof(phys) / sizeof(phys[0]); i++) if (!strcmp(phys[i].n, t + 2)) *pad |= phys[i].b;
        return 0;
    }
    for (size_t i = 0; i < sizeof(ui) / sizeof(ui[0]); i++) if (!strcmp(ui[i].n, t)) return ui[i].b;
    return 0;
}

static void load_script(void)
{
    const char *p = getenv("LAIKA_SCRIPT");
    if (!p) return;
    FILE *f = fopen(p, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f) && nsteps < 1024) {
        int fr, len = 1;
        char a[64] = "", b[128] = "";
        if (line[0] == '#') continue;
        if (sscanf(line, "%d %63s %127s", &fr, a, b) < 2) continue;
        step_t *s = &steps[nsteps++];
        memset(s, 0, sizeof(*s));
        s->frame = fr;
        if (!strcmp(a, "SHOT")) str_copy(s->shot, b, sizeof(s->shot));
        else if (!strcmp(a, "QUIT")) s->quit = 1;
        else {
            s->buttons = parse_btn(a, &s->pad);
            if (b[0]) len = atoi(b);   /* "100 P:CROSS 30": tenuto per 30 fotogrammi */
        }
        s->len = len > 0 ? len : 1;
    }
    fclose(f);
}

int plat_init(void)
{
    const char *root = getenv("LAIKA_ROOT");
    if (!root) root = "./host_root";
    str_printf(hdd_dir, sizeof(hdd_dir), "%s/dev_hdd0", root);
    str_printf(app_dir, sizeof(app_dir), "%s/game/LAIK00064/USRDIR", hdd_dir);
    str_printf(data_dir, sizeof(data_dir), "%s/userdata", app_dir);
    for (int i = 0; i < 8; i++) str_printf(usb_dir[i], sizeof(usb_dir[i]), "%s/dev_usb00%d", root, i);
    plat_mkdirs(data_dir);
    back.w = SCREEN_W;
    back.h = SCREEN_H;
    back.px = calloc(SCREEN_W * SCREEN_H, 4);
    load_script();
    return back.px ? 0 : -1;
}

void plat_shutdown(void)
{
    if (getenv("LAIKA_STATS")) fprintf(stderr, "frames=%d drawn=%d\n", frame, presents);
    free(back.px);
}

fb_t *plat_backbuffer(void) { return &back; }
int plat_display_hz(void) { return 60; }

static void save_ppm(const char *name)
{
    char p[600];
    const char *dir = getenv("LAIKA_SHOTS");
    str_printf(p, sizeof(p), "%s/%s.ppm", dir ? dir : ".", name);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", back.w, back.h);
    for (int i = 0; i < back.w * back.h; i++) {
        uint32_t c = back.px[i];
        unsigned char rgb[3] = { (c >> 16) & 255, (c >> 8) & 255, c & 255 };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void host_tick(void)
{
    for (int i = 0; i < nsteps; i++)
        if (steps[i].frame == frame && steps[i].shot[0]) save_ppm(steps[i].shot);
    frame++;
    if (!nsteps && frame > 600) exit_req = 1;
}

static int fast(void) { return getenv("LAIKA_FAST") != NULL; }

void plat_present(void)
{
    host_tick();
    presents++;
    if (!fast()) usleep(16000);
}

void plat_game_begin(void) { memset(back.px, 0, SCREEN_W * SCREEN_H * 4); }
uint32_t *plat_game_buffer(void) { return game_buf; }

void plat_game_present(int w, int h, int x, int y, int dw, int dh, int smooth, int vsync)
{
    (void)smooth; (void)vsync;
    if (w <= 0 || h <= 0 || dw <= 0 || dh <= 0) return;
    for (int yy = 0; yy < dh; yy++) {
        int ty = y + yy;
        if (ty < 0 || ty >= SCREEN_H) continue;
        const uint32_t *src = game_buf + (yy * h / dh) * GAME_MAX_W;
        uint32_t *row = back.px + ty * SCREEN_W;
        for (int xx = 0; xx < dw; xx++) {
            int tx = x + xx;
            if (tx >= 0 && tx < SCREEN_W) row[tx] = src[xx * w / dw];
        }
    }
    host_tick();
    presents++;
}

void plat_game_end(void) {}

static uint32_t script_now(int phys)
{
    uint32_t b = 0;
    for (int i = 0; i < nsteps; i++) {
        if (frame >= steps[i].frame && frame < steps[i].frame + steps[i].len) {
            b |= phys ? steps[i].pad : steps[i].buttons;
            if (steps[i].quit && !phys) exit_req = 1;
        }
    }
    return b;
}

uint32_t plat_buttons(void) { return script_now(0); }

int plat_pad_read(int port, plat_pad_t *p)
{
    memset(p, 0, sizeof(*p));
    if (port != 0) return 0;
    p->connected = 1;
    p->buttons = script_now(1);
    return 1;
}

void plat_pad_rumble(int port, int on) { (void)port; (void)on; }

int plat_enter_is_circle(void) { return 0; }
int plat_should_exit(void) { return exit_req; }
void plat_request_exit(void) { exit_req = 1; }

uint64_t plat_ticks_us(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000000ULL + tv.tv_usec;
}
uint64_t plat_ticks_ms(void) { return plat_ticks_us() / 1000; }
void plat_sleep_ms(int ms) { if (!fast()) usleep(ms * 1000); }
void plat_sleep_us(int us) { if (us > 0 && !fast()) usleep(us); }
void plat_poll_events(void) {}
void plat_idle(int ms) { host_tick(); if (!fast()) usleep(ms * 1000); }

/* ---- audio simulato: consumo a 48 kHz in tempo reale, campioni scritti in un .wav se richiesto ---- */
static int audio_on;
static uint64_t audio_t0, audio_in;
static FILE *audio_wav;
static uint32_t audio_bytes;

static void wav_header(FILE *f, uint32_t bytes)
{
    unsigned char h[44];
    memcpy(h, "RIFF", 4);
    uint32_t v = 36 + bytes; memcpy(h + 4, &v, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4);
    uint16_t s = 1; memcpy(h + 20, &s, 2);
    s = 2; memcpy(h + 22, &s, 2);
    v = AUDIO_RATE; memcpy(h + 24, &v, 4);
    v = AUDIO_RATE * 4; memcpy(h + 28, &v, 4);
    s = 4; memcpy(h + 32, &s, 2);
    s = 16; memcpy(h + 34, &s, 2);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &bytes, 4);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, 44, f);
}

int plat_audio_open(void)
{
    audio_on = 1;
    audio_t0 = plat_ticks_us();
    audio_in = 0;
    const char *w = getenv("LAIKA_WAV");
    if (w && !audio_wav) {
        audio_wav = fopen(w, "wb");
        if (audio_wav) wav_header(audio_wav, 0);
    }
    return 0;
}

void plat_audio_close(void)
{
    audio_on = 0;
    if (audio_wav) {
        wav_header(audio_wav, audio_bytes);
        fclose(audio_wav);
        audio_wav = NULL;
    }
}

static int64_t audio_consumed(void)
{
    if (fast()) return (int64_t)audio_in;   /* senza attese: tutto suonato subito */
    return (int64_t)((plat_ticks_us() - audio_t0) * AUDIO_RATE / 1000000ULL);
}

int plat_audio_queued(void)
{
    if (!audio_on) return 0;
    int64_t q = (int64_t)audio_in - audio_consumed();
    if (q < 0) {
        /* sottoflusso: il tempo perso non si recupera */
        audio_t0 = plat_ticks_us() - audio_in * 1000000ULL / AUDIO_RATE;
        q = 0;
    }
    return (int)q;
}

int plat_audio_capacity(void) { return 16383; }

int plat_audio_push(const int16_t *lr, int frames)
{
    int space = plat_audio_capacity() - plat_audio_queued();
    if (frames > space) frames = space;
    if (frames <= 0) return 0;
    if (audio_wav) {
        fseek(audio_wav, 0, SEEK_END);
        fwrite(lr, 4, frames, audio_wav);
        audio_bytes += frames * 4;
    }
    audio_in += frames;
    return frames;
}

void plat_audio_clear(void) { audio_t0 = plat_ticks_us() - audio_in * 1000000ULL / AUDIO_RATE; }

/* ---- thread ---- */
typedef struct { void (*fn)(void *); void *arg; } tstart_t;
static void *tramp(void *a)
{
    tstart_t t = *(tstart_t *)a;
    free(a);
    t.fn(t.arg);
    return NULL;
}

int plat_thread_start(void (*fn)(void *), void *arg, const char *name, int stack_kb)
{
    (void)name; (void)stack_kb;
    pthread_t th;
    tstart_t *t = malloc(sizeof(tstart_t));
    t->fn = fn;
    t->arg = arg;
    if (pthread_create(&th, NULL, tramp, t) != 0) { free(t); return -1; }
    pthread_detach(th);
    return 0;
}

int plat_thread_start_joinable(plat_thread_t *pt, void (*fn)(void *), void *arg, const char *name, int stack_kb, int prio)
{
    (void)name; (void)stack_kb; (void)prio;
    pthread_t th;
    tstart_t *t = malloc(sizeof(tstart_t));
    t->fn = fn;
    t->arg = arg;
    if (pthread_create(&th, NULL, tramp, t) != 0) { free(t); return -1; }
    pt->handle = (uint64_t)th;
    return 0;
}

void plat_thread_join(plat_thread_t *t) { pthread_join((pthread_t)t->handle, NULL); }

void plat_mutex_init(plat_mutex_t *m)
{
    pthread_mutex_t *mx = malloc(sizeof(pthread_mutex_t));
    pthread_mutex_init(mx, NULL);
    m->handle = (uint64_t)(uintptr_t)mx;
}
void plat_mutex_destroy(plat_mutex_t *m)
{
    pthread_mutex_destroy((pthread_mutex_t *)(uintptr_t)m->handle);
    free((void *)(uintptr_t)m->handle);
}
void plat_mutex_lock(plat_mutex_t *m) { pthread_mutex_lock((pthread_mutex_t *)(uintptr_t)m->handle); }
void plat_mutex_unlock(plat_mutex_t *m) { pthread_mutex_unlock((pthread_mutex_t *)(uintptr_t)m->handle); }

void plat_sem_init(plat_sem_t *s, int initial)
{
    sem_t *x = malloc(sizeof(sem_t));
    sem_init(x, 0, initial);
    s->handle = (uint64_t)(uintptr_t)x;
}
void plat_sem_destroy(plat_sem_t *s)
{
    sem_destroy((sem_t *)(uintptr_t)s->handle);
    free((void *)(uintptr_t)s->handle);
}
void plat_sem_post(plat_sem_t *s) { sem_post((sem_t *)(uintptr_t)s->handle); }
int plat_sem_wait(plat_sem_t *s, int timeout_ms)
{
    sem_t *x = (sem_t *)(uintptr_t)s->handle;
    if (timeout_ms < 0) { while (sem_wait(x) != 0 && errno == EINTR) {} return 0; }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    return sem_timedwait(x, &ts) == 0 ? 0 : -1;
}

/* ---- file system ---- */
int plat_mkdir(const char *path) { return mkdir(path, 0777); }

int plat_mkdirs(const char *path)
{
    char tmp[1024];
    str_copy(tmp, path, sizeof(tmp));
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, 0777); *p = '/'; }
    }
    mkdir(tmp, 0777);
    return plat_is_dir(tmp) ? 0 : -1;
}

int plat_exists(const char *path) { struct stat st; return stat(path, &st) == 0; }
int plat_is_dir(const char *path) { struct stat st; return stat(path, &st) == 0 && S_ISDIR(st.st_mode); }
int64_t plat_file_size(const char *path) { struct stat st; return stat(path, &st) == 0 ? (int64_t)st.st_size : -1; }

int plat_list_dir(const char *path, plat_dir_cb cb, void *ctx)
{
    DIR *d = opendir(path);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char full[1024];
        path_join(full, sizeof(full), path, e->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        cb(e->d_name, S_ISDIR(st.st_mode), (uint64_t)st.st_size, ctx);
    }
    closedir(d);
    return 0;
}

int plat_rename(const char *from, const char *to) { return rename(from, to); }
int plat_unlink(const char *path) { return unlink(path); }
int plat_rmdir(const char *path) { return rmdir(path); }

uint64_t plat_free_space(const char *path)
{
    struct statvfs s;
    char p[1024];
    str_copy(p, path, sizeof(p));
    while (!plat_exists(p) && strrchr(p, '/')) *strrchr(p, '/') = 0;
    if (statvfs(p[0] ? p : ".", &s) != 0) return 0;
    return (uint64_t)s.f_bavail * s.f_frsize;
}

const char *plat_data_dir(void) { return data_dir; }
const char *plat_app_dir(void) { return app_dir; }
const char *plat_hdd_root(void) { return hdd_dir; }
const char *plat_usb_root(int i) { return usb_dir[CLAMP(i, 0, 7)]; }
int plat_usb_count(void) { return 8; }

int plat_exec_alloc(uint32_t *size, void **mem, const char **why)
{
    (void)size;
    *mem = NULL;
    *why = "PC di prova: niente ricompilatore";
    return -1;
}
void plat_exec_free(void) {}
void plat_flush_icache(void *addr, uint32_t len) { (void)addr; (void)len; }

int plat_firmware(char *buf, size_t len) { str_copy(buf, "4.91", len); return 0; }
