// LAIKA 64 PS3 - motore RSX dello strato Direct3D 9 (vedi d3d9ps3.h).
//
// - Superfici e texture nella memoria video (rsxMemalign); le risorse lette dalla CPU
//   (D3DUSAGE_CPU_CACHED_MEMORY) nella memoria principale mappata (platform_ps3.c).
// - Vertici: copiati in un anello nella memoria principale, a segmenti protetti da fence.
// - Fragment program: sull'RSX le costanti sono dentro il microcodice, quindi ogni combinazione
//   (programma, costanti usate) è una copia del programma con le costanti scritte dalla CPU,
//   tenuta in una cache in un anello a segmenti (riusata finché il segmento non si ricicla).
// - Resolve: copia con il motore di trasferimento dopo che la GPU ha finito di disegnare.
// - Fence: etichette scritte dalla GPU quando ha finito tutto il lavoro precedente.
#if defined(H64_PS3)
#include "d3d9impl.h"
#include "../shaders.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <map>
#include <vector>

#include <ppu-types.h>
#include <rsx/rsx.h>
#include <rsx/rsx_program.h>

#define LABEL_FENCE 254
#define LABEL_SYNC 253
#define RING_SEGS 16
#define VTX_RING (4u << 20)
#define FP_RING (8u << 20)
#define STAGING_BYTES (1376u * 848u * 4u + 4096u)

struct Ring
{
    u8 *base;
    u32 offset;         // offset GPU della base
    u32 size, seg;      // dimensione totale e di un segmento
    u32 head;           // prossimo byte libero
    u32 fence[RING_SEGS];
    u32 gen[RING_SEGS]; // aumenta a ogni riuso del segmento
};

struct ConstRef
{
    int fromK;          // 1: peso del combiner (k), 0: costante D3D (c)
    int idx;
    const rsxConstOffsetTable *table;
};

struct FpProg
{
    const rsxFragmentProgram *fp;
    void *ucode;
    u32 size;
    std::vector<ConstRef> consts;
};

struct FpInst { u32 offset; int seg; u32 gen; };

struct VpProg
{
    const rsxVertexProgram *vp;
    void *ucode;
    const rsxProgramConst *c[PS3_VS_CONSTS];
};

struct Ps3DeviceImpl
{
    gcmContextData *ctx;
    u32 dirty;
    u32 fenceNext;           // ultima fence inserita
    Ring vtx, fpr;
    std::map<u64, FpInst> fpCache;
    u8 *staging;
    u32 stagingOff;
    u32 *zScratch;
    u32 zScratchOff;
    int texInvalidate;
    u32 syncLabel;
    VpProg *vpCur;
    // statistiche
    u32 draws, fpNew, fpHits, copies, waits;
};

static Ps3DeviceImpl *I(IDirect3DDevice9 *d) { return (Ps3DeviceImpl *)d->impl; }
static gcmContextData *C(IDirect3DDevice9 *d) { return I(d)->ctx; }

static inline u32 swap16(u32 v) { return (v >> 16) | (v << 16); }

// ---------------------------------------------------------------- fence

static u32 label_value(u32 idx) { return *(volatile u32 *)gcmGetLabelAddress((u8)idx); }

DWORD be_fence(IDirect3DDevice9 *dev)
{
    Ps3DeviceImpl *im = I(dev);
    im->fenceNext++;
    if (im->fenceNext == 0) im->fenceNext = 1;
    rsxSetWriteBackendLabel(im->ctx, LABEL_FENCE, im->fenceNext);
    __sync();
    rsxFlushBuffer(im->ctx);
    return im->fenceNext;
}

int be_fence_done(IDirect3DDevice9 *dev, DWORD f)
{
    (void)dev;
    return (s32)(label_value(LABEL_FENCE) - (u32)f) >= 0;
}

void be_wait(IDirect3DDevice9 *dev, DWORD f)
{
    Ps3DeviceImpl *im = I(dev);
    if (!f) return;
    // una fence promessa ma non ancora inserita (risorsa usata da un comando appena accodato)
    if ((s32)((u32)f - im->fenceNext) > 0) be_fence(dev);
    if (be_fence_done(dev, f)) return;
    __sync();
    rsxFlushBuffer(im->ctx);
    im->waits++;
    while (!be_fence_done(dev, f)) usleep(20);
}

void be_idle(IDirect3DDevice9 *dev)
{
    if (!dev || !dev->impl) return;
    be_wait(dev, be_fence(dev));
}

// La GPU aspetta di aver finito di disegnare (prima di una copia che legge il target)
static void gpu_sync(IDirect3DDevice9 *dev)
{
    Ps3DeviceImpl *im = I(dev);
    im->syncLabel++;
    rsxSetWriteBackendLabel(im->ctx, LABEL_SYNC, im->syncLabel);
    rsxSetWaitLabel(im->ctx, LABEL_SYNC, im->syncLabel);
}

// ---------------------------------------------------------------- anelli

