/* Implementazione PS3 (PSL1GHT) del livello di piattaforma di LAIKA 64:
 * video RSX (interfaccia via CPU, gioco scalato dal motore 2D della GPU), controller con
 * levette e vibrazione, audio a 48 kHz, thread lv2, file system, memoria eseguibile (PS3MAPI). */
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>

#include <ppu-types.h>
#include <ppu-lv2.h>
#include <rsx/rsx.h>
#include <sysutil/video.h>
#include <sysutil/sysutil.h>
#include <sysmodule/sysmodule.h>
#include <io/pad.h>
#include <audio/audio.h>
#include <sys/event_queue.h>
#include <sys/thread.h>
#include <sys/mutex.h>
#include <sys/sem.h>
#include <sys/file.h>
#include <sys/process.h>
#include <sys/systime.h>
#include <lv2/systime.h>
#include <lv2/thread.h>

#define APP_ID "LAIK00064"
#define CB_SIZE 0x100000
#define HOST_SIZE (64 * 1024 * 1024)
#define HEAP_START (8 * 1024 * 1024)   /* da qui: memoria principale per il renderer GPU */
#define GAME_BUF_OFFSET (2 * 1024 * 1024)
#define GAME_BUF_BYTES (GAME_MAX_W * GAME_MAX_H * 4)
#define LABEL_INDEX 255

static gcmContextData *ctx;
static void *host_addr;
static u32 *rsx_buf[2];
static u32 rsx_off[2];
static int cur_buf;
static int disp_w, disp_h, disp_hz = 60;
static fb_t back;
static int *xmap;
static volatile int exit_req;
static int enter_circle;
static u32 label_val = 1;
static uint32_t *game_src[2];
static u32 game_off[2];
static int game_cur;
static int game_rect[4] = { -1, -1, -1, -1 };

/* ---------------- video ---------------- */

static void wait_finish(void)
{
    rsxSetWriteBackendLabel(ctx, LABEL_INDEX, label_val);
    rsxFlushBuffer(ctx);
    while (*(vu32 *)gcmGetLabelAddress(LABEL_INDEX) != label_val) usleep(30);
    label_val++;
}

static void wait_rsx_idle(void)
{
    rsxSetWriteBackendLabel(ctx, LABEL_INDEX, label_val);
    rsxSetWaitLabel(ctx, LABEL_INDEX, label_val);
    label_val++;
    wait_finish();
}

static void do_flip(int id)
{
    if (gcmSetFlip(ctx, (u8)id) == 0) {
        rsxFlushBuffer(ctx);
        gcmSetWaitFlip(ctx);
    }
}

static void wait_flip(void)
{
    while (gcmGetFlipStatus() != 0) usleep(100);
    gcmResetFlipStatus();
}

static void sysutil_cb(u64 status, u64 param, void *usr)
{
    (void)param; (void)usr;
    if (status == SYSUTIL_EXIT_GAME) exit_req = 1;
}

