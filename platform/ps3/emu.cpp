// LAIKA 64 PS3 - sessione di gioco.
//
// Il thread principale fa girare la CPU dell'N64 (ricompilatore se PS3MAPI concede memoria
// eseguibile, altrimenti l'interprete), l'RSP in HLE e l'RDP software. Con "grafica in parallelo"
// i compiti grafici dell'RSP (lista di visualizzazione + RDP software) girano su un secondo thread,
// cioè sul secondo thread hardware del PPU, mentre la CPU va avanti (il core aspetta il lavoro
// nello stesso istante emulato, quindi il risultato non cambia).
#include "emu.h"
#include "platform.h"
#include "config.h"
#include "ui.h"
#include "util.h"
#include "gfx.h"

#include "system/h64_system.h"
#include "system/h64_profile.h"
#include "vi/h64_vi.h"
#include "savestate/h64_state.h"
#include "cart/h64_rom.h"
#include "cart/h64_save.h"
#include "cart/h64_zip.h"
#include "pif/h64_padmap.h"
#include "hle/h64_hle.h"
#include "common/h64_log.h"
#include "common/h64_endian.h"
#include "common/h64_version.h"
#include "dynarec/h64_jit.h"
#include "xenos/h64_xenos.h"
#include "d3d9ps3.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vector>

#define JIT_BYTES (16u << 20)
#define N64_CLOCK 93750000.0

static FILE *s_log;
static char s_cpuStatus[200] = "";
static void *s_execMem;
static u32 s_execSize = JIT_BYTES;
static int s_execTried;
static const char *s_execWhy = "";
static int s_jitCrashed;

// ---------------------------------------------------------------- registro

static void log_sink(int level, const char *line)
{
    if (!s_log) return;
    fputs(line, s_log);
    fputc('\n', s_log);
    if (level <= H64_LOG_WARN) fflush(s_log);
}

static void guard_path(char *out, size_t n) { path_join(out, n, plat_data_dir(), "jit_running.flag"); }

void emu_init(void)
{
    char p[1024];
    path_join(p, sizeof(p), plat_data_dir(), "laika.log");
    s_log = fopen(p, "w");
    h64_log_set_sink(log_sink);
    h64_log_set_level(H64_LOG_INFO);
    H64_INFO("[ps3] LAIKA 64 PS3 %s (core %s, build %s)", LAIKA_PS3_VERSION, H64_VERSION_STRING, LAIKA_BUILD);
    guard_path(p, sizeof(p));
    if (plat_exists(p)) {
        // l'ultima partita con il ricompilatore non si è chiusa bene: si riparte dall'interprete
        s_jitCrashed = 1;
        plat_unlink(p);
        H64_WARN("[ps3] the previous session with the recompiler did not end: interpreter this time");
    }
}

void emu_shutdown(void)
{
    if (s_log) fclose(s_log);
    s_log = NULL;
}

int emu_jit_crashed_last_time(void) { return s_jitCrashed; }
const char *emu_cpu_status(void) { return s_cpuStatus; }

// ---------------------------------------------------------------- lettura ROM

struct FileReader { FILE *f; };

static u32 file_read_cb(void *user, u32 offset, void *buf, u32 len)
{
    FILE *f = ((FileReader *)user)->f;
    if (fseek(f, (long)offset, SEEK_SET) != 0) return 0;
    return (u32)fread(buf, 1, len, f);
}

static int is_zip(const u8 *b) { return b[0] == 'P' && b[1] == 'K' && b[2] == 3 && b[3] == 4; }

// Ordine dei byte dal primo word: 0 z64 (big endian), 1 v64 (16 bit scambiati), 2 n64 (32 bit invertiti)
static int rom_order(const u8 *b)
{
    if (b[0] == 0x80 && b[1] == 0x37) return 0;
    if (b[0] == 0x37 && b[1] == 0x80) return 1;
    if (b[0] == 0x40 && b[1] == 0x12) return 2;
    return -1;
}

static void to_z64(u8 *b, u32 n, int order)
{
    u32 i;
    if (order == 1)
        for (i = 0; i + 1 < n; i += 2) { u8 t = b[i]; b[i] = b[i + 1]; b[i + 1] = t; }
    else if (order == 2)
        for (i = 0; i + 3 < n; i += 4) { u8 t = b[i]; b[i] = b[i + 3]; b[i + 3] = t; t = b[i + 1]; b[i + 1] = b[i + 2]; b[i + 2] = t; }
}

int emu_read_header(const char *path, rom_header_t *h)
{
    u8 b[64];
    memset(h, 0, sizeof(*h));
    h->order = -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(b, 1, 64, f);
    if (n >= 4 && is_zip(b)) {
        FileReader fr = { f };
        H64ZipReader zr;
        H64ZipEntry ze;
        fseek(f, 0, SEEK_END);
        zr.user = &fr;
        zr.size = (u32)ftell(f);
        zr.read = file_read_cb;
        if (h64_zip_find_rom(&zr, &ze) || ze.size < 64 || h64_zip_extract(&zr, &ze, b, 64)) { fclose(f); return -1; }
        n = 64;
    }
    fclose(f);
    if (n < 64) return -1;
    h->order = rom_order(b);
    if (h->order < 0) return -1;
    to_z64(b, 64, h->order);
    memcpy(h->name, b + 0x20, 20);
    h->name[20] = 0;
    for (int i = 0; i < 20; i++) if ((u8)h->name[i] < 32 || (u8)h->name[i] > 126) h->name[i] = ' ';
    str_trim(h->name);
    for (int i = 0; i < 4; i++) {
        char c = (char)b[0x3B + i];
        h->code[i] = (c >= 32 && c <= 126) ? c : '?';
    }
    h->code[4] = 0;
    h->region = b[0x3E];
    h->pal = strchr("DFIPSUXYL", h->region) != NULL && h->region != 0;
    h->crc1 = h64_load_be32(b + 0x10);
    return 0;
}