static int ring_init(Ring *r, u32 size)
{
    memset(r, 0, sizeof(*r));
    r->base = (u8 *)plat_rsx_main_alloc(size, 4096, &r->offset);
    if (!r->base) return -1;
    r->size = size;
    r->seg = size / RING_SEGS;
    return 0;
}

// Spazio per `bytes` (allineati a 64): ritorna l'offset relativo alla base e il segmento
static u32 ring_alloc(IDirect3DDevice9 *dev, Ring *r, u32 bytes, int *segOut)
{
    bytes = (bytes + 63) & ~63u;
    u32 seg = r->head / r->seg;
    if (bytes > r->seg) return 0xFFFFFFFFu;
    if ((r->head + bytes - 1) / r->seg != seg || r->head + bytes > r->size) {
        // il segmento attuale è finito: una fence per quando la GPU l'avrà usato, poi il prossimo
        r->fence[seg] = be_fence(dev);
        seg = (seg + 1) % RING_SEGS;
        be_wait(dev, r->fence[seg]);
        r->gen[seg]++;
        r->head = seg * r->seg;
    }
    u32 at = r->head;
    r->head += bytes;
    *segOut = (int)seg;
    return at;
}

// ---------------------------------------------------------------- memoria

void *d3dps3_gpu_alloc(u32 bytes, u32 align)
{
    void *p = rsxMemalign(align < 128 ? 128 : align, bytes);
    return p;
}

void d3dps3_gpu_free(void *p)
{
    IDirect3DDevice9 *d = d3dps3_current_device();
    if (d) be_idle(d);
    if (p) rsxFree(p);
}

void d3dps3_external_address(Ps3Resource *r, void *addr)
{
    r->inMain = plat_rsx_is_main(addr);
    rsxAddressToOffset(addr, &r->offset);
}

int be_alloc(Ps3Resource *r, int preferMain)
{
    u32 bytes = r->bytes ? r->bytes : 64;
    if (preferMain) {
        r->data = (u8 *)plat_rsx_main_alloc(bytes, 128, &r->offset);
        if (r->data) {
            r->mem = PS3MEM_MAIN;
            r->inMain = 1;
            return 0;
        }
    }
    r->data = (u8 *)rsxMemalign(128, bytes);
    if (r->data) {
        rsxAddressToOffset(r->data, &r->offset);
        r->mem = PS3MEM_VRAM;
        r->inMain = 0;
        return 0;
    }
    if (!preferMain) {
        r->data = (u8 *)plat_rsx_main_alloc(bytes, 128, &r->offset);
        if (r->data) {
            r->mem = PS3MEM_MAIN;
            r->inMain = 1;
            return 0;
        }
    }
    return -1;
}

void be_free(Ps3Resource *r)
{
    IDirect3DDevice9 *d = d3dps3_current_device();
    if (d && d->impl) be_idle(d);   // la GPU potrebbe ancora leggerla
    if (r->mem == PS3MEM_VRAM) rsxFree(r->data);
    else if (r->mem == PS3MEM_MAIN) plat_rsx_main_free(r->data);
    r->data = NULL;
    r->mem = PS3MEM_NONE;
}

void be_written(IDirect3DDevice9 *dev, Ps3Resource *r)
{
    (void)r;
    if (!dev || !dev->impl) return;
    __sync();
    I(dev)->texInvalidate = 1;
    I(dev)->dirty |= DIRTY_TEXTURES;
}

u8 *be_cpu_read(IDirect3DDevice9 *dev, Ps3Resource *r)
{
    Ps3DeviceImpl *im = I(dev);
    if (r->inMain) {
        be_idle(dev);
        for (u32 i = 0; i < r->bytes; i += 128) __dcbf(i, r->data);
        return r->data;
    }
    // memoria video: la CPU la legge lentissima, quindi una copia della GPU nella memoria principale
    if (!im->staging || r->bytes > STAGING_BYTES) return NULL;
    gpu_sync(dev);
    rsxSetTransferImage(im->ctx, GCM_TRANSFER_LOCAL_TO_MAIN, im->stagingOff, r->pitch, 0, 0, r->offset, r->pitch, 0, 0,
                        r->pitch / 4, r->height, 4);
    be_idle(dev);
    for (u32 i = 0; i < r->bytes; i += 128) __dcbf(i, im->staging);
    return im->staging;
}

// ---------------------------------------------------------------- programmi