static int video_init(void)
{
    host_addr = memalign(1024 * 1024, HOST_SIZE);
    if (!host_addr) return -1;
    if (rsxInit(&ctx, CB_SIZE, HOST_SIZE, host_addr) != 0 || !ctx) return -1;

    videoState state;
    if (videoGetState(VIDEO_PRIMARY, 0, &state) != 0) return -1;
    int res_id = state.displayMode.resolution;
    if (videoGetResolutionAvailability(VIDEO_PRIMARY, VIDEO_RESOLUTION_720, VIDEO_ASPECT_AUTO, 0) == 1)
        res_id = VIDEO_RESOLUTION_720;
    videoResolution res;
    if (videoGetResolution(res_id, &res) != 0) return -1;

    videoConfiguration vc;
    memset(&vc, 0, sizeof(vc));
    vc.resolution = (u8)res_id;
    vc.format = VIDEO_BUFFER_FORMAT_XRGB;
    vc.pitch = res.width * sizeof(u32);
    vc.aspect = VIDEO_ASPECT_AUTO;
    wait_rsx_idle();
    if (videoConfigure(VIDEO_PRIMARY, &vc, NULL, 0) != 0) {
        res_id = state.displayMode.resolution;
        videoGetResolution(res_id, &res);
        vc.resolution = (u8)res_id;
        vc.pitch = res.width * sizeof(u32);
        if (videoConfigure(VIDEO_PRIMARY, &vc, NULL, 0) != 0) return -1;
    }
    if (videoGetState(VIDEO_PRIMARY, 0, &state) == 0) {
        u16 r = state.displayMode.refreshRates;
        disp_hz = (r & VIDEO_REFRESH_50HZ) && !(r & (VIDEO_REFRESH_59_94HZ | VIDEO_REFRESH_60HZ)) ? 50 : 60;
    }
    gcmSetFlipMode(GCM_FLIP_VSYNC);

    disp_w = res.width;
    disp_h = res.height;
    for (int i = 0; i < 2; i++) {
        rsx_buf[i] = rsxMemalign(64, disp_w * disp_h * 4);
        if (!rsx_buf[i]) return -1;
        rsxAddressToOffset(rsx_buf[i], &rsx_off[i]);
        gcmSetDisplayBuffer(i, rsx_off[i], disp_w * 4, disp_w, disp_h);
        memset(rsx_buf[i], 0, disp_w * disp_h * 4);
    }
    /* fotogrammi del gioco: nella memoria principale già mappata per la GPU */
    for (int i = 0; i < 2; i++) {
        game_src[i] = (uint32_t *)((u8 *)host_addr + GAME_BUF_OFFSET + i * GAME_BUF_BYTES);
        rsxAddressToOffset(game_src[i], &game_off[i]);
        memset(game_src[i], 0, GAME_BUF_BYTES);
    }
    back.w = SCREEN_W;
    back.h = SCREEN_H;
    back.px = memalign(128, SCREEN_W * SCREEN_H * 4);
    if (!back.px) return -1;
    memset(back.px, 0, SCREEN_W * SCREEN_H * 4);
    if (disp_w != SCREEN_W || disp_h != SCREEN_H) {
        xmap = malloc(sizeof(int) * disp_w);
        for (int x = 0; x < disp_w; x++) xmap[x] = x * SCREEN_W / disp_w;
    }
    gcmResetFlipStatus();
    do_flip(1);
    cur_buf = 0;
    return 0;
}

fb_t *plat_backbuffer(void) { return &back; }
int plat_display_hz(void) { return disp_hz; }

void plat_present(void)
{
    sysUtilCheckCallback();
    wait_flip();
    u32 *dst = rsx_buf[cur_buf];
    if (!xmap) {
        memcpy(dst, back.px, SCREEN_W * SCREEN_H * 4);
    } else {
        for (int y = 0; y < disp_h; y++) {
            const uint32_t *src = back.px + (y * SCREEN_H / disp_h) * SCREEN_W;
            u32 *row = dst + y * disp_w;
            for (int x = 0; x < disp_w; x++) row[x] = src[xmap[x]];
        }
    }
    do_flip(cur_buf);
    cur_buf ^= 1;
}

static void clear_display_buffers(void)
{
    wait_rsx_idle();
    for (int i = 0; i < 2; i++) memset(rsx_buf[i], 0, disp_w * disp_h * 4);
}

void plat_game_begin(void)
{
    clear_display_buffers();
    game_rect[0] = game_rect[1] = game_rect[2] = game_rect[3] = -1;
    game_cur = 0;
}

uint32_t *plat_game_buffer(void) { return game_src[game_cur]; }

void plat_game_present(int w, int h, int x, int y, int dw, int dh, int smooth, int vsync)
{
    (void)vsync;
    sysUtilCheckCallback();
    if (w <= 0 || h <= 0 || w > GAME_MAX_W || h > GAME_MAX_H) return;
    /* coordinate 1280x720 -> risoluzione reale */
    int X = x * disp_w / SCREEN_W, Y = y * disp_h / SCREEN_H;
    int DW = dw * disp_w / SCREEN_W, DH = dh * disp_h / SCREEN_H;
    if (X < 0) X = 0;
    if (Y < 0) Y = 0;
    if (X + DW > disp_w) DW = disp_w - X;
    if (Y + DH > disp_h) DH = disp_h - Y;
    if (DW <= 0 || DH <= 0) return;
    if (game_rect[0] != X || game_rect[1] != Y || game_rect[2] != DW || game_rect[3] != DH) {
        /* il rettangolo è cambiato: niente resti dei fotogrammi precedenti ai bordi */
        clear_display_buffers();
        game_rect[0] = X; game_rect[1] = Y; game_rect[2] = DW; game_rect[3] = DH;
    }
    wait_flip();

    gcmTransferScale scale;
    gcmTransferSurface surf;
    memset(&scale, 0, sizeof(scale));
    memset(&surf, 0, sizeof(surf));
    rsxSetTransferScaleMode(ctx, GCM_TRANSFER_MAIN_TO_LOCAL, GCM_TRANSFER_SURFACE);
    scale.conversion = GCM_TRANSFER_CONVERSION_TRUNCATE;
    scale.format = GCM_TRANSFER_SCALE_FORMAT_X8R8G8B8;
    scale.operation = GCM_TRANSFER_OPERATION_SRCCOPY;
    scale.clipX = (s16)X;
    scale.clipY = (s16)Y;
    scale.clipW = (u16)DW;
    scale.clipH = (u16)DH;
    scale.outX = (s16)X;
    scale.outY = (s16)Y;
    scale.outW = (u16)DW;
    scale.outH = (u16)DH;
    scale.ratioX = rsxGetFixedSint32((float)w / (float)DW);
    scale.ratioY = rsxGetFixedSint32((float)h / (float)DH);
    scale.inW = (u16)w;
    scale.inH = (u16)h;
    scale.pitch = GAME_MAX_W * 4;
    scale.origin = GCM_TRANSFER_ORIGIN_CORNER;
    scale.interp = smooth ? GCM_TRANSFER_INTERPOLATOR_LINEAR : GCM_TRANSFER_INTERPOLATOR_NEAREST;
    scale.offset = game_off[game_cur];
    scale.inX = 0;
    scale.inY = 0;
    surf.format = GCM_TRANSFER_SURFACE_FORMAT_A8R8G8B8;
    surf.pitch = (u16)(disp_w * 4);
    surf.offset = rsx_off[cur_buf];
    rsxSetTransferScaleSurface(ctx, &scale, &surf);
    do_flip(cur_buf);
    cur_buf ^= 1;
    /* il prossimo fotogramma va nell'altro buffer: questo lo sta ancora leggendo la GPU */
    game_cur ^= 1;
}