static u8 *load_rom(const char *path, u32 *size, char *err, size_t errLen)
{
    FILE *f = fopen(path, "rb");
    u8 head[4] = { 0, 0, 0, 0 };
    if (!f) { str_copy(err, L("Impossibile aprire il file.", "Cannot open the file."), errLen); return NULL; }
    fseek(f, 0, SEEK_END);
    long total = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (total < 4096 || fread(head, 1, 4, f) != 4) {
        fclose(f);
        str_copy(err, L("File troppo piccolo per essere una ROM N64.", "File too small to be an N64 ROM."), errLen);
        return NULL;
    }
    u8 *data = NULL;
    if (is_zip(head)) {
        FileReader fr = { f };
        H64ZipReader zr;
        H64ZipEntry ze;
        zr.user = &fr;
        zr.size = (u32)total;
        zr.read = file_read_cb;
        if (h64_zip_find_rom(&zr, &ze)) {
            fclose(f);
            str_copy(err, L("Nessuna ROM N64 nell'archivio zip.", "No N64 ROM inside the zip file."), errLen);
            return NULL;
        }
        data = (u8 *)malloc(ze.size ? ze.size : 1);
        if (!data || h64_zip_extract(&zr, &ze, data, ze.size)) {
            free(data);
            fclose(f);
            str_copy(err, L("Archivio zip danneggiato o memoria insufficiente.", "Damaged zip file or not enough memory."), errLen);
            return NULL;
        }
        *size = ze.size;
        H64_INFO("[ps3] %s: %s from the zip (%u bytes)", path, ze.name, ze.size);
    } else {
        data = (u8 *)malloc((size_t)total);
        if (!data) {
            fclose(f);
            str_copy(err, L("Memoria insufficiente per la ROM.", "Not enough memory for the ROM."), errLen);
            return NULL;
        }
        fseek(f, 0, SEEK_SET);
        size_t got = 0;
        while (got < (size_t)total) {
            size_t r = fread(data + got, 1, (size_t)total - got, f);
            if (r == 0) break;
            got += r;
        }
        if (got != (size_t)total) {
            free(data);
            fclose(f);
            str_copy(err, L("Errore di lettura della ROM.", "Error reading the ROM."), errLen);
            return NULL;
        }
        *size = (u32)total;
    }
    fclose(f);
    return data;
}

// ---------------------------------------------------------------- thread grafico

#define WORK_SLOTS 64

struct WorkQueue
{
    plat_thread_t thread;
    plat_sem_t jobSem, doneSem;
    struct { void (*fn)(void *); void *arg; } jobs[WORK_SLOTS];
    volatile u32 queued, done;
    volatile int waiting;
    volatile int quit;
    int running;
};

static WorkQueue s_gfxQ;

static inline void full_barrier(void) { __sync_synchronize(); }

static void work_thread(void *arg)
{
    WorkQueue *q = (WorkQueue *)arg;
    for (;;) {
        plat_sem_wait(&q->jobSem, 50);
        while (q->done != q->queued) {
            u32 idx = q->done;
            full_barrier();
            q->jobs[idx % WORK_SLOTS].fn(q->jobs[idx % WORK_SLOTS].arg);
            full_barrier();
            q->done = idx + 1;
            full_barrier();
            if (q->waiting) plat_sem_post(&q->doneSem);
        }
        if (q->quit) break;
    }
}

static void queue_wait_ticket(WorkQueue *q, u32 ticket)
{
    if (!q->running) return;
    while ((s32)(q->done - ticket) < 0) {
        q->waiting = 1;
        full_barrier();
        if ((s32)(q->done - ticket) >= 0) break;
        plat_sem_wait(&q->doneSem, 2);
    }
    q->waiting = 0;
    full_barrier();
}

static void queue_wait_all(WorkQueue *q) { queue_wait_ticket(q, q->queued); }

static u32 queue_push(WorkQueue *q, void (*fn)(void *), void *arg)
{
    if (q->queued - q->done >= WORK_SLOTS - 1) queue_wait_ticket(q, q->done + 1);
    q->jobs[q->queued % WORK_SLOTS].fn = fn;
    q->jobs[q->queued % WORK_SLOTS].arg = arg;
    full_barrier();
    q->queued = q->queued + 1;
    full_barrier();
    plat_sem_post(&q->jobSem);
    return q->queued;
}

static int queue_start(WorkQueue *q)
{
    memset(q, 0, sizeof(*q));
    plat_sem_init(&q->jobSem, 0);
    plat_sem_init(&q->doneSem, 0);
    if (plat_thread_start_joinable(&q->thread, work_thread, q, "laika_gfx", 256, 0) != 0) {
        plat_sem_destroy(&q->jobSem);
        plat_sem_destroy(&q->doneSem);
        return -1;
    }
    q->running = 1;
    return 0;
}

static void queue_stop(WorkQueue *q)
{
    if (!q->running) return;
    queue_wait_all(q);
    q->quit = 1;
    full_barrier();
    plat_sem_post(&q->jobSem);
    plat_thread_join(&q->thread);
    plat_sem_destroy(&q->jobSem);
    plat_sem_destroy(&q->doneSem);
    q->running = 0;
}

static u32 gfx_start(void *, void (*fn)(void *), void *arg) { return queue_push(&s_gfxQ, fn, arg); }
static void gfx_wait(void *) { queue_wait_all(&s_gfxQ); }
static void gfx_wait_ticket(void *, u32 ticket) { queue_wait_ticket(&s_gfxQ, ticket); }

static void workers_attach(H64System *sys)
{
    if (!g_cfg.async_gfx || s_gfxQ.running) return;
    if (queue_start(&s_gfxQ) != 0) {
        H64_WARN("[ps3] graphics thread could not start: graphics on the CPU thread");
        return;
    }
    sys->asyncUser = NULL;
    sys->asyncStart = gfx_start;
    sys->asyncWait = gfx_wait;
    sys->asyncWaitTicket = gfx_wait_ticket;
    sys->asyncGfxCycles = 400000;
    H64_INFO("[ps3] graphics on the second hardware thread (tasks keep the RSP busy 400000 cycles)");
}

static void workers_detach(H64System *sys)
{
    if (s_gfxQ.running) {
        queue_wait_all(&s_gfxQ);
        queue_stop(&s_gfxQ);
    }
    sys->asyncStart = NULL;
    sys->asyncWait = NULL;
    sys->asyncWaitTicket = NULL;
}