static const shader_blob_t *blob_for(const IDirect3DPixelShader9 *ps)
{
    char name[48];
    switch (ps->type) {
    case PS3PS_COPY: return shader_find("fp_copy");
    case PS3PS_MIX: return shader_find("fp_mix");
    case PS3PS_FILL: return shader_find("fp_fill");
    case PS3PS_FALLBACK: return shader_find("fp_fallback");
    case PS3PS_SMOOTH: return shader_find("fp_smooth");
    case PS3PS_DISPLAY: {
        int smooth = ps->variant & 1, filt = (ps->variant >> 1) & 3, screen = ps->variant >> 3;
        if (screen == 2 || screen == 3) smooth = filt = 0;
        snprintf(name, sizeof(name), "fp_display_s%d_f%d_x%d", smooth, filt, screen);
        const shader_blob_t *b = shader_find(name);
        return b ? b : shader_find("fp_display_s0_f0_x0");
    }
    case PS3PS_COMB:
        snprintf(name, sizeof(name), "fp_comb_p%d_d%d_a%d", ps->variant & 1, (ps->variant >> 1) & 1, (ps->variant >> 2) & 1);
        return shader_find(name);
    }
    return NULL;
}

int be_shader_load(IDirect3DDevice9 *dev, IDirect3DPixelShader9 *ps)
{
    (void)dev;
    const shader_blob_t *b = blob_for(ps);
    if (!b) return -1;
    FpProg *p = new FpProg;
    p->fp = (const rsxFragmentProgram *)b->data;
    rsxFragmentProgramGetUCode(p->fp, &p->ucode, &p->size);
    u16 n = rsxFragmentProgramGetNumConst(p->fp);
    rsxProgramConst *cs = rsxFragmentProgramGetConsts(p->fp);
    for (u16 i = 0; i < n; i++) {
        const char *nm = (const char *)p->fp + cs[i].name_off;
        if (cs[i].index == 0xFFFFFFFFu || !nm) continue;
        ConstRef ref;
        if (nm[0] == 'c' && nm[1] >= '0' && nm[1] <= '9') { ref.fromK = 0; ref.idx = atoi(nm + 1); }
        else if (nm[0] == 'k' && nm[1] >= '0' && nm[1] <= '9') { ref.fromK = 1; ref.idx = atoi(nm + 1); }
        else continue;
        if ((!ref.fromK && ref.idx >= PS3_PS_CONSTS) || (ref.fromK && ref.idx >= PS3_COMB_WEIGHTS)) continue;
        ref.table = rsxFragmentProgramGetConstOffsetTable(p->fp, cs[i].index);
        if (!ref.table || !ref.table->num) continue;
        p->consts.push_back(ref);
    }
    ps->program = p;
    return 0;
}

void be_shader_free(IDirect3DPixelShader9 *ps)
{
    delete (FpProg *)ps->program;
    ps->program = NULL;
}

int be_vshader_load(IDirect3DDevice9 *dev, IDirect3DVertexShader9 *vs)
{
    (void)dev;
    const shader_blob_t *b = shader_find("vs_main");
    if (!b) return -1;
    VpProg *p = new VpProg;
    p->vp = (const rsxVertexProgram *)b->data;
    u32 size;
    rsxVertexProgramGetUCode(p->vp, &p->ucode, &size);
    for (int i = 0; i < PS3_VS_CONSTS; i++) {
        char nm[8];
        snprintf(nm, sizeof(nm), "c%d", i);
        p->c[i] = rsxVertexProgramGetConst(p->vp, nm);
    }
    vs->program = p;
    return 0;
}