void plat_game_end(void)
{
    wait_rsx_idle();
}

/* ---------------- RSX per il renderer GPU ---------------- */

void *plat_rsx_context(void) { return ctx; }

void plat_rsx_back(uint32_t *offset, uint32_t *pitch, int *w, int *h, void **cpu)
{
    *offset = rsx_off[cur_buf];
    *pitch = disp_w * 4;
    *w = disp_w;
    *h = disp_h;
    *cpu = rsx_buf[cur_buf];
}

void plat_rsx_flip(void)
{
    sysUtilCheckCallback();
    wait_flip();
    do_flip(cur_buf);
    cur_buf ^= 1;
}

/* allocatore semplice (primo blocco libero) per la memoria principale mappata dalla GPU */
typedef struct heap_blk { u32 start, size; int used; struct heap_blk *next; } heap_blk;
static heap_blk *heap;

static void heap_init(void)
{
    heap = (heap_blk *)malloc(sizeof(heap_blk));
    heap->start = HEAP_START;
    heap->size = HOST_SIZE - HEAP_START;
    heap->used = 0;
    heap->next = NULL;
}

void *plat_rsx_main_alloc(uint32_t size, uint32_t align, uint32_t *offset)
{
    if (!heap) heap_init();
    if (align < 128) align = 128;
    size = (size + 127) & ~127u;
    for (heap_blk *b = heap; b; b = b->next) {
        if (b->used) continue;
        u32 a = (b->start + align - 1) & ~(align - 1);
        if (a + size > b->start + b->size) continue;
        if (a > b->start) {
            /* il pezzo prima dell'allineamento resta libero in b; si usa il blocco nuovo */
            heap_blk *nb = (heap_blk *)malloc(sizeof(heap_blk));
            nb->start = a;
            nb->size = b->start + b->size - a;
            nb->used = 0;
            nb->next = b->next;
            b->size = a - b->start;
            b->next = nb;
            b = nb;
        }
        if (b->size > size) {
            heap_blk *rest = (heap_blk *)malloc(sizeof(heap_blk));
            rest->start = b->start + size;
            rest->size = b->size - size;
            rest->used = 0;
            rest->next = b->next;
            b->next = rest;
            b->size = size;
        }
        b->used = 1;
        void *p = (u8 *)host_addr + b->start;
        rsxAddressToOffset(p, offset);
        return p;
    }
    return NULL;
}

void plat_rsx_main_free(void *p)
{
    if (!p || !heap) return;
    u32 start = (u32)((u8 *)p - (u8 *)host_addr);
    for (heap_blk *b = heap; b; b = b->next) {
        if (b->start != start || !b->used) continue;
        b->used = 0;
        /* unisce i blocchi liberi vicini */
        for (heap_blk *c = heap; c; c = c->next)
            while (!c->used && c->next && !c->next->used && c->start + c->size == c->next->start) {
                heap_blk *n = c->next;
                c->size += n->size;
                c->next = n->next;
                free(n);
            }
        return;
    }
}

int plat_rsx_is_main(const void *p)
{
    return (const u8 *)p >= (const u8 *)host_addr && (const u8 *)p < (const u8 *)host_addr + HOST_SIZE;
}