// ---------------------------------------------------------------- audio

struct AudioConv
{
    double frac;
    s16 prevL, prevR;
    u32 lastRate;
};

static AudioConv s_ac;
static int s_mute;
static std::vector<s16> s_audioOut;

static void ai_sink(void *user, const u8 *samples, u32 len, u32 rate)
{
    (void)user;
    if (s_mute || !g_cfg.audio || rate < 4000 || rate > 96000) return;
    u32 n = len / 4, i;
    if (!n) return;
    if (rate != s_ac.lastRate) { s_ac.lastRate = rate; s_ac.frac = 0; }
    // controllo dinamico del ritmo: la coda resta intorno a 60 ms
    const double target = AUDIO_RATE * 0.060;
    double d = ((double)plat_audio_queued() - target) / target;
    if (d > 1) d = 1;
    if (d < -1) d = -1;
    double step = (double)rate / (double)AUDIO_RATE * (1.0 + 0.005 * d);
    size_t outMax = (size_t)((double)n / step) + 4;
    if (s_audioOut.size() < outMax * 2) s_audioOut.resize(outMax * 2);
    s16 *out = &s_audioOut[0];
    size_t k = 0;
    double pos = -1.0 + s_ac.frac;   // posizione nel flusso: -1 = ultimo campione del blocco precedente
    double last = (double)n - 1.0;
    while (pos < last && k < outMax) {
        int ip = (int)(pos < 0 ? -1 : (int)pos);
        if (pos < 0) ip = -1;
        double f = pos - ip;
        s16 l0, r0, l1, r1;
        if (ip < 0) { l0 = s_ac.prevL; r0 = s_ac.prevR; }
        else { l0 = (s16)h64_load_be16(samples + ip * 4); r0 = (s16)h64_load_be16(samples + ip * 4 + 2); }
        l1 = (s16)h64_load_be16(samples + (ip + 1) * 4);
        r1 = (s16)h64_load_be16(samples + (ip + 1) * 4 + 2);
        out[k * 2] = (s16)(l0 + (l1 - l0) * f);
        out[k * 2 + 1] = (s16)(r0 + (r1 - r0) * f);
        k++;
        pos += step;
    }
    s_ac.frac = pos - last;
    if (s_ac.frac < 0) s_ac.frac = 0;
    i = n - 1;
    s_ac.prevL = (s16)h64_load_be16(samples + i * 4);
    s_ac.prevR = (s16)h64_load_be16(samples + i * 4 + 2);
    plat_audio_push(out, (int)k);
}

// ---------------------------------------------------------------- controller

static H64PadMap s_padMap;
static int s_padPort[4];        // controller PS3 per ogni porta N64 (-1: nessuno)
static volatile int s_inputBlocked;

static void padmap_setup(void)
{
    h64_padmap_default(&s_padMap);
    // anche R2 fa da Z (comodo con la mano destra)
    s_padMap.src[H64_N64_Z] |= 1u << H64_SRC_RT;
    if (g_cfg.padmap == PADMAP_CBUTTONS) {
        s_padMap.src[H64_N64_CUP] |= 1u << H64_SRC_Y;       // Triangolo
        s_padMap.src[H64_N64_CRIGHT] |= 1u << H64_SRC_B;    // Cerchio
        s_padMap.src[H64_N64_CDOWN] |= 1u << H64_SRC_RTHUMB;
        s_padMap.src[H64_N64_CLEFT] |= 1u << H64_SRC_LTHUMB;
    }
}

static s16 axis(int v, int invert)
{
    int x = v * 258;
    if (invert) x = -x;
    if (x > 32767) x = 32767;
    if (x < -32768) x = -32768;
    return (s16)x;
}

static void to_input(const plat_pad_t *p, H64PadInput *in)
{
    u32 b = p->buttons;
    memset(in, 0, sizeof(*in));
    if (b & PAD_UP) in->buttons |= H64_XB_DPAD_UP;
    if (b & PAD_DOWN) in->buttons |= H64_XB_DPAD_DOWN;
    if (b & PAD_LEFT) in->buttons |= H64_XB_DPAD_LEFT;
    if (b & PAD_RIGHT) in->buttons |= H64_XB_DPAD_RIGHT;
    if (b & PAD_START) in->buttons |= H64_XB_START;
    if (b & PAD_L3) in->buttons |= H64_XB_LEFT_THUMB;
    if (b & PAD_R3) in->buttons |= H64_XB_RIGHT_THUMB;
    if (b & PAD_L1) in->buttons |= H64_XB_LEFT_SHOULDER;
    if (b & PAD_R1) in->buttons |= H64_XB_RIGHT_SHOULDER;
    if (b & PAD_CROSS) in->buttons |= H64_XB_A;
    if (b & PAD_CIRCLE) in->buttons |= H64_XB_B;
    if (b & PAD_SQUARE) in->buttons |= H64_XB_X;
    if (b & PAD_TRIANGLE) in->buttons |= H64_XB_Y;
    in->lt = (b & PAD_L2) ? 255 : 0;
    in->rt = (b & PAD_R2) ? 255 : 0;
    in->lx = axis(p->lx, 0);
    in->ly = axis(p->ly, 1);   // sul PS3 la y cresce verso il basso
    in->rx = axis(p->rx, 0);
    in->ry = axis(p->ry, 1);
}

static void assign_ports(H64System *sys)
{
    int n = 0;
    for (int i = 0; i < 4; i++) s_padPort[i] = -1;
    for (int port = 0; port < 7 && n < 4; port++) {
        plat_pad_t p;
        if (plat_pad_read(port, &p)) s_padPort[n++] = port;
    }
    if (n == 0) s_padPort[0] = 0, n = 1;
    sys->padMask = (1u << n) - 1u;
}

static void pad_hook(H64System *sys)
{
    for (int i = 0; i < 4; i++) {
        H64Pad *out = &sys->pad[i];
        plat_pad_t p;
        if (s_padPort[i] < 0 || s_inputBlocked || !plat_pad_read(s_padPort[i], &p)) {
            out->buttons = 0;
            out->x = out->y = 0;
            continue;
        }
        H64PadInput in;
        to_input(&p, &in);
        h64_padmap_apply(&s_padMap, &in, out);
    }
}