static u64 fnv(u64 h, const void *p, u32 n)
{
    const u8 *b = (const u8 *)p;
    for (u32 i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}

// Il fragment program con le costanti di ora, dalla cache o scritto nell'anello
static int bind_fp(IDirect3DDevice9 *dev)
{
    Ps3DeviceImpl *im = I(dev);
    IDirect3DPixelShader9 *ps = dev->s.ps;
    if (!ps || !ps->program) return 0;
    FpProg *p = (FpProg *)ps->program;
    u64 key = fnv(1469598103934665603ull, &ps->id, sizeof(ps->id));
    for (size_t i = 0; i < p->consts.size(); i++) {
        const ConstRef &r = p->consts[i];
        key = fnv(key, r.fromK ? ps->k[r.idx] : dev->s.psc[r.idx], 16);
    }
    std::map<u64, FpInst>::iterator it = im->fpCache.find(key);
    u32 off;
    if (it != im->fpCache.end() && im->fpr.gen[it->second.seg] == it->second.gen) {
        off = it->second.offset;
        im->fpHits++;
    } else {
        int seg;
        u32 at = ring_alloc(dev, &im->fpr, p->size, &seg);
        if (at == 0xFFFFFFFFu) return 0;
        u8 *dst = im->fpr.base + at;
        memcpy(dst, p->ucode, p->size);
        for (size_t i = 0; i < p->consts.size(); i++) {
            const ConstRef &r = p->consts[i];
            const float *v = r.fromK ? ps->k[r.idx] : dev->s.psc[r.idx];
            u32 w[4];
            memcpy(w, v, 16);
            for (int j = 0; j < 4; j++) w[j] = swap16(w[j]);
            for (u32 t = 0; t < r.table->num; t++) memcpy(dst + r.table->offset[t], w, 16);
        }
        off = im->fpr.offset + at;
        FpInst fi;
        fi.offset = off;
        fi.seg = seg;
        fi.gen = im->fpr.gen[seg];
        im->fpCache[key] = fi;
        if (im->fpCache.size() > 20000) im->fpCache.clear();
        im->fpNew++;
    }
    rsxLoadFragmentProgramLocation(im->ctx, p->fp, off, GCM_LOCATION_CELL);
    return 1;
}

// ---------------------------------------------------------------- stato

static u32 gcm_cmp(DWORD f)
{
    switch (f) {
    case D3DCMP_NEVER: return GCM_NEVER;
    case D3DCMP_LESS: return GCM_LESS;
    case D3DCMP_EQUAL: return GCM_EQUAL;
    case D3DCMP_LESSEQUAL: return GCM_LEQUAL;
    case D3DCMP_GREATER: return GCM_GREATER;
    case D3DCMP_NOTEQUAL: return GCM_NOTEQUAL;
    case D3DCMP_GREATEREQUAL: return GCM_GEQUAL;
    default: return GCM_ALWAYS;
    }
}

static u16 gcm_blend(DWORD b)
{
    switch (b) {
    case D3DBLEND_ZERO: return GCM_ZERO;
    case D3DBLEND_ONE: return GCM_ONE;
    case D3DBLEND_SRCCOLOR: return GCM_SRC_COLOR;
    case D3DBLEND_INVSRCCOLOR: return GCM_ONE_MINUS_SRC_COLOR;
    case D3DBLEND_SRCALPHA: return GCM_SRC_ALPHA;
    case D3DBLEND_INVSRCALPHA: return GCM_ONE_MINUS_SRC_ALPHA;
    case D3DBLEND_DESTALPHA: return GCM_DST_ALPHA;
    case D3DBLEND_INVDESTALPHA: return GCM_ONE_MINUS_DST_ALPHA;
    case D3DBLEND_DESTCOLOR: return GCM_DST_COLOR;
    case D3DBLEND_INVDESTCOLOR: return GCM_ONE_MINUS_DST_COLOR;
    case D3DBLEND_SRCALPHASAT: return GCM_SRC_ALPHA_SATURATE;
    case D3DBLEND_BLENDFACTOR: return GCM_CONSTANT_COLOR;
    case D3DBLEND_INVBLENDFACTOR: return GCM_ONE_MINUS_CONSTANT_COLOR;
    default: return GCM_ONE;
    }
}

static u8 gcm_wrap(DWORD a)
{
    switch (a) {
    case D3DTADDRESS_WRAP: return GCM_TEXTURE_REPEAT;
    case D3DTADDRESS_MIRROR: return GCM_TEXTURE_MIRRORED_REPEAT;
    case D3DTADDRESS_BORDER: return GCM_TEXTURE_BORDER;
    default: return GCM_TEXTURE_CLAMP_TO_EDGE;
    }
}

void be_dirty(IDirect3DDevice9 *dev, u32 bits)
{
    if (dev && dev->impl) I(dev)->dirty |= bits;
}

static void apply_target(IDirect3DDevice9 *dev)
{
    Ps3DeviceImpl *im = I(dev);
    IDirect3DSurface9 *rt = dev->s.rt, *ds = dev->s.ds;
    if (!rt) return;
    gcmSurface sf;
    memset(&sf, 0, sizeof(sf));
    sf.colorFormat = GCM_SURFACE_A8R8G8B8;
    sf.colorTarget = GCM_SURFACE_TARGET_0;
    sf.colorLocation[0] = rt->inMain ? GCM_LOCATION_CELL : GCM_LOCATION_RSX;
    sf.colorOffset[0] = rt->offset;
    sf.colorPitch[0] = rt->pitch;
    for (int i = 1; i < 4; i++) {
        sf.colorLocation[i] = GCM_LOCATION_RSX;
        sf.colorOffset[i] = 0;
        sf.colorPitch[i] = 64;
    }
    sf.depthFormat = GCM_SURFACE_ZETA_Z24S8;
    if (ds && ds->width >= rt->width && ds->height >= rt->height) {
        sf.depthLocation = ds->inMain ? GCM_LOCATION_CELL : GCM_LOCATION_RSX;
        sf.depthOffset = ds->offset;
        sf.depthPitch = ds->pitch;
    } else {
        // nessuna profondità: un'area di scorta (il test resta spento)
        sf.depthLocation = GCM_LOCATION_RSX;
        sf.depthOffset = im->zScratchOff;
        sf.depthPitch = 1920 * 4;
    }
    sf.type = GCM_SURFACE_TYPE_LINEAR;
    sf.antiAlias = GCM_SURFACE_CENTER_1;
    sf.width = (u16)rt->width;
    sf.height = (u16)rt->height;
    sf.x = 0;
    sf.y = 0;
    rsxSetSurface(im->ctx, &sf);
    for (int i = 0; i < 8; i++) rsxSetViewportClip(im->ctx, (u8)i, (u16)rt->width, (u16)rt->height);
}

static void apply_state(IDirect3DDevice9 *dev, int forDraw)
{
    Ps3DeviceImpl *im = I(dev);
    gcmContextData *ctx = im->ctx;
    DWORD *rs = dev->s.rs;
    u32 d = im->dirty;
    if (d & DIRTY_TARGET) apply_target(dev);
    if (d & (DIRTY_VIEWPORT | DIRTY_TARGET)) {
        const D3DVIEWPORT9 &vp = dev->s.vp;
        float scale[4], offs[4];
        scale[0] = vp.Width * 0.5f;
        scale[1] = vp.Height * -0.5f;
        scale[2] = vp.MaxZ - vp.MinZ;   // z come in D3D: 0..1 nello spazio di clip
        scale[3] = 0.0f;
        offs[0] = vp.X + vp.Width * 0.5f;
        offs[1] = vp.Y + vp.Height * 0.5f;
        offs[2] = vp.MinZ;
        offs[3] = 0.0f;
        rsxSetViewport(ctx, (u16)vp.X, (u16)vp.Y, (u16)vp.Width, (u16)vp.Height, vp.MinZ, vp.MaxZ, scale, offs);
    }
    if (d & (DIRTY_SCISSOR | DIRTY_TARGET)) {
        if (rs[D3DRS_SCISSORTESTENABLE]) {
            LONG l = dev->s.scissor.left < 0 ? 0 : dev->s.scissor.left, t = dev->s.scissor.top < 0 ? 0 : dev->s.scissor.top;
            LONG r = dev->s.scissor.right, b = dev->s.scissor.bottom;
            if (r < l) r = l;
            if (b < t) b = t;
            rsxSetScissor(ctx, (u16)l, (u16)t, (u16)(r - l), (u16)(b - t));
        } else {
            rsxSetScissor(ctx, 0, 0, 4095, 4095);
        }
    }
    if (!forDraw) {
        im->dirty &= ~(DIRTY_TARGET | DIRTY_VIEWPORT | DIRTY_SCISSOR);
        return;
    }
    if (d & DIRTY_BLEND) {
        rsxSetBlendEnable(ctx, rs[D3DRS_ALPHABLENDENABLE] ? GCM_TRUE : GCM_FALSE);
        u16 sf = gcm_blend(rs[D3DRS_SRCBLEND]), df = gcm_blend(rs[D3DRS_DESTBLEND]);
        u16 sa = sf, da = df;
        if (rs[D3DRS_SEPARATEALPHABLENDENABLE]) { sa = gcm_blend(rs[D3DRS_SRCBLENDALPHA]); da = gcm_blend(rs[D3DRS_DESTBLENDALPHA]); }
        rsxSetBlendFunc(ctx, sf, df, sa, da);
        u16 op = rs[D3DRS_BLENDOP] == D3DBLENDOP_SUBTRACT ? GCM_FUNC_SUBTRACT
                 : rs[D3DRS_BLENDOP] == D3DBLENDOP_REVSUBTRACT ? GCM_FUNC_REVERSE_SUBTRACT : GCM_FUNC_ADD;
        rsxSetBlendEquation(ctx, op, op);
        rsxSetBlendColor(ctx, rs[D3DRS_BLENDFACTOR], 0);
        DWORD m = rs[D3DRS_COLORWRITEENABLE];
        rsxSetColorMask(ctx, ((m & D3DCOLORWRITEENABLE_RED) ? GCM_COLOR_MASK_R : 0) | ((m & D3DCOLORWRITEENABLE_GREEN) ? GCM_COLOR_MASK_G : 0) |
                                 ((m & D3DCOLORWRITEENABLE_BLUE) ? GCM_COLOR_MASK_B : 0) | ((m & D3DCOLORWRITEENABLE_ALPHA) ? GCM_COLOR_MASK_A : 0));
    }
    if (d & (DIRTY_DEPTH | DIRTY_TARGET)) {
        int z = rs[D3DRS_ZENABLE] && dev->s.ds;
        rsxSetDepthTestEnable(ctx, z ? GCM_TRUE : GCM_FALSE);
        rsxSetDepthFunc(ctx, gcm_cmp(rs[D3DRS_ZFUNC]));
        rsxSetDepthWriteEnable(ctx, z && rs[D3DRS_ZWRITEENABLE] ? GCM_TRUE : GCM_FALSE);
        float bias, slope;
        DWORD b = rs[D3DRS_DEPTHBIAS], sl = rs[D3DRS_SLOPESCALEDEPTHBIAS];
        memcpy(&bias, &b, 4);
        memcpy(&slope, &sl, 4);
        if (z && (bias != 0.0f || slope != 0.0f)) {
            rsxSetPolygonOffsetFillEnable(ctx, GCM_TRUE);
            rsxSetPolygonOffset(ctx, slope, bias * 16777215.0f);   // D3D: frazione di profondità; RSX: unità di 1/2^24
        } else {
            rsxSetPolygonOffsetFillEnable(ctx, GCM_FALSE);
        }
    }
    if (d & DIRTY_ALPHATEST) {
        rsxSetAlphaTestEnable(ctx, rs[D3DRS_ALPHATESTENABLE] ? GCM_TRUE : GCM_FALSE);
        rsxSetAlphaFunc(ctx, gcm_cmp(rs[D3DRS_ALPHAFUNC]), rs[D3DRS_ALPHAREF] & 0xFF);
    }
    if (d & DIRTY_RASTER) {
        rsxSetCullFaceEnable(ctx, GCM_FALSE);   // il renderer disegna sempre senza culling
    }
    if (d & DIRTY_TEXTURES) {
        if (im->texInvalidate) {
            rsxInvalidateTextureCache(ctx, GCM_INVALIDATE_TEXTURE);
            im->texInvalidate = 0;
        }
        for (int i = 0; i < 2; i++) {
            IDirect3DBaseTexture9 *t = dev->s.tex[i];
            if (!t || !t->data || !t->width) {
                rsxTextureControl(ctx, (u8)i, GCM_FALSE, 0, 12 << 8, GCM_TEXTURE_MAX_ANISO_1);
                continue;
            }
            gcmTexture tx;
            memset(&tx, 0, sizeof(tx));
            switch (t->format) {
            case D3DFMT_LIN_DXT1: case D3DFMT_DXT1: tx.format = GCM_TEXTURE_FORMAT_DXT1 | GCM_TEXTURE_FORMAT_LIN; break;
            case D3DFMT_LIN_DXT3: case D3DFMT_DXT3: tx.format = GCM_TEXTURE_FORMAT_DXT23 | GCM_TEXTURE_FORMAT_LIN; break;
            case D3DFMT_LIN_DXT5: case D3DFMT_DXT5: tx.format = GCM_TEXTURE_FORMAT_DXT45 | GCM_TEXTURE_FORMAT_LIN; break;
            default: tx.format = GCM_TEXTURE_FORMAT_A8R8G8B8 | GCM_TEXTURE_FORMAT_LIN; break;
            }
            tx.mipmap = 1;
            tx.dimension = GCM_TEXTURE_DIMS_2D;
            tx.cubemap = GCM_FALSE;
            tx.remap = ((GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_B_SHIFT) |
                        (GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_G_SHIFT) |
                        (GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_R_SHIFT) |
                        (GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_A_SHIFT) |
                        (GCM_TEXTURE_REMAP_COLOR_B << GCM_TEXTURE_REMAP_COLOR_B_SHIFT) |
                        (GCM_TEXTURE_REMAP_COLOR_G << GCM_TEXTURE_REMAP_COLOR_G_SHIFT) |
                        (GCM_TEXTURE_REMAP_COLOR_R << GCM_TEXTURE_REMAP_COLOR_R_SHIFT) |
                        (GCM_TEXTURE_REMAP_COLOR_A << GCM_TEXTURE_REMAP_COLOR_A_SHIFT));
            tx.width = (u16)t->width;
            tx.height = (u16)t->height;
            tx.depth = 1;
            tx.location = t->inMain ? GCM_LOCATION_CELL : GCM_LOCATION_RSX;
            tx.pitch = t->pitch;
            tx.offset = t->offset;
            rsxLoadTexture(ctx, (u8)i, &tx);
            rsxTextureControl(ctx, (u8)i, GCM_TRUE, 0 << 8, 12 << 8, GCM_TEXTURE_MAX_ANISO_1);
            u8 mag = dev->s.samp[i][D3DSAMP_MAGFILTER] == D3DTEXF_LINEAR ? GCM_TEXTURE_LINEAR : GCM_TEXTURE_NEAREST;
            u8 min = dev->s.samp[i][D3DSAMP_MINFILTER] == D3DTEXF_LINEAR ? GCM_TEXTURE_LINEAR : GCM_TEXTURE_NEAREST;
            rsxTextureFilter(ctx, (u8)i, 0, min, mag, GCM_TEXTURE_CONVOLUTION_QUINCUNX);
            rsxTextureWrapMode(ctx, (u8)i, gcm_wrap(dev->s.samp[i][D3DSAMP_ADDRESSU]), gcm_wrap(dev->s.samp[i][D3DSAMP_ADDRESSV]),
                               GCM_TEXTURE_CLAMP_TO_EDGE, 0, GCM_TEXTURE_ZFUNC_NEVER, 0);
            t->lastFence = im->fenceNext + 1;
        }
    }
    if ((d & (DIRTY_VS | DIRTY_VSCONST)) && dev->s.vs && dev->s.vs->program) {
        VpProg *vp = (VpProg *)dev->s.vs->program;
        if ((d & DIRTY_VS) || im->vpCur != vp) {
            rsxLoadVertexProgram(ctx, vp->vp, vp->ucode);
            im->vpCur = vp;
        }
        for (int i = 0; i < PS3_VS_CONSTS; i++)
            if (vp->c[i]) rsxSetVertexProgramParameter(ctx, vp->vp, vp->c[i], dev->s.vsc[i]);
    }
    if (d & (DIRTY_PS | DIRTY_PSCONST)) bind_fp(dev);
    im->dirty = 0;
}

// ---------------------------------------------------------------- comandi

void be_clear(IDirect3DDevice9 *dev, int x, int y, int w, int h, DWORD flags, D3DCOLOR color, float z, DWORD stencil)
{
    Ps3DeviceImpl *im = I(dev);
    apply_state(dev, 0);
    u32 mask = 0;
    if (flags & D3DCLEAR_TARGET) mask |= GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A;
    if ((flags & D3DCLEAR_ZBUFFER) && dev->s.ds) mask |= GCM_CLEAR_Z;
    if ((flags & D3DCLEAR_STENCIL) && dev->s.ds) mask |= GCM_CLEAR_S;
    if (!mask) return;
    rsxSetScissor(im->ctx, (u16)x, (u16)y, (u16)w, (u16)h);
    rsxSetClearColor(im->ctx, color);
    u32 zv = (u32)((z < 0 ? 0 : z > 1 ? 1 : z) * 16777215.0f + 0.5f);
    rsxSetClearDepthStencil(im->ctx, (zv << 8) | (stencil & 0xFF));
    rsxClearSurface(im->ctx, mask);
    im->dirty |= DIRTY_SCISSOR;
}

void be_draw(IDirect3DDevice9 *dev, D3DPRIMITIVETYPE type, UINT n, const void *data, UINT stride)
{
    Ps3DeviceImpl *im = I(dev);
    u32 gtype;
    switch (type) {
    case D3DPT_TRIANGLELIST: gtype = GCM_TYPE_TRIANGLES; break;
    case D3DPT_TRIANGLESTRIP: gtype = GCM_TYPE_TRIANGLE_STRIP; break;
    case D3DPT_TRIANGLEFAN: gtype = GCM_TYPE_TRIANGLE_FAN; break;
    case D3DPT_QUADLIST: gtype = GCM_TYPE_QUADS; break;
    case D3DPT_LINELIST: gtype = GCM_TYPE_LINES; break;
    case D3DPT_LINESTRIP: gtype = GCM_TYPE_LINE_STRIP; break;
    case D3DPT_POINTLIST: gtype = GCM_TYPE_POINTS; break;
    default: return;
    }
    if (!dev->s.ps || !dev->s.ps->program || !dev->s.vs) return;
    apply_state(dev, 1);
    int seg;
    u32 bytes = n * stride;
    u32 at = ring_alloc(dev, &im->vtx, bytes, &seg);
    if (at == 0xFFFFFFFFu) return;
    memcpy(im->vtx.base + at, data, bytes);
    __sync();
    u32 base = im->vtx.offset + at;
    int offPos = 0, offCol = 16, offTc = 32;
    if (dev->s.decl)
        for (int i = 0; i < dev->s.decl->count; i++) {
            const D3DVERTEXELEMENT9 &e = dev->s.decl->el[i];
            if (e.Usage == D3DDECLUSAGE_POSITION) offPos = e.Offset;
            else if (e.Usage == D3DDECLUSAGE_COLOR) offCol = e.Offset;
            else if (e.Usage == D3DDECLUSAGE_TEXCOORD) offTc = e.Offset;
        }
    rsxBindVertexArrayAttrib(im->ctx, GCM_VERTEX_ATTRIB_POS, 0, base + offPos, (u8)stride, 4, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_CELL);
    rsxBindVertexArrayAttrib(im->ctx, GCM_VERTEX_ATTRIB_COLOR0, 0, base + offCol, (u8)stride, 4, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_CELL);
    rsxBindVertexArrayAttrib(im->ctx, GCM_VERTEX_ATTRIB_TEX0, 0, base + offTc, (u8)stride, 4, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_CELL);
    rsxInvalidateVertexCache(im->ctx);
    rsxDrawVertexArray(im->ctx, gtype, 0, n);
    im->draws++;
}

void be_copy(IDirect3DDevice9 *dev, Ps3Resource *src, int sx, int sy, Ps3Resource *dst, int dx, int dy, int w, int h)
{
    Ps3DeviceImpl *im = I(dev);
    u8 mode = src->inMain ? (dst->inMain ? GCM_TRANSFER_MAIN_TO_MAIN : GCM_TRANSFER_MAIN_TO_LOCAL)
                          : (dst->inMain ? GCM_TRANSFER_LOCAL_TO_MAIN : GCM_TRANSFER_LOCAL_TO_LOCAL);
    gpu_sync(dev);   // il target deve essere finito
    rsxSetTransferImage(im->ctx, mode, dst->offset, dst->pitch, (u32)dx, (u32)dy, src->offset, src->pitch, (u32)sx, (u32)sy,
                        (u32)w, (u32)h, 4);
    rsxSetWaitForIdle(im->ctx);   // e la copia finita prima di leggerla come texture
    im->texInvalidate = 1;
    im->dirty |= DIRTY_TEXTURES;
    dst->lastFence = im->fenceNext + 1;
    im->copies++;
}

void be_backbuffer(IDirect3DDevice9 *dev, IDirect3DSurface9 *bb)
{
    u32 off, pitch;
    int w, h;
    void *cpu;
    plat_rsx_back(&off, &pitch, &w, &h, &cpu);
    bb->offset = off;
    bb->pitch = pitch;
    bb->width = (UINT)w;
    bb->height = (UINT)h;
    bb->bytes = pitch * (u32)h;
    bb->data = (u8 *)cpu;
    bb->inMain = 0;
    if (dev->s.rt == bb) be_dirty(dev, DIRTY_TARGET);
}

void be_present(IDirect3DDevice9 *dev)
{
    Ps3DeviceImpl *im = I(dev);
    __sync();
    rsxFlushBuffer(im->ctx);
    plat_rsx_flip();
    be_backbuffer(dev, dev->backBuffer);
}

// ---------------------------------------------------------------- avvio

int be_init(IDirect3DDevice9 *dev)
{
    Ps3DeviceImpl *im = new Ps3DeviceImpl();   // valori a zero
    im->ctx = (gcmContextData *)plat_rsx_context();
    im->dirty = DIRTY_ALL;
    im->fenceNext = label_value(LABEL_FENCE);
    im->syncLabel = label_value(LABEL_SYNC);
    im->staging = NULL;
    im->zScratch = NULL;
    im->texInvalidate = 1;
    im->vpCur = NULL;
    im->draws = im->fpNew = im->fpHits = im->copies = im->waits = 0;
    dev->impl = im;
    if (!im->ctx || ring_init(&im->vtx, VTX_RING) != 0 || ring_init(&im->fpr, FP_RING) != 0) {
        dev->impl = NULL;
        delete im;
        return -1;
    }
    im->staging = (u8 *)plat_rsx_main_alloc(STAGING_BYTES, 4096, &im->stagingOff);
    im->zScratch = (u32 *)rsxMemalign(128, 1920 * 1088 * 4);
    if (im->zScratch) rsxAddressToOffset(im->zScratch, &im->zScratchOff);
    gcmContextData *ctx = im->ctx;
    // stato di partenza
    for (int i = 0; i < 16; i++) rsxBindVertexArrayAttrib(ctx, (u8)i, 0, 0, 0, 0, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxSetShadeModel(ctx, GCM_SHADE_MODEL_SMOOTH);
    rsxSetFrontFace(ctx, GCM_FRONTFACE_CCW);
    rsxSetCullFaceEnable(ctx, GCM_FALSE);
    rsxSetDitherEnable(ctx, GCM_FALSE);
    rsxSetZControl(ctx, GCM_FALSE, GCM_TRUE, GCM_FALSE);
    rsxSetUserClipPlaneControl(ctx, GCM_USER_CLIP_PLANE_DISABLE, GCM_USER_CLIP_PLANE_DISABLE, GCM_USER_CLIP_PLANE_DISABLE,
                               GCM_USER_CLIP_PLANE_DISABLE, GCM_USER_CLIP_PLANE_DISABLE, GCM_USER_CLIP_PLANE_DISABLE);
    rsxSetColorMaskMrt(ctx, 0);
    return 0;
}

void be_shutdown(IDirect3DDevice9 *dev)
{
    Ps3DeviceImpl *im = I(dev);
    if (!im) return;
    be_idle(dev);
    for (int i = 0; i < 16; i++) rsxBindVertexArrayAttrib(im->ctx, (u8)i, 0, 0, 0, 0, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    for (int i = 0; i < 4; i++) rsxTextureControl(im->ctx, (u8)i, GCM_FALSE, 0, 12 << 8, GCM_TEXTURE_MAX_ANISO_1);
    rsxFlushBuffer(im->ctx);
    if (im->vtx.base) plat_rsx_main_free(im->vtx.base);
    if (im->fpr.base) plat_rsx_main_free(im->fpr.base);
    if (im->staging) plat_rsx_main_free(im->staging);
    if (im->zScratch) rsxFree(im->zScratch);
    delete im;
    dev->impl = NULL;
}

void be_stats(char *out, size_t n)
{
    IDirect3DDevice9 *d = d3dps3_current_device();
    if (!d || !d->impl) { snprintf(out, n, "rsx: -"); return; }
    Ps3DeviceImpl *im = I(d);
    snprintf(out, n, "rsx: %u draws, %u copies, %u new fp, %u fp hits, %u waits", im->draws, im->copies, im->fpNew, im->fpHits, im->waits);
    im->draws = im->copies = im->fpNew = im->fpHits = im->waits = 0;
}
#endif