/* ---------------- controller ---------------- */

static padData pad_raw[7];
static int pad_conn[7];
static u8 pad_motor[7];

static void pad_update(void)
{
    padInfo info;
    if (ioPadGetInfo(&info) != 0) return;
    for (int i = 0; i < 7; i++) {
        if (!info.status[i]) {
            if (pad_conn[i]) memset(&pad_raw[i], 0, sizeof(padData));
            pad_conn[i] = 0;
            continue;
        }
        padData d;
        if (ioPadGetData(i, &d) == 0 && d.len > 0) pad_raw[i] = d;
        if (!pad_conn[i]) {
            /* centro delle levette finché non arriva il primo dato */
            if (pad_raw[i].len == 0) {
                pad_raw[i].ANA_L_H = pad_raw[i].ANA_L_V = pad_raw[i].ANA_R_H = pad_raw[i].ANA_R_V = 128;
            }
        }
        pad_conn[i] = 1;
    }
}

static u32 pad_physical(const padData *d)
{
    u32 b = 0;
    if (d->BTN_UP) b |= PAD_UP;
    if (d->BTN_DOWN) b |= PAD_DOWN;
    if (d->BTN_LEFT) b |= PAD_LEFT;
    if (d->BTN_RIGHT) b |= PAD_RIGHT;
    if (d->BTN_CROSS) b |= PAD_CROSS;
    if (d->BTN_CIRCLE) b |= PAD_CIRCLE;
    if (d->BTN_SQUARE) b |= PAD_SQUARE;
    if (d->BTN_TRIANGLE) b |= PAD_TRIANGLE;
    if (d->BTN_L1) b |= PAD_L1;
    if (d->BTN_R1) b |= PAD_R1;
    if (d->BTN_L2) b |= PAD_L2;
    if (d->BTN_R2) b |= PAD_R2;
    if (d->BTN_START) b |= PAD_START;
    if (d->BTN_SELECT) b |= PAD_SELECT;
    if (d->BTN_L3) b |= PAD_L3;
    if (d->BTN_R3) b |= PAD_R3;
    return b;
}

static u32 map_ui(const padData *d)
{
    u32 p = pad_physical(d), b = 0;
    if (p & PAD_UP) b |= BTN_UP;
    if (p & PAD_DOWN) b |= BTN_DOWN;
    if (p & PAD_LEFT) b |= BTN_LEFT;
    if (p & PAD_RIGHT) b |= BTN_RIGHT;
    int cross = (p & PAD_CROSS) != 0, circle = (p & PAD_CIRCLE) != 0;
    if (enter_circle) { int t = cross; cross = circle; circle = t; }
    if (cross) b |= BTN_OK;
    if (circle) b |= BTN_BACK;
    if (p & PAD_SQUARE) b |= BTN_SQUARE;
    if (p & PAD_TRIANGLE) b |= BTN_TRIANGLE;
    if (p & PAD_L1) b |= BTN_L1;
    if (p & PAD_R1) b |= BTN_R1;
    if (p & PAD_L2) b |= BTN_L2;
    if (p & PAD_R2) b |= BTN_R2;
    if (p & PAD_START) b |= BTN_START;
    if (p & PAD_SELECT) b |= BTN_SELECT;
    if (p & PAD_L3) b |= BTN_L3;
    if (p & PAD_R3) b |= BTN_R3;
    if (d->ANA_L_V < 40) b |= BTN_UP;
    if (d->ANA_L_V > 215) b |= BTN_DOWN;
    if (d->ANA_L_H < 40) b |= BTN_LEFT;
    if (d->ANA_L_H > 215) b |= BTN_RIGHT;
    return b;
}

uint32_t plat_buttons(void)
{
    u32 all = 0;
    pad_update();
    for (int i = 0; i < 7; i++)
        if (pad_conn[i]) all |= map_ui(&pad_raw[i]);
    return all;
}

int plat_pad_read(int port, plat_pad_t *p)
{
    memset(p, 0, sizeof(*p));
    if (port < 0 || port >= 7 || !pad_conn[port]) return 0;
    const padData *d = &pad_raw[port];
    p->connected = 1;
    p->buttons = pad_physical(d);
    p->lx = (int)d->ANA_L_H - 128;
    p->ly = (int)d->ANA_L_V - 128;
    p->rx = (int)d->ANA_R_H - 128;
    p->ry = (int)d->ANA_R_V - 128;
    return 1;
}