// ---------------------------------------------------------------- percorsi

struct Session
{
    H64System *sys;
    char title[64];
    char folder[64];
    char saveDir[600];    // con la barra finale
    char stateDir[600];
    u8 *rgb;
    std::vector<u32> lastFrame;
    int lastW, lastH;
    int slot;
};

static void state_path(Session *s, int slot, char *out, size_t n)
{
    char name[32];
    str_printf(name, sizeof(name), "slot%d.st", slot);
    path_join(out, n, s->stateDir, name);
}

static void store_saves(Session *s)
{
    if (!s->sys || !s->sys->save) return;
    if (!s->sys->save->used) return;
    plat_mkdirs(s->saveDir);
    int r = h64_save_store(s->sys->save, s->saveDir);
    if (r < 0) H64_ERROR("[ps3] cannot write the saves to %s", s->saveDir);
}

static int make_quiet(H64System *sys)
{
    for (int i = 0; i < 200 && !h64_state_quiet(sys); i++) h64_system_run_cycles(sys, 5000);
    h64_hle_async_wait(sys);
    return h64_state_quiet(sys);
}

static int save_state(Session *s, int slot)
{
    std::vector<u8> data;
    char p[700];
    if (!make_quiet(s->sys) || h64_state_save(s->sys, &data) != 0) return -1;
    plat_mkdirs(s->stateDir);
    state_path(s, slot, p, sizeof(p));
    return file_write_atomic(p, (const char *)&data[0], data.size());
}

static int load_state(Session *s, int slot)
{
    char p[700];
    size_t len;
    state_path(s, slot, p, sizeof(p));
    char *data = file_read_all(p, &len, 64u << 20);
    if (!data) return -1;
    h64_hle_async_wait(s->sys);
    int r = h64_state_load(s->sys, (const u8 *)data, (u32)len);
    free(data);
    if (r == 0) {
        s->sys->cpu.cpi = h64_game_cpi(s->sys->rom.gameCode, (u32)g_cfg.cpi);
        if (s->sys->jit) h64_jit_reset(s->sys);
    }
    return r;
}

// ---------------------------------------------------------------- video

static void dest_rect(int w, int h, int *x, int *y, int *dw, int *dh)
{
    if (g_cfg.aspect == ASPECT_FULL) { *x = 0; *y = 0; *dw = SCREEN_W; *dh = SCREEN_H; return; }
    int H = SCREEN_H, W = SCREEN_H * 4 / 3;
    if (g_cfg.aspect == ASPECT_INTEGER && h > 0) {
        int lines = h <= 300 ? h : h / 2;   // 480i/576i: due righe per riga del televisore
        int k = SCREEN_H / lines;
        if (k < 1) k = 1;
        H = lines * k;
        W = H * 4 / 3;
    }
    *dw = W;
    *dh = H;
    *x = (SCREEN_W - W) / 2;
    *y = (SCREEN_H - H) / 2;
}

// Testo sopra al gioco: disegnato alla scala dello schermo e riportato in quella del fotogramma,
// così dopo l'ingrandimento della GPU ha le proporzioni giuste.
static uint32_t s_osdPx[420 * 44];

static void draw_osd(u32 *dst, int w, int h, int dw, int dh, const char *text, int right)
{
    fb_t tmp;
    tmp.w = 420;
    tmp.h = 44;
    tmp.px = s_osdPx;
    for (int i = 0; i < tmp.w * tmp.h; i++) s_osdPx[i] = 0xFF000000u;   // "vuoto"
    fb_t *prev = gfx_target();
    gfx_begin(&tmp);
    int tw = gfx_text_w(FONT_MEDIUM, text) + 20;
    if (tw > tmp.w) tw = tmp.w;
    gfx_rect(0, 0, tw, 36, 0x101012);
    gfx_text(FONT_MEDIUM, 10, 6, text, 0xF2F2F4, 255);
    if (prev) gfx_begin(prev);
    // area nel fotogramma
    int sw = tw * w / dw, sh = 36 * h / dh;
    int ox = right ? w - sw - 4 : 4;
    int oy = 4;
    if (sw <= 0 || sh <= 0 || ox < 0) return;
    for (int y = 0; y < sh && oy + y < h; y++) {
        int ty = y * dh / h;
        if (ty >= tmp.h) break;
        u32 *row = dst + (oy + y) * GAME_MAX_W;
        for (int x = 0; x < sw && ox + x < w; x++) {
            int tx = x * dw / w;
            if (tx >= tmp.w) break;
            u32 c = s_osdPx[ty * tmp.w + tx];
            if (c & 0xFF000000u) continue;
            if (c == 0x101012) row[ox + x] = (row[ox + x] >> 2) & 0x3F3F3F;   // fondo: gioco scurito
            else row[ox + x] = c;                                             // testo
        }
    }
}

static void rgb_to_frame(const u8 *rgb, int w, int h, u32 *dst)
{
    for (int y = 0; y < h; y++) {
        const u8 *s = rgb + (size_t)y * w * 3;
        u32 *d = dst + (size_t)y * GAME_MAX_W;
        for (int x = 0; x < w; x++, s += 3) d[x] = ((u32)s[0] << 16) | ((u32)s[1] << 8) | s[2];
    }
}

// ---------------------------------------------------------------- pausa

static void fill_pause_info(Session *s, pause_info_t *pi)
{
    memset(pi, 0, sizeof(*pi));
    pi->frame = s->lastFrame.empty() ? NULL : &s->lastFrame[0];
    pi->frame_w = s->lastW;
    pi->frame_h = s->lastH;
    pi->frame_pitch = s->lastW;
    pi->title = s->title;
    pi->cpu = s->sys->jit ? L("Ricompilatore", "Recompiler") : L("Interprete", "Interpreter");
    pi->slot = s->slot;
    for (int i = 0; i < 10; i++) {
        char p[700];
        state_path(s, i, p, sizeof(p));
        pi->slot_used[i] = plat_exists(p);
    }
}

// ---------------------------------------------------------------- renderer GPU (quello della 360)