void plat_pad_rumble(int port, int on)
{
    if (port < 0 || port >= 7 || !pad_conn[port]) return;
    u8 v = on ? 1 : 0;
    if (pad_motor[port] == v) return;
    pad_motor[port] = v;
    padActParam act;
    memset(&act, 0, sizeof(act));
    act.small_motor = 0;
    act.large_motor = on ? 160 : 0;
    ioPadSetActDirect(port, &act);
}

int plat_enter_is_circle(void) { return enter_circle; }

/* ---------------- audio ---------------- */

#define AUDIO_RING 16384 /* coppie L/R: ~340 ms */
static int16_t audio_ring[AUDIO_RING * 2];
static volatile u32 audio_wr, audio_rd;
static volatile int audio_run;
static u32 audio_port;
static audioPortConfig audio_cfg;
static sys_event_queue_t audio_queue;
static sys_ipc_key_t audio_key;
static sys_ppu_thread_t audio_thread;
static int audio_open_ok;

static void audio_fill(float *buf)
{
    u32 rd = audio_rd, wr = audio_wr;
    __asm__ __volatile__("lwsync" ::: "memory");
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; i++) {
        if (rd != wr) {
            u32 k = (rd % AUDIO_RING) * 2;
            buf[i * 2] = audio_ring[k] * (1.0f / 32768.0f);
            buf[i * 2 + 1] = audio_ring[k + 1] * (1.0f / 32768.0f);
            rd++;
        } else {
            buf[i * 2] = 0.0f;
            buf[i * 2 + 1] = 0.0f;
        }
    }
    __asm__ __volatile__("lwsync" ::: "memory");
    audio_rd = rd;
}

static void audio_thread_fn(void *arg)
{
    (void)arg;
    while (audio_run) {
        sys_event_t ev;
        if (sysEventQueueReceive(audio_queue, &ev, 20 * 1000) != 0) continue;
        u64 cur = *(volatile u64 *)(u64)audio_cfg.readIndex;
        u32 next = (u32)((cur + 1) % audio_cfg.numBlocks);
        float *blk = (float *)(u64)audio_cfg.audioDataStart + audio_cfg.channelCount * AUDIO_BLOCK_SAMPLES * next;
        audio_fill(blk);
    }
    sysThreadExit(0);
}

int plat_audio_open(void)
{
    if (audio_open_ok) return 0;
    audioPortParam params;
    if (audioInit() != 0) return -1;
    memset(&params, 0, sizeof(params));
    params.numChannels = AUDIO_PORT_2CH;
    params.numBlocks = AUDIO_BLOCK_16;
    params.attrib = 0;
    params.level = 1.0f;
    if (audioPortOpen(&params, &audio_port) != 0) { audioQuit(); return -1; }
    audioGetPortConfig(audio_port, &audio_cfg);
    memset((void *)(u64)audio_cfg.audioDataStart, 0, audio_cfg.portSize);
    if (audioCreateNotifyEventQueue(&audio_queue, &audio_key) != 0) { audioPortClose(audio_port); audioQuit(); return -1; }
    audioSetNotifyEventQueue(audio_key);
    sysEventQueueDrain(audio_queue);
    audio_wr = audio_rd = 0;
    audio_run = 1;
    if (sysThreadCreate(&audio_thread, audio_thread_fn, NULL, 200, 64 * 1024, THREAD_JOINABLE, (char *)"laika_audio") != 0) {
        audio_run = 0;
        audioRemoveNotifyEventQueue(audio_key);
        audioPortClose(audio_port);
        sysEventQueueDestroy(audio_queue, 0);
        audioQuit();
        return -1;
    }
    audioPortStart(audio_port);
    audio_open_ok = 1;
    return 0;
}

void plat_audio_close(void)
{
    if (!audio_open_ok) return;
    audio_run = 0;
    u64 ret;
    sysThreadJoin(audio_thread, &ret);
    audioPortStop(audio_port);
    audioRemoveNotifyEventQueue(audio_key);
    audioPortClose(audio_port);
    sysEventQueueDestroy(audio_queue, 0);
    audioQuit();
    audio_open_ok = 0;
}

int plat_audio_push(const int16_t *lr, int frames)
{
    if (!audio_open_ok) return frames;
    u32 wr = audio_wr, rd = audio_rd;
    int space = AUDIO_RING - 1 - (int)(wr - rd);
    if (frames > space) frames = space;
    for (int i = 0; i < frames; i++) {
        u32 k = (wr % AUDIO_RING) * 2;
        audio_ring[k] = lr[i * 2];
        audio_ring[k + 1] = lr[i * 2 + 1];
        wr++;
    }
    __asm__ __volatile__("lwsync" ::: "memory");
    audio_wr = wr;
    return frames;
}

int plat_audio_queued(void) { return (int)(audio_wr - audio_rd); }
int plat_audio_capacity(void) { return AUDIO_RING - 1; }
void plat_audio_clear(void) { audio_rd = audio_wr; }

/* ---------------- ciclo di vita ---------------- */

int plat_init(void)
{
    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, sysutil_cb, NULL);
    s32 v = 1;
    if (sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_ENTER_BUTTON_ASSIGN, &v) == 0) enter_circle = (v == 0);
    ioPadInit(7);
    if (video_init() != 0) return -1;
    plat_mkdirs(plat_data_dir());
    return 0;
}

void plat_shutdown(void)
{
    plat_audio_close();
    plat_exec_free();
    for (int i = 0; i < 7; i++) plat_pad_rumble(i, 0);
    wait_rsx_idle();
    gcmSetWaitFlip(ctx);
    for (int i = 0; i < 2; i++) if (rsx_buf[i]) rsxFree(rsx_buf[i]);
    rsxFinish(ctx, 1);
    free(host_addr);
    free(back.px);
    free(xmap);
    ioPadEnd();
    sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
}

int plat_should_exit(void) { return exit_req; }
void plat_request_exit(void) { exit_req = 1; }

uint64_t plat_ticks_ms(void) { return (uint64_t)sysGetSystemTime() / 1000ULL; }
uint64_t plat_ticks_us(void) { return (uint64_t)sysGetSystemTime(); }
void plat_sleep_ms(int ms) { usleep((useconds_t)ms * 1000); }
void plat_sleep_us(int us) { if (us > 0) usleep((useconds_t)us); }
void plat_poll_events(void) { sysUtilCheckCallback(); }

void plat_idle(int ms)
{
    sysUtilCheckCallback();
    usleep((useconds_t)ms * 1000);
}

/* ---------------- thread ---------------- */

typedef struct { void (*fn)(void *); void *arg; } tstart_t;

static void thread_tramp(void *a)
{
    tstart_t t = *(tstart_t *)a;
    free(a);
    t.fn(t.arg);
    sysThreadExit(0);
}

static int thread_create(sys_ppu_thread_t *id, void (*fn)(void *), void *arg, const char *name, int stack_kb, int prio, int joinable)
{
    tstart_t *t = malloc(sizeof(tstart_t));
    if (!t) return -1;
    t->fn = fn;
    t->arg = arg;
    char nm[32];
    str_copy(nm, name, sizeof(nm));
    /* priorità lv2: numero più basso = più importante (1000 = come il thread principale) */
    if (sysThreadCreate(id, thread_tramp, t, prio ? 900 : 1500, (u64)stack_kb * 1024, joinable ? THREAD_JOINABLE : 0, nm) != 0) {
        free(t);
        return -1;
    }
    return 0;
}

int plat_thread_start(void (*fn)(void *), void *arg, const char *name, int stack_kb)
{
    sys_ppu_thread_t id;
    return thread_create(&id, fn, arg, name, stack_kb, 0, 0);
}

int plat_thread_start_joinable(plat_thread_t *t, void (*fn)(void *), void *arg, const char *name, int stack_kb, int prio)
{
    sys_ppu_thread_t id;
    if (thread_create(&id, fn, arg, name, stack_kb, prio, 1) != 0) return -1;
    t->handle = id;
    return 0;
}

void plat_thread_join(plat_thread_t *t)
{
    u64 ret;
    sysThreadJoin((sys_ppu_thread_t)t->handle, &ret);
}

void plat_mutex_init(plat_mutex_t *m)
{
    sys_mutex_attr_t attr;
    sys_mutex_t mx;
    sysMutexAttrInitialize(attr);
    sysMutexCreate(&mx, &attr);
    m->handle = mx;
}

void plat_mutex_destroy(plat_mutex_t *m) { sysMutexDestroy((sys_mutex_t)m->handle); }
void plat_mutex_lock(plat_mutex_t *m) { sysMutexLock((sys_mutex_t)m->handle, 0); }
void plat_mutex_unlock(plat_mutex_t *m) { sysMutexUnlock((sys_mutex_t)m->handle); }

void plat_sem_init(plat_sem_t *s, int initial)
{
    sys_sem_attr_t attr;
    sys_sem_t sem;
    memset(&attr, 0, sizeof(attr));
    attr.attr_protocol = SYS_SEM_ATTR_PROTOCOL;
    attr.attr_pshared = SYS_SEM_ATTR_PSHARED;
    sysSemCreate(&sem, &attr, initial, 1 << 20);
    s->handle = sem;
}

void plat_sem_destroy(plat_sem_t *s) { sysSemDestroy((sys_sem_t)s->handle); }
void plat_sem_post(plat_sem_t *s) { sysSemPost((sys_sem_t)s->handle, 1); }