static IDirect3DDevice9 *s_dev;
static int s_devTried;

// Scritte sopra al gioco (velocità, messaggi): una piccola texture disegnata sul back buffer
struct Osd
{
    IDirect3DTexture9 *tex;
    IDirect3DPixelShader9 *ps;
    IDirect3DVertexShader9 *vs;
    IDirect3DVertexDeclaration9 *decl;
    char shown[2][96];
    int w[2];
};
static Osd s_osd;
#define OSD_W 512
#define OSD_H 48

struct OsdVtx { float x, y, z, w, c[4], u0, v0, u1, v1; };

static void osd_render_line(int slot, const char *text)
{
    D3DLOCKED_RECT lr;
    static uint32_t px[OSD_W * OSD_H];
    if (!strcmp(s_osd.shown[slot], text)) return;
    str_copy(s_osd.shown[slot], text, sizeof(s_osd.shown[slot]));
    fb_t fb;
    fb.w = OSD_W;
    fb.h = OSD_H;
    fb.px = px;
    fb_t *prev = gfx_target();
    gfx_begin(&fb);
    for (int i = 0; i < OSD_W * OSD_H; i++) px[i] = 0x101012;
    int tw = gfx_text_w(FONT_MEDIUM, text) + 24;
    if (tw > OSD_W) tw = OSD_W;
    gfx_text(FONT_MEDIUM, 12, 10, text, 0xF2F2F4, 255);
    if (prev) gfx_begin(prev);
    s_osd.w[slot] = tw;
    if (!s_osd.tex || FAILED(s_osd.tex->LockRect(0, &lr, NULL, 0))) return;
    for (int y = 0; y < OSD_H / 2; y++) {
        uint32_t *row = (uint32_t *)((u8 *)lr.pBits + (slot * (OSD_H / 2) + y) * lr.Pitch);
        const uint32_t *src = px + (y + 6) * OSD_W;
        for (int x = 0; x < OSD_W; x++) row[x] = (x < tw ? 0xC8000000u : 0) | (src[x] & 0xFFFFFF);
    }
    s_osd.tex->UnlockRect(0);
}

static void osd_draw(IDirect3DDevice9 *dev, int slot, float x, float y)
{
    IDirect3DSurface9 *bb = NULL;
    dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    float W = (float)(bb ? bb->width : 1280), H = (float)(bb ? bb->height : 720);
    float sx = W / 1280.0f, sy = H / 720.0f;
    float w = (float)s_osd.w[slot], h = OSD_H / 2.0f;
    float u1 = w / OSD_W, v0 = slot * 0.5f, v1 = v0 + 0.5f;
    OsdVtx q[4];
    for (int i = 0; i < 4; i++) {
        q[i].x = (x + ((i & 1) ? w : 0)) * sx;
        q[i].y = (y + ((i & 2) ? h : 0)) * sy;
        q[i].z = 0;
        q[i].w = 1;
        q[i].c[0] = q[i].c[1] = q[i].c[2] = q[i].c[3] = 1.0f;
        q[i].u0 = (i & 1) ? u1 : 0.0f;
        q[i].v0 = (i & 2) ? v1 : v0;
        q[i].u1 = q[i].v1 = 0;
    }
    float c0[4] = { 2.0f / W, -2.0f / H, 0, 0 };
    dev->SetVertexShaderConstantF(0, c0, 1);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(OsdVtx));
}

static char s_fpsText[64];