int plat_sem_wait(plat_sem_t *s, int timeout_ms)
{
    u64 us = timeout_ms < 0 ? 0 : (u64)timeout_ms * 1000ULL;
    if (timeout_ms == 0) us = 1;
    return sysSemWait((sys_sem_t)s->handle, us) == 0 ? 0 : -1;
}

/* ---------------- file system ---------------- */

int plat_mkdir(const char *path) { return sysLv2FsMkdir(path, 0777); }

int plat_mkdirs(const char *path)
{
    char tmp[1024];
    str_copy(tmp, path, sizeof(tmp));
    size_t n = strlen(tmp);
    if (n && tmp[n - 1] == '/') tmp[n - 1] = 0;
    char *start = tmp + 1;
    char *slash = strchr(start, '/');
    while (slash) {
        *slash = 0;
        if (!plat_is_dir(tmp)) sysLv2FsMkdir(tmp, 0777);
        *slash = '/';
        slash = strchr(slash + 1, '/');
    }
    if (!plat_is_dir(tmp)) sysLv2FsMkdir(tmp, 0777);
    return plat_is_dir(tmp) ? 0 : -1;
}

int plat_exists(const char *path)
{
    sysFSStat st;
    return sysLv2FsStat(path, &st) == 0;
}

int plat_is_dir(const char *path)
{
    sysFSStat st;
    if (sysLv2FsStat(path, &st) != 0) return 0;
    return (st.st_mode & 0170000) == 0040000;
}

int64_t plat_file_size(const char *path)
{
    sysFSStat st;
    if (sysLv2FsStat(path, &st) != 0) return -1;
    return (int64_t)st.st_size;
}

int plat_list_dir(const char *path, plat_dir_cb cb, void *ctx_)
{
    s32 fd;
    if (sysLv2FsOpenDir(path, &fd) != 0) return -1;
    sysFSDirent ent;
    u64 read = 0;
    while (sysLv2FsReadDir(fd, &ent, &read) == 0 && read > 0) {
        if (!strcmp(ent.d_name, ".") || !strcmp(ent.d_name, "..")) continue;
        char full[1024];
        path_join(full, sizeof(full), path, ent.d_name);
        sysFSStat st;
        int is_dir = 0;
        uint64_t size = 0;
        if (sysLv2FsStat(full, &st) == 0) {
            is_dir = (st.st_mode & 0170000) == 0040000;
            size = st.st_size;
        } else {
            is_dir = ent.d_type == 1;
        }
        cb(ent.d_name, is_dir, size, ctx_);
    }
    sysLv2FsCloseDir(fd);
    return 0;
}

int plat_rename(const char *from, const char *to) { return sysLv2FsRename(from, to); }
int plat_unlink(const char *path) { return sysLv2FsUnlink(path); }
int plat_rmdir(const char *path) { return sysLv2FsRmdir(path); }

static s32 fs_disk_free(const char *path, u64 *total, u64 *avail)
{
    lv2syscall3(840, (u64)path, (u64)total, (u64)avail);
    return_to_user_prog(s32);
}

uint64_t plat_free_space(const char *path)
{
    char dev[32];
    str_copy(dev, path, sizeof(dev));
    char *s = strchr(dev + 1, '/');
    if (s) *s = 0;
    u64 total = 0, avail = 0;
    if (fs_disk_free(dev, &total, &avail) != 0) return 0;
    return avail;
}

const char *plat_data_dir(void) { return "/dev_hdd0/game/" APP_ID "/USRDIR/userdata"; }
const char *plat_app_dir(void) { return "/dev_hdd0/game/" APP_ID "/USRDIR"; }
const char *plat_hdd_root(void) { return "/dev_hdd0"; }

static const char *usb_roots[] = { "/dev_usb000", "/dev_usb001", "/dev_usb002", "/dev_usb003",
                                   "/dev_usb004", "/dev_usb005", "/dev_usb006", "/dev_usb007" };
const char *plat_usb_root(int i) { return usb_roots[CLAMP(i, 0, 7)]; }
int plat_usb_count(void) { return 8; }

/* ---------------- memoria eseguibile (ricompilatore) ----------------
 * Le applicazioni homebrew non possono creare codice: la memoria normale non è eseguibile.
 * Con un CFW Cobra o PS3HEN c'è PS3MAPI (syscall 8), che sa allocare pagine eseguibili
 * per un processo (le esporta con i permessi lettura/scrittura/esecuzione). */

#define SYSCALL8_OPCODE_PS3MAPI 0x7777
#define PS3MAPI_OPCODE_GET_CORE_VERSION 0x0011
#define PS3MAPI_OPCODE_PROC_PAGE_ALLOCATE 0x0033
#define PS3MAPI_OPCODE_PROC_PAGE_FREE 0x0034

static u64 exec_table[2];
static u32 exec_size;
static int exec_ok;
static char exec_why[160];

static s32 ps3mapi_core_version(void)
{
    lv2syscall2(8, SYSCALL8_OPCODE_PS3MAPI, PS3MAPI_OPCODE_GET_CORE_VERSION);
    return_to_user_prog(s32);
}

static s32 ps3mapi_page_allocate(u32 pid, u64 size, u64 page_size, u64 flags, u64 is_exec, u64 *table)
{
    lv2syscall8(8, SYSCALL8_OPCODE_PS3MAPI, PS3MAPI_OPCODE_PROC_PAGE_ALLOCATE, (u64)pid, size, page_size, flags, is_exec, (u64)table);
    return_to_user_prog(s32);
}

static s32 ps3mapi_page_free(u32 pid, u64 flags, u64 *table)
{
    lv2syscall5(8, SYSCALL8_OPCODE_PS3MAPI, PS3MAPI_OPCODE_PROC_PAGE_FREE, (u64)pid, flags, (u64)table);
    return_to_user_prog(s32);
}

int plat_exec_alloc(uint32_t *size, void **mem, const char **why)
{
    /* dimensioni delle pagine per PS3MAPI: 0x100 = 4 KB, 0x200 = 64 KB, 0x400 = 1 MB */
    static const u64 page_sizes[] = { 0x400, 0x200, 0x100 };
    u32 want = *size;
    *mem = NULL;
    *why = exec_why;
    if (exec_ok) { *mem = (void *)(uintptr_t)exec_table[0]; *size = exec_size; return 0; }
    s32 ver = ps3mapi_core_version();
    /* senza Cobra/HEN la syscall 8 non risponde come PS3MAPI */
    if (ver < 0x0120 || ver > 0x0FFF) {
        str_printf(exec_why, sizeof(exec_why), "PS3MAPI assente (risposta %08X): serve un CFW con Cobra o PS3HEN", (u32)ver);
        return -1;
    }
    u32 pid = (u32)sysProcessGetPid();
    s32 last = 0;
    for (u32 sz = want; sz >= (2u << 20); sz /= 2) {
        for (int i = 0; i < 3; i++) {
            u64 table[2] = { 0, 0 };
            s32 r = ps3mapi_page_allocate(pid, sz, page_sizes[i], 0x2F, 1, table);
            if (r == 0 && table[0]) {
                exec_table[0] = table[0];
                exec_table[1] = table[1];
                exec_size = sz;
                exec_ok = 1;
                *mem = (void *)(uintptr_t)table[0];
                *size = sz;
                str_printf(exec_why, sizeof(exec_why), "PS3MAPI %X: %u MB eseguibili a %08X (pagine %s)", (u32)ver, sz >> 20,
                           (u32)table[0], i == 0 ? "1 MB" : i == 1 ? "64 KB" : "4 KB");
                return 0;
            }
            last = r;
        }
    }
    str_printf(exec_why, sizeof(exec_why), "PS3MAPI %X non ha concesso memoria eseguibile (errore %08X)", (u32)ver, (u32)last);
    return -1;
}

void plat_exec_free(void)
{
    if (!exec_ok) return;
    ps3mapi_page_free((u32)sysProcessGetPid(), 0x2F, exec_table);
    exec_ok = 0;
}

void plat_flush_icache(void *addr, uint32_t len)
{
    uintptr_t p, start = (uintptr_t)addr & ~(uintptr_t)127, end = (uintptr_t)addr + len;
    for (p = start; p < end; p += 128) __asm__ __volatile__("dcbst 0,%0" : : "r"(p) : "memory");
    __asm__ __volatile__("sync" ::: "memory");
    for (p = start; p < end; p += 128) __asm__ __volatile__("icbi 0,%0" : : "r"(p) : "memory");
    __asm__ __volatile__("sync\n\tisync" ::: "memory");
}

/* ---------------- sistema ---------------- */

int plat_firmware(char *buf, size_t len)
{
    size_t n;
    char *t = file_read_all("/dev_flash/vsh/etc/version.txt", &n, 4096);
    buf[0] = 0;
    if (!t) return -1;
    char *r = strstr(t, "release:");
    if (r) {
        r += 8;
        char *e = strchr(r, ':');
        if (e) *e = 0;
        double v = atof(r);
        str_printf(buf, len, "%.2f", v);
    }
    free(t);
    return buf[0] ? 0 : -1;
}