static void osd_overlay(void *user, IDirect3DDevice9 *dev)
{
    (void)user;
    const char *toast = ui_toast_text(plat_ticks_ms());
    int fps = g_cfg.show_fps && s_fpsText[0];
    if (!fps && !toast) return;
    if (!s_osd.tex) {
        static const D3DVERTEXELEMENT9 decl[] = {
            { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
            { 0, 16, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0 },
            { 0, 32, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
            D3DDECL_END()
        };
        if (FAILED(dev->CreateTexture(OSD_W, OSD_H, 1, 0, D3DFMT_LIN_A8R8G8B8, D3DPOOL_DEFAULT, &s_osd.tex, NULL))) s_osd.tex = NULL;
        s_osd.ps = d3dps3_pixel_shader(dev, PS3PS_COPY, 0);
        s_osd.vs = d3dps3_vertex_shader(dev);
        dev->CreateVertexDeclaration(decl, &s_osd.decl);
        s_osd.shown[0][0] = s_osd.shown[1][0] = 1;   // da disegnare
        if (!s_osd.tex || !s_osd.ps || !s_osd.vs) return;
    }
    if (fps) osd_render_line(0, s_fpsText);
    if (toast) osd_render_line(1, toast);
    dev->SetVertexDeclaration(s_osd.decl);
    dev->SetVertexShader(s_osd.vs);
    dev->SetPixelShader(s_osd.ps);
    dev->SetTexture(0, s_osd.tex);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    if (fps) osd_draw(dev, 0, 24, 20);
    if (toast) osd_draw(dev, 1, 1280 - 24 - (float)s_osd.w[1], 20);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
}

static void gpu_options(H64Renderer *r)
{
    static const unsigned res[3][2] = { { 320, 240 }, { 640, 480 }, { 960, 720 } };
    H64XenosOptions o;
    memset(&o, 0, sizeof(o));
    o.resW = res[g_cfg.gpu_res][0];
    o.resH = res[g_cfg.gpu_res][1];
    o.texFilter = g_cfg.tex_filter;
    o.smooth = g_cfg.fxaa;
    o.screen = g_cfg.screen_fx;
    o.aspect = g_cfg.aspect == ASPECT_WIDE ? 1 : g_cfg.aspect == ASPECT_FULL ? 2 : 0;
    o.brightPower = 1.0f;
    o.vsync = 1;
    o.hiTex = 1;
    o.zoom = 100;
    h64_xenos_set_options(r, &o);
}

// ---------------------------------------------------------------- misure

static u64 prof_clock(void) { return plat_ticks_us(); }

struct Perf
{
    u64 t0, run, vi, present, frames, drawn;
    u64 prof0[H64_PROF_COUNT];
};

static void perf_reset(Perf *p, H64System *sys)
{
    p->t0 = plat_ticks_us();
    p->run = p->vi = p->present = p->frames = p->drawn = 0;
    memcpy(p->prof0, sys->prof, sizeof(p->prof0));
}

// Una riga nel registro ogni 10 secondi: dove va il tempo di un fotogramma (ms)
static void perf_log(Perf *p, H64System *sys)
{
    u64 now = plat_ticks_us();
    if (now - p->t0 < 10000000ull || !p->frames) return;
    double f = (double)p->frames;
    H64_INFO("[perf] %.1f fps emulated, %.1f drawn | per frame: cpu+rsp %.2f ms (gfx hle %.2f, render %.2f, audio hle %.2f, "
             "wait gfx %.2f), vi %.2f, present %.2f%s",
             f * 1e6 / (double)(now - p->t0), p->drawn * 1e6 / (double)(now - p->t0), p->run / f / 1000.0,
             (sys->prof[H64_PROF_GFX_HLE] - p->prof0[H64_PROF_GFX_HLE]) / f / 1000.0,
             (sys->prof[H64_PROF_RENDER] - p->prof0[H64_PROF_RENDER]) / f / 1000.0,
             (sys->prof[H64_PROF_AUDIO_HLE] - p->prof0[H64_PROF_AUDIO_HLE]) / f / 1000.0,
             (sys->prof[H64_PROF_ASYNC_WAIT] - p->prof0[H64_PROF_ASYNC_WAIT]) / f / 1000.0,
             p->vi / (p->drawn ? (double)p->drawn : 1.0) / 1000.0, p->present / (p->drawn ? (double)p->drawn : 1.0) / 1000.0,
             sys->jit ? " [jit]" : "");
    perf_reset(p, sys);
}

// ---------------------------------------------------------------- partita

int emu_run(const char *path, char *err, size_t errLen)
{
    Session S;
    u32 romSize = 0;
    err[0] = 0;
    S.sys = NULL;
    S.rgb = NULL;
    S.lastW = S.lastH = 0;
    S.slot = 0;

    ui_busy(L("Caricamento della ROM...", "Loading the ROM..."));
    u8 *rom = load_rom(path, &romSize, err, errLen);
    if (!rom) return -1;
    H64System *sys = (H64System *)calloc(1, sizeof(H64System));
    if (!sys) { free(rom); str_copy(err, L("Memoria insufficiente.", "Not enough memory."), errLen); return -1; }
    if (h64_system_init(sys, rom, romSize, NULL) != 0) {
        free(rom);
        free(sys);
        str_copy(err, L("Il file non è una ROM del Nintendo 64.", "The file is not a Nintendo 64 ROM."), errLen);
        return -1;
    }
    free(rom);
    S.sys = sys;
    str_copy(S.title, sys->rom.name[0] ? sys->rom.name : path_basename(path), sizeof(S.title));
    h64_save_folder_name(&sys->rom, S.folder, sizeof(S.folder));
    {
        char base[600];
        path_join(base, sizeof(base), plat_data_dir(), "saves");
        path_join(S.saveDir, sizeof(S.saveDir), base, S.folder);
        str_cat(S.saveDir, "/", sizeof(S.saveDir));
        path_join(base, sizeof(base), plat_data_dir(), "states");
        path_join(S.stateDir, sizeof(S.stateDir), base, S.folder);
    }
    H64_INFO("[ps3] %s: \"%s\" %s, %s, saves in %s", path, sys->rom.name, sys->rom.gameCode,
             h64_rom_tv_type(&sys->rom) == 0 ? "PAL" : "NTSC", S.saveDir);
    h64_save_load(sys->save, S.saveDir);

    // CPU: ricompilatore se possibile
    int useJit = 0;
    char guard[1024];
    guard_path(guard, sizeof(guard));
#if H64_JIT_CAN_RUN
    if (g_cfg.cpu == CPU_AUTO && !s_jitCrashed) {
        if (!s_execTried) {
            s_execTried = 1;
            if (plat_exec_alloc(&s_execSize, &s_execMem, &s_execWhy) != 0) s_execMem = NULL;
            H64_INFO("[ps3] executable memory: %s", s_execWhy);
        }
        if (s_execMem && h64_jit_init(sys, s_execMem, s_execSize, plat_flush_icache) == 0) {
            useJit = 1;
            sys->jit->fastFpu = 1;
            sys->cpu.fpuNoTraps = 1;
            h64_jit_reset(sys);
        }
    }
#endif
    if (useJit)
        str_copy(s_cpuStatus, L("Ricompilatore MIPS -> PowerPC attivo", "MIPS -> PowerPC recompiler active"), sizeof(s_cpuStatus));
    else if (g_cfg.cpu == CPU_INTERP)
        str_copy(s_cpuStatus, L("Interprete (scelto nelle impostazioni)", "Interpreter (chosen in the settings)"), sizeof(s_cpuStatus));
    else if (s_jitCrashed)
        str_copy(s_cpuStatus, L("Interprete: la sessione precedente col ricompilatore si è chiusa male",
                                "Interpreter: the previous session with the recompiler crashed"), sizeof(s_cpuStatus));
    else
        str_printf(s_cpuStatus, sizeof(s_cpuStatus), "%s (%s)", L("Interprete", "Interpreter"), s_execWhy[0] ? s_execWhy : "-");
    H64_INFO("[ps3] cpu: %s", s_cpuStatus);

    sys->cpu.cpi = h64_game_cpi(sys->rom.gameCode, (u32)g_cfg.cpi);
    sys->options.hleGfx = 1;
    sys->options.hleAudio = 1;
    sys->options.idleSkip = 1;
    h64_apply_game_profile(sys);
    sys->rumblePaks = (g_cfg.rumble && h64_rom_rumble(&sys->rom)) ? 0xFu : 0;
    padmap_setup();
    plat_buttons();
    assign_ports(sys);
    sys->padHook = pad_hook;
    sys->aiSink = ai_sink;
    sys->aiUser = NULL;
    H64Renderer *gpu = NULL;
    if (g_cfg.renderer == 0) {
        if (!s_dev && !s_devTried) {
            s_devTried = 1;
            s_dev = d3dps3_create_device();
            H64_INFO("[ps3] GPU device: %s", s_dev ? "ok" : "not available");
        }
        if (s_dev) gpu = h64_xenos_create(sys, s_dev);
        if (gpu) {
            d3dps3_refresh_backbuffer(s_dev);
            sys->renderer = gpu;
            gpu_options(gpu);
            h64_xenos_set_overlay(gpu, osd_overlay, NULL);
            H64_INFO("[ps3] renderer: GPU (LAIKA 64 Xenos renderer on the RSX)");
        } else {
            H64_WARN("[ps3] GPU renderer not available: software RDP");
        }
    }
    if (!gpu) workers_attach(sys);
    memset(&s_ac, 0, sizeof(s_ac));
    s_mute = 0;
    s_inputBlocked = 0;
    if (g_cfg.audio) plat_audio_open();

    S.rgb = (u8 *)malloc(640 * 576 * 3);
    S.lastFrame.resize(1376 * 848);   // anche il fotogramma del renderer GPU (fino alla sua risoluzione interna)
    if (!S.rgb) {
        workers_detach(sys);
        h64_system_free(sys);
        free(sys);
        str_copy(err, L("Memoria insufficiente.", "Not enough memory."), errLen);
        return -1;
    }
    if (useJit) file_write_atomic(guard, "1", 1);

    double fps = sys->vi.frameCycles ? N64_CLOCK / (double)sys->vi.frameCycles : 60.0;
    if (fps < 45 || fps > 65) fps = h64_rom_tv_type(&sys->rom) == 0 ? 50.0 : 60.0;
    u64 frameUs = (u64)(1000000.0 / fps);
    u64 next = plat_ticks_us();
    int skipped = 0, skipCount = 0, turbo = 0, quitApp = 0;
    u64 dirtySince = 0;
    u32 prevButtons = 0, selectCombo = 0;
    int selectHeld = 0;
    u64 fpsT0 = plat_ticks_ms();
    int fpsFrames = 0, fpsDrawn = 0;
    char fpsText[64] = "";
    int result = 0;

    Perf perf;
    sys->profClock = prof_clock;
    perf_reset(&perf, sys);
    plat_game_begin();
    for (;;) {
        u32 btn = plat_buttons();
        if (plat_should_exit()) { quitApp = 1; break; }

        // SELECT: tenuto con un altro tasto = scorciatoia, rilasciato da solo = menu di pausa
        int openMenu = 0;
        if (btn & BTN_SELECT) {
            if (!selectHeld) { selectHeld = 1; selectCombo = 0; }
            u32 pressed = btn & ~prevButtons;
            if (pressed & BTN_R1) {
                selectCombo = 1;
                ui_set_toast(save_state(&S, S.slot) == 0 ? L("Stato salvato", "State saved") : L("Salvataggio stato non riuscito", "Could not save the state"));
            }
            if (pressed & BTN_L1) {
                selectCombo = 1;
                ui_set_toast(load_state(&S, S.slot) == 0 ? L("Stato caricato", "State loaded") : L("Nessuno stato in questo slot", "No state in this slot"));
                plat_audio_clear();
            }
            if (pressed & BTN_R2) {
                selectCombo = 1;
                turbo = !turbo;
                ui_set_toast(turbo ? L("Avanti veloce: sì", "Fast forward: on") : L("Avanti veloce: no", "Fast forward: off"));
            }
            if (pressed & BTN_L2) {
                selectCombo = 1;
                g_cfg.show_fps = !g_cfg.show_fps;
            }
            if (pressed & (BTN_UP | BTN_DOWN)) {
                selectCombo = 1;
                S.slot = (S.slot + ((pressed & BTN_UP) ? 1 : 9)) % 10;
                char t[48];
                str_printf(t, sizeof(t), "%s %d", L("Slot stato", "State slot"), S.slot);
                ui_set_toast(t);
            }
            s_inputBlocked = 1;
        } else {
            if (selectHeld && !selectCombo) openMenu = 1;
            selectHeld = 0;
            s_inputBlocked = 0;
        }
        prevButtons = btn;

        if (openMenu) {
            h64_hle_async_wait(sys);
            store_saves(&S);
            if (gpu) {
                int gw = 0, gh = 0;
                u8 *px = h64_xenos_grab_frame(gpu, &gw, &gh);
                if (px && gw > 0 && gh > 0 && (size_t)(gw * gh) <= S.lastFrame.size()) {
                    for (int i = 0; i < gw * gh; i++)
                        S.lastFrame[i] = ((u32)px[i * 4] << 16) | ((u32)px[i * 4 + 1] << 8) | px[i * 4 + 2];
                    S.lastW = gw;
                    S.lastH = gh;
                }
                s_dev->BlockUntilIdle();
            }
            plat_game_end();
            plat_audio_clear();
            pause_info_t pi;
            fill_pause_info(&S, &pi);
            int act;
            for (;;) {
                act = ui_pause_menu(&pi);
                S.slot = pi.slot;
                if (act == PAUSE_SAVE) {
                    ui_busy(L("Salvataggio dello stato...", "Saving the state..."));
                    int ok = save_state(&S, S.slot) == 0;
                    ui_set_toast(ok ? L("Stato salvato", "State saved") : L("Salvataggio stato non riuscito", "Could not save the state"));
                    break;
                }
                if (act == PAUSE_LOAD) {
                    ui_busy(L("Caricamento dello stato...", "Loading the state..."));
                    if (load_state(&S, S.slot) == 0) { ui_set_toast(L("Stato caricato", "State loaded")); break; }
                    ui_message(L("Stato", "State"), L("Nessuno stato valido in questo slot.", "No valid state in this slot."));
                    fill_pause_info(&S, &pi);
                    continue;
                }
                break;
            }
            if (act == PAUSE_RESET) {
                h64_hle_async_wait(sys);
                store_saves(&S);
                h64_system_reset(sys);
                if (sys->jit) h64_jit_reset(sys);
                ui_set_toast(L("Console riavviata", "Console reset"));
            }
            if (act == PAUSE_EXIT) break;
            if (act == PAUSE_QUIT_APP) { quitApp = 1; break; }
            // impostazioni cambiate nel menu
            sys->rumblePaks = (g_cfg.rumble && h64_rom_rumble(&sys->rom)) ? 0xFu : 0;
            padmap_setup();
            if (g_cfg.audio) plat_audio_open();
            plat_buttons();
            assign_ports(sys);
            if (gpu) {
                gpu_options(gpu);
                d3dps3_refresh_backbuffer(s_dev);
            }
            plat_game_begin();
            prevButtons = plat_buttons();
            next = plat_ticks_us();
            perf_reset(&perf, sys);
            continue;
        }

        // frame skip: automatico se siamo in ritardo, oppure fisso
        int render = 1;
        if (turbo) render = (skipCount % 4) == 0;
        else if (g_cfg.frameskip > 0) render = (skipCount % (g_cfg.frameskip + 1)) == 0;
        else if (g_cfg.frameskip < 0 && skipped < 3 && plat_ticks_us() > next + frameUs) render = 0;
        skipCount++;

        u64 tRun = plat_ticks_us();
        h64_system_run_cycles(sys, sys->vi.frameCycles);
        perf.run += plat_ticks_us() - tRun;
        perf.frames++;
        fpsFrames++;

        // salvataggi della cartuccia: scritti quando il gioco smette di scrivere per un attimo
        if (sys->save && sys->save->dirty) {
            u64 now = plat_ticks_ms();
            if (!dirtySince) dirtySince = now;
            else if (now - dirtySince > 1500) { h64_hle_async_wait(sys); store_saves(&S); dirtySince = 0; }
        }

        // vibrazione
        for (int i = 0; i < 4; i++) {
            if (s_padPort[i] < 0) continue;
            int on = g_cfg.rumble && (sys->rumbleMotor[i] || sys->rumblePulse[i]);
            sys->rumblePulse[i] = 0;
            plat_pad_rumble(s_padPort[i], on);
        }

        if (render && gpu) {
            u64 tPr = plat_ticks_us();
            str_copy(s_fpsText, fpsText, sizeof(s_fpsText));
            h64_xenos_present(gpu);
            perf.present += plat_ticks_us() - tPr;
            perf.drawn++;
            fpsDrawn++;
            skipped = 0;
        } else if (render) {
            int w = 0, h = 0;
            h64_hle_async_wait(sys);
            u64 tVi = plat_ticks_us();
            int r = g_cfg.vi_full ? h64_vi_render(sys, S.rgb, 640, 576, &w, &h) : h64_vi_capture(sys, S.rgb, 640, 576, &w, &h);
            if (r == 0 && w > 0 && h > 0 && w <= GAME_MAX_W && h <= GAME_MAX_H) {
                u32 *dst = plat_game_buffer();
                rgb_to_frame(S.rgb, w, h, dst);
                int x, y, dw, dh;
                dest_rect(w, h, &x, &y, &dw, &dh);
                // copia per lo sfondo del menu di pausa (prima delle scritte)
                for (int yy = 0; yy < h; yy++) memcpy(&S.lastFrame[(size_t)yy * w], dst + (size_t)yy * GAME_MAX_W, w * 4);
                S.lastW = w;
                S.lastH = h;
                if (g_cfg.show_fps && fpsText[0]) draw_osd(dst, w, h, dw, dh, fpsText, 0);
                const char *toast = ui_toast_text(plat_ticks_ms());
                if (toast) draw_osd(dst, w, h, dw, dh, toast, 1);
                u64 tPr = plat_ticks_us();
                perf.vi += tPr - tVi;
                plat_game_present(w, h, x, y, dw, dh, g_cfg.smooth, 1);
                perf.present += plat_ticks_us() - tPr;
                perf.drawn++;
                fpsDrawn++;
            } else {
                plat_poll_events();
            }
            skipped = 0;
        } else {
            skipped++;
            plat_poll_events();
        }

        perf_log(&perf, sys);
        // contatore
        u64 nowMs = plat_ticks_ms();
        if (nowMs - fpsT0 >= 1000) {
            double sec = (nowMs - fpsT0) / 1000.0;
            str_printf(fpsText, sizeof(fpsText), "%d%%  %.0f/%.0f fps%s", (int)(fpsFrames / sec * 100.0 / fps + 0.5),
                       fpsDrawn / sec, fps, sys->jit ? "  JIT" : "");
            fpsT0 = nowMs;
            fpsFrames = fpsDrawn = 0;
        }

        // ritmo: un fotogramma N64 ogni 1/fps secondi (niente attese in avanti veloce)
        s_mute = turbo;
        if (turbo) { next = plat_ticks_us(); continue; }
        next += frameUs;
        u64 now = plat_ticks_us();
        if (now < next) {
            plat_sleep_us((int)(next - now));
        } else if (now > next + 200000) {
            next = now;   // troppo indietro: non si recupera
        }
        // se l'audio ha accumulato troppo (emulazione più veloce del previsto) si aspetta la coda
        if (g_cfg.audio) {
            int guardMs = 0;
            while (plat_audio_queued() > AUDIO_RATE / 6 && guardMs < 100) { plat_sleep_ms(2); guardMs += 2; }
        }
    }

    // fine partita
    h64_hle_async_wait(sys);
    store_saves(&S);
    plat_game_end();
    for (int i = 0; i < 4; i++) if (s_padPort[i] >= 0) plat_pad_rumble(s_padPort[i], 0);
    plat_audio_close();
    workers_detach(sys);
    if (gpu) {
        s_dev->BlockUntilIdle();
        h64_xenos_free(gpu);
        sys->renderer = NULL;
        if (s_osd.tex) { s_osd.tex->Release(); s_osd.tex = NULL; }
        if (s_osd.ps) { s_osd.ps->Release(); s_osd.ps = NULL; }
        if (s_osd.vs) { s_osd.vs->Release(); s_osd.vs = NULL; }
        if (s_osd.decl) { s_osd.decl->Release(); s_osd.decl = NULL; }
        d3dps3_refresh_backbuffer(s_dev);
    }
    h64_system_free(sys);
    free(sys);
    free(S.rgb);
    if (useJit) plat_unlink(guard);
    if (quitApp) plat_request_exit();
    return result;
}
