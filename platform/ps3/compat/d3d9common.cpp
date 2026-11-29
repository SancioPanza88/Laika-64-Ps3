// LAIKA 64 PS3 - parte comune dello strato Direct3D 9 / XDK (vedi d3d9ps3.h).
#include "d3d9impl.h"

#include <stdlib.h>
#include <string.h>

static IDirect3DDevice9 *s_dev;
static u32 s_shaderIds = 1;

IDirect3DDevice9 *d3dps3_current_device(void) { return s_dev; }

// ---------------------------------------------------------------- formati

static UINT bytes_per_pixel(D3DFORMAT f)
{
    switch (f) {
    case D3DFMT_A8: case D3DFMT_LIN_A8: case D3DFMT_L8: case D3DFMT_LIN_L8: return 1;
    case D3DFMT_R5G6B5: case D3DFMT_LIN_R5G6B5: case D3DFMT_A4R4G4B4: case D3DFMT_LIN_A4R4G4B4:
    case D3DFMT_A1R5G5B5: case D3DFMT_LIN_A1R5G5B5: return 2;
    default: return 4;
    }
}

static int is_dxt(D3DFORMAT f)
{
    return f == D3DFMT_LIN_DXT1 || f == D3DFMT_LIN_DXT3 || f == D3DFMT_LIN_DXT5 || f == D3DFMT_DXT1 || f == D3DFMT_DXT3 ||
           f == D3DFMT_DXT5;
}

UINT d3dps3_pitch(D3DFORMAT fmt, UINT w)
{
    if (is_dxt(fmt)) {
        UINT blk = (fmt == D3DFMT_LIN_DXT1 || fmt == D3DFMT_DXT1) ? 8 : 16;
        return ((w + 3) / 4) * blk;
    }
    return (w * bytes_per_pixel(fmt) + 63) & ~63u;
}

static UINT surface_bytes(D3DFORMAT fmt, UINT w, UINT h, UINT pitch)
{
    if (is_dxt(fmt)) return pitch * ((h + 3) / 4);
    return pitch * h;
}

// ---------------------------------------------------------------- risorse

Ps3Resource::Ps3Resource()
    : kind(0), refs(1), format(D3DFMT_UNKNOWN), width(0), height(0), pitch(0), bytes(0), usage(0), data(0), offset(0), mem(PS3MEM_NONE),
      inMain(0), lastFence(0), staging(0)
{
}

Ps3Resource::~Ps3Resource()
{
    if (mem == PS3MEM_VRAM || mem == PS3MEM_MAIN) be_free(this);
}

ULONG Ps3Resource::Release()
{
    int r = --refs;
    if (r <= 0) {
        IDirect3DDevice9 *d = s_dev;
        if (d) {
            // nulla deve restare legato al dispositivo
            for (int i = 0; i < PS3_MAX_SAMPLERS; i++)
                if (d->s.tex[i] == this) d->s.tex[i] = NULL;
            if (d->s.rt == this) d->s.rt = NULL;
            if (d->s.ds == this) d->s.ds = NULL;
        }
        delete this;
        return 0;
    }
    return (ULONG)r;
}

HRESULT IDirect3DTexture9::LockRect(UINT level, D3DLOCKED_RECT *lr, const RECT *rect, DWORD flags)
{
    (void)level;
    if (!data) return E_FAIL;
    u8 *base = data;
    if (flags & D3DLOCK_READONLY) {
        base = be_cpu_read(s_dev, this);
        if (!base) return E_FAIL;
    }
    lr->Pitch = (INT)pitch;
    lr->pBits = base;
    if (rect) {
        UINT bpp = bytes_per_pixel(format);
        lr->pBits = base + rect->top * pitch + rect->left * bpp;
    }
    if (!(flags & D3DLOCK_READONLY)) usage |= 0x80000000u;   // scritta: da segnalare all'Unlock
    return S_OK;
}

HRESULT IDirect3DTexture9::UnlockRect(UINT level)
{
    (void)level;
    if (usage & 0x80000000u) {
        usage &= ~0x80000000u;
        be_written(s_dev, this);
    }
    return S_OK;
}

void IDirect3DTexture9::BlockUntilNotBusy()
{
    if (s_dev && lastFence) be_wait(s_dev, lastFence);
}

HRESULT IDirect3DTexture9::GetLevelDesc(UINT level, D3DSURFACE_DESC *d)
{
    (void)level;
    memset(d, 0, sizeof(*d));
    d->Format = format;
    d->Width = width;
    d->Height = height;
    d->Usage = usage & 0x7FFFFFFFu;
    return S_OK;
}

HRESULT IDirect3DSurface9::GetDesc(D3DSURFACE_DESC *d)
{
    memset(d, 0, sizeof(*d));
    d->Format = format;
    d->Width = width;
    d->Height = height;
    return S_OK;
}

HRESULT IDirect3DSurface9::LockRect(D3DLOCKED_RECT *lr, const RECT *rect, DWORD flags)
{
    (void)flags;
    u8 *base = be_cpu_read(s_dev, this);
    if (!base) return E_FAIL;
    lr->Pitch = (INT)pitch;
    lr->pBits = base + (rect ? rect->top * pitch + rect->left * 4 : 0);
    return S_OK;
}

HRESULT IDirect3DSurface9::UnlockRect() { return S_OK; }

IDirect3DPixelShader9::IDirect3DPixelShader9() : refs(1), type(0), variant(0), id(s_shaderIds++), program(0)
{
    memset(k, 0, sizeof(k));
}

ULONG IDirect3DPixelShader9::Release()
{
    int r = --refs;
    if (r <= 0) {
        if (s_dev && s_dev->s.ps == this) s_dev->s.ps = NULL;
        be_shader_free(this);
        delete this;
        return 0;
    }
    return (ULONG)r;
}

ULONG IDirect3DVertexShader9::Release()
{
    int r = --refs;
    if (r <= 0) {
        if (s_dev && s_dev->s.vs == this) s_dev->s.vs = NULL;
        delete this;
        return 0;
    }
    return (ULONG)r;
}

ULONG IDirect3DVertexDeclaration9::Release()
{
    int r = --refs;
    if (r <= 0) {
        if (s_dev && s_dev->s.decl == this) s_dev->s.decl = NULL;
        delete this;
        return 0;
    }
    return (ULONG)r;
}

// ---------------------------------------------------------------- dispositivo

IDirect3DDevice9::IDirect3DDevice9() : backBuffer(0), impl(0)
{
    memset(&s, 0, sizeof(s));
    s.rs[D3DRS_ZENABLE] = TRUE;
    s.rs[D3DRS_ZWRITEENABLE] = TRUE;
    s.rs[D3DRS_ZFUNC] = D3DCMP_LESSEQUAL;
    s.rs[D3DRS_SRCBLEND] = D3DBLEND_ONE;
    s.rs[D3DRS_DESTBLEND] = D3DBLEND_ZERO;
    s.rs[D3DRS_BLENDOP] = D3DBLENDOP_ADD;
    s.rs[D3DRS_CULLMODE] = D3DCULL_CCW;
    s.rs[D3DRS_ALPHAFUNC] = D3DCMP_ALWAYS;
    s.rs[D3DRS_COLORWRITEENABLE] = D3DCOLORWRITEENABLE_ALL;
    s.rs[D3DRS_BLENDFACTOR] = 0xFFFFFFFFu;
    for (int i = 0; i < PS3_MAX_SAMPLERS; i++) {
        s.samp[i][D3DSAMP_ADDRESSU] = D3DTADDRESS_WRAP;
        s.samp[i][D3DSAMP_ADDRESSV] = D3DTADDRESS_WRAP;
        s.samp[i][D3DSAMP_ADDRESSW] = D3DTADDRESS_WRAP;
        s.samp[i][D3DSAMP_MAGFILTER] = D3DTEXF_POINT;
        s.samp[i][D3DSAMP_MINFILTER] = D3DTEXF_POINT;
        s.samp[i][D3DSAMP_MIPFILTER] = D3DTEXF_NONE;
    }
}

IDirect3DDevice9::~IDirect3DDevice9() {}

IDirect3DDevice9 *d3dps3_create_device(void)
{
    IDirect3DDevice9 *d = new IDirect3DDevice9;
    s_dev = d;
    d->backBuffer = new IDirect3DSurface9;
    d->backBuffer->isBackBuffer = 1;
    d->backBuffer->format = D3DFMT_A8R8G8B8;
    d->backBuffer->mem = PS3MEM_EXTERNAL;
    d->backBuffer->refs = 1000000;   // il dispositivo ne tiene sempre uno
    if (be_init(d) != 0) {
        delete d->backBuffer;
        delete d;
        s_dev = NULL;
        return NULL;
    }
    be_backbuffer(d, d->backBuffer);
    d->s.rt = d->backBuffer;
    d->s.vp.Width = d->backBuffer->width;
    d->s.vp.Height = d->backBuffer->height;
    d->s.vp.MaxZ = 1.0f;
    be_dirty(d, DIRTY_ALL);
    return d;
}

void d3dps3_destroy_device(IDirect3DDevice9 *d)
{
    if (!d) return;
    be_idle(d);
    be_shutdown(d);
    delete d->backBuffer;
    if (s_dev == d) s_dev = NULL;
    delete d;
}

static HRESULT make_resource(Ps3Resource *r, UINT w, UINT h, D3DFORMAT fmt, DWORD usage, int preferMain)
{
    r->width = w;
    r->height = h;
    r->format = fmt;
    r->usage = usage;
    r->pitch = d3dps3_pitch(fmt, w);
    r->bytes = surface_bytes(fmt, w, h, r->pitch);
    if (be_alloc(r, preferMain) != 0) return E_OUTOFMEMORY;
    return S_OK;
}

HRESULT IDirect3DDevice9::CreateTexture(UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture9 **out,
                                        HANDLE *shared)
{
    (void)levels; (void)pool; (void)shared;
    *out = NULL;
    if (!w || !h || w > 4096 || h > 4096) return D3DERR_INVALIDCALL;
    IDirect3DTexture9 *t = new IDirect3DTexture9;
    // CPU_CACHED_MEMORY: destinazioni di Resolve lette dalla CPU (memoria principale)
    if (FAILED(make_resource(t, w, h, fmt, usage, (usage & D3DUSAGE_CPU_CACHED_MEMORY) != 0))) {
        delete t;
        return E_OUTOFMEMORY;
    }
    *out = t;
    return S_OK;
}

HRESULT IDirect3DDevice9::CreateRenderTarget(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL lockable,
                                             IDirect3DSurface9 **out, const D3DSURFACE_PARAMETERS *p)
{
    (void)ms; (void)q; (void)lockable; (void)p;
    *out = NULL;
    IDirect3DSurface9 *s_ = new IDirect3DSurface9;
    if (FAILED(make_resource(s_, w, h, fmt == D3DFMT_X8R8G8B8 ? D3DFMT_A8R8G8B8 : fmt, D3DUSAGE_RENDERTARGET, 0))) {
        delete s_;
        return E_OUTOFMEMORY;
    }
    *out = s_;
    return S_OK;
}

HRESULT IDirect3DDevice9::CreateDepthStencilSurface(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL discard,
                                                    IDirect3DSurface9 **out, const D3DSURFACE_PARAMETERS *p)
{
    (void)ms; (void)q; (void)discard; (void)p; (void)fmt;
    *out = NULL;
    IDirect3DSurface9 *s_ = new IDirect3DSurface9;
    s_->isDepth = 1;
    if (FAILED(make_resource(s_, w, h, D3DFMT_D24S8, D3DUSAGE_DEPTHSTENCIL, 0))) {
        delete s_;
        return E_OUTOFMEMORY;
    }
    *out = s_;
    return S_OK;
}

HRESULT IDirect3DDevice9::CreateVertexDeclaration(const D3DVERTEXELEMENT9 *el, IDirect3DVertexDeclaration9 **out)
{
    IDirect3DVertexDeclaration9 *d = new IDirect3DVertexDeclaration9;
    while (el[d->count].Stream != 0xFF && d->count < 16) {
        d->el[d->count] = el[d->count];
        d->count++;
    }
    *out = d;
    return S_OK;
}

HRESULT IDirect3DDevice9::CreatePixelShader(const DWORD *code, IDirect3DPixelShader9 **out)
{
    (void)code;
    *out = NULL;
    return E_FAIL;   // niente microcodice Xenos sul PS3: d3dps3_pixel_shader
}

HRESULT IDirect3DDevice9::CreateVertexShader(const DWORD *code, IDirect3DVertexShader9 **out)
{
    (void)code;
    *out = d3dps3_vertex_shader(this);
    return *out ? S_OK : E_FAIL;
}

IDirect3DPixelShader9 *d3dps3_pixel_shader(IDirect3DDevice9 *dev, int type, int variant)
{
    IDirect3DPixelShader9 *ps = new IDirect3DPixelShader9;
    ps->type = type;
    ps->variant = variant;
    if (be_shader_load(dev, ps) != 0) {
        delete ps;
        return NULL;
    }
    return ps;
}

IDirect3DVertexShader9 *d3dps3_vertex_shader(IDirect3DDevice9 *dev)
{
    IDirect3DVertexShader9 *vs = new IDirect3DVertexShader9;
    if (be_vshader_load(dev, vs) != 0) {
        delete vs;
        return NULL;
    }
    return vs;
}

HRESULT IDirect3DDevice9::GetBackBuffer(UINT swap, UINT idx, D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **out)
{
    (void)swap; (void)idx; (void)type;
    *out = backBuffer;
    return S_OK;
}

HRESULT IDirect3DDevice9::GetRenderTarget(DWORD idx, IDirect3DSurface9 **out)
{
    (void)idx;
    *out = s.rt;
    if (s.rt) s.rt->AddRef();
    return S_OK;
}

HRESULT IDirect3DDevice9::GetDepthStencilSurface(IDirect3DSurface9 **out)
{
    *out = s.ds;
    if (s.ds) s.ds->AddRef();
    return s.ds ? S_OK : E_FAIL;
}

HRESULT IDirect3DDevice9::SetRenderTarget(DWORD idx, IDirect3DSurface9 *sf)
{
    if (idx != 0) return S_OK;
    if (s.rt != sf) {
        s.rt = sf;
        be_dirty(this, DIRTY_TARGET);
        // come D3D9: il viewport torna a coprire tutto il target
        if (sf) {
            s.vp.X = s.vp.Y = 0;
            s.vp.Width = sf->width;
            s.vp.Height = sf->height;
            s.vp.MinZ = 0.0f;
            s.vp.MaxZ = 1.0f;
            s.scissor.left = s.scissor.top = 0;
            s.scissor.right = (LONG)sf->width;
            s.scissor.bottom = (LONG)sf->height;
            be_dirty(this, DIRTY_VIEWPORT | DIRTY_SCISSOR);
        }
    }
    return S_OK;
}

HRESULT IDirect3DDevice9::SetDepthStencilSurface(IDirect3DSurface9 *sf)
{
    if (s.ds != sf) {
        s.ds = sf;
        be_dirty(this, DIRTY_TARGET | DIRTY_DEPTH);
    }
    return S_OK;
}

HRESULT IDirect3DDevice9::SetRenderState(D3DRENDERSTATETYPE st, DWORD v)
{
    if ((unsigned)st >= D3DRS_MAX) return S_OK;
    if (s.rs[st] == v) return S_OK;
    s.rs[st] = v;
    switch (st) {
    case D3DRS_ZENABLE: case D3DRS_ZWRITEENABLE: case D3DRS_ZFUNC: case D3DRS_DEPTHBIAS: case D3DRS_SLOPESCALEDEPTHBIAS:
        be_dirty(this, DIRTY_DEPTH);
        break;
    case D3DRS_ALPHATESTENABLE: case D3DRS_ALPHAREF: case D3DRS_ALPHAFUNC:
        be_dirty(this, DIRTY_ALPHATEST);
        break;
    case D3DRS_SRCBLEND: case D3DRS_DESTBLEND: case D3DRS_ALPHABLENDENABLE: case D3DRS_BLENDOP: case D3DRS_BLENDFACTOR:
    case D3DRS_SEPARATEALPHABLENDENABLE: case D3DRS_SRCBLENDALPHA: case D3DRS_DESTBLENDALPHA: case D3DRS_BLENDOPALPHA:
    case D3DRS_COLORWRITEENABLE:
        be_dirty(this, DIRTY_BLEND);
        break;
    case D3DRS_SCISSORTESTENABLE:
        be_dirty(this, DIRTY_SCISSOR);
        break;
    default:
        be_dirty(this, DIRTY_RASTER);
        break;
    }
    return S_OK;
}

HRESULT IDirect3DDevice9::GetRenderState(D3DRENDERSTATETYPE st, DWORD *v)
{
    *v = (unsigned)st < D3DRS_MAX ? s.rs[st] : 0;
    return S_OK;
}

HRESULT IDirect3DDevice9::SetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE st, DWORD v)
{
    if (sampler >= PS3_MAX_SAMPLERS || (unsigned)st >= D3DSAMP_MAX) return S_OK;
    if (s.samp[sampler][st] != v) {
        s.samp[sampler][st] = v;
        be_dirty(this, DIRTY_TEXTURES);
    }
    return S_OK;
}

HRESULT IDirect3DDevice9::SetTexture(DWORD stage, IDirect3DBaseTexture9 *t)
{
    if (stage >= PS3_MAX_SAMPLERS) return S_OK;
    if (s.tex[stage] != t) {
        s.tex[stage] = t;
        be_dirty(this, DIRTY_TEXTURES);
    }
    return S_OK;
}

HRESULT IDirect3DDevice9::SetPixelShader(IDirect3DPixelShader9 *ps)
{
    if (s.ps != ps) {
        s.ps = ps;
        be_dirty(this, DIRTY_PS | DIRTY_PSCONST);
    }
    return S_OK;
}

HRESULT IDirect3DDevice9::SetVertexShader(IDirect3DVertexShader9 *vs)
{
    if (s.vs != vs) {
        s.vs = vs;
        be_dirty(this, DIRTY_VS | DIRTY_VSCONST);
    }
    return S_OK;
}

HRESULT IDirect3DDevice9::SetVertexDeclaration(IDirect3DVertexDeclaration9 *d)
{
    s.decl = d;
    return S_OK;
}

HRESULT IDirect3DDevice9::SetPixelShaderConstantF(UINT start, const float *data, UINT count)
{
    for (UINT i = 0; i < count && start + i < PS3_PS_CONSTS; i++) {
        if (memcmp(s.psc[start + i], data + i * 4, 16)) {
            memcpy(s.psc[start + i], data + i * 4, 16);
            be_dirty(this, DIRTY_PSCONST);
        }
    }
    return S_OK;
}

HRESULT IDirect3DDevice9::SetVertexShaderConstantF(UINT start, const float *data, UINT count)
{
    for (UINT i = 0; i < count && start + i < PS3_VS_CONSTS; i++) {
        if (memcmp(s.vsc[start + i], data + i * 4, 16)) {
            memcpy(s.vsc[start + i], data + i * 4, 16);
            be_dirty(this, DIRTY_VSCONST);
        }
    }
    return S_OK;
}

HRESULT IDirect3DDevice9::SetViewport(const D3DVIEWPORT9 *vp)
{
    s.vp = *vp;
    be_dirty(this, DIRTY_VIEWPORT);
    return S_OK;
}

HRESULT IDirect3DDevice9::GetViewport(D3DVIEWPORT9 *vp)
{
    *vp = s.vp;
    return S_OK;
}

HRESULT IDirect3DDevice9::SetScissorRect(const RECT *r)
{
    s.scissor = *r;
    be_dirty(this, DIRTY_SCISSOR);
    return S_OK;
}

// Clear: come sulla 360 resta dentro lo scissor quando è attivo
HRESULT IDirect3DDevice9::Clear(DWORD count, const D3DRECT *rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil)
{
    if (!s.rt) return E_FAIL;
    int W = (int)s.rt->width, H = (int)s.rt->height;
    int bx0 = 0, by0 = 0, bx1 = W, by1 = H;
    if (s.rs[D3DRS_SCISSORTESTENABLE]) {
        bx0 = s.scissor.left > 0 ? s.scissor.left : 0;
        by0 = s.scissor.top > 0 ? s.scissor.top : 0;
        bx1 = s.scissor.right < W ? s.scissor.right : W;
        by1 = s.scissor.bottom < H ? s.scissor.bottom : H;
    }
    if (!count || !rects) {
        if (bx1 > bx0 && by1 > by0) be_clear(this, bx0, by0, bx1 - bx0, by1 - by0, flags, color, z, stencil);
        return S_OK;
    }
    for (DWORD i = 0; i < count; i++) {
        int x0 = rects[i].x1 > bx0 ? rects[i].x1 : bx0, y0 = rects[i].y1 > by0 ? rects[i].y1 : by0;
        int x1 = rects[i].x2 < bx1 ? rects[i].x2 : bx1, y1 = rects[i].y2 < by1 ? rects[i].y2 : by1;
        if (x1 > x0 && y1 > y0) be_clear(this, x0, y0, x1 - x0, y1 - y0, flags, color, z, stencil);
    }
    return S_OK;
}

HRESULT IDirect3DDevice9::DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT primCount, const void *data, UINT stride)
{
    UINT v;
    switch (type) {
    case D3DPT_TRIANGLELIST: v = primCount * 3; break;
    case D3DPT_TRIANGLESTRIP: case D3DPT_TRIANGLEFAN: v = primCount + 2; break;
    case D3DPT_LINELIST: v = primCount * 2; break;
    case D3DPT_LINESTRIP: v = primCount + 1; break;
    case D3DPT_POINTLIST: v = primCount; break;
    case D3DPT_RECTLIST: v = primCount * 3; break;
    case D3DPT_QUADLIST: v = primCount * 4; break;
    default: return E_FAIL;
    }
    if (!primCount || !s.rt) return S_OK;
    be_draw(this, type, v, data, stride);
    return S_OK;
}

HRESULT IDirect3DDevice9::Resolve(DWORD flags, const D3DRECT *src, IDirect3DBaseTexture9 *dst, const D3DPOINT *dstPoint, UINT level,
                                  UINT slice, const D3DVECTOR4 *clearColor, float clearZ, DWORD clearStencil,
                                  const D3DRESOLVE_PARAMETERS *params)
{
    (void)level; (void)slice; (void)params;
    Ps3Resource *from = (flags & D3DRESOLVE_DEPTHSTENCIL) ? (Ps3Resource *)s.ds : (Ps3Resource *)s.rt;
    if (!from || !dst) return E_FAIL;
    int sx = 0, sy = 0, w = (int)from->width, h = (int)from->height;
    if (src) {
        sx = src->x1;
        sy = src->y1;
        w = src->x2 - src->x1;
        h = src->y2 - src->y1;
    }
    int dx = dstPoint ? dstPoint->x : 0, dy = dstPoint ? dstPoint->y : 0;
    if (dx + w > (int)dst->width) w = (int)dst->width - dx;
    if (dy + h > (int)dst->height) h = (int)dst->height - dy;
    if (sx + w > (int)from->width) w = (int)from->width - sx;
    if (sy + h > (int)from->height) h = (int)from->height - sy;
    if (w > 0 && h > 0) be_copy(this, from, sx, sy, dst, dx, dy, w, h);
    if (flags & (D3DRESOLVE_CLEARRENDERTARGET | D3DRESOLVE_CLEARDEPTHSTENCIL)) {
        D3DCOLOR c = 0;
        if (clearColor) {
            int r = (int)(clearColor->x * 255.0f + 0.5f), g = (int)(clearColor->y * 255.0f + 0.5f);
            int b = (int)(clearColor->z * 255.0f + 0.5f), a = (int)(clearColor->w * 255.0f + 0.5f);
            c = D3DCOLOR_ARGB(a, r, g, b);
        }
        Clear(0, NULL, ((flags & D3DRESOLVE_CLEARRENDERTARGET) ? D3DCLEAR_TARGET : 0) |
                           ((flags & D3DRESOLVE_CLEARDEPTHSTENCIL) ? D3DCLEAR_ZBUFFER : 0), c, clearZ, clearStencil);
    }
    return S_OK;
}

HRESULT IDirect3DDevice9::Present(const RECT *a, const RECT *b, void *wnd, void *region)
{
    (void)a; (void)b; (void)wnd; (void)region;
    be_present(this);
    return S_OK;
}

DWORD IDirect3DDevice9::InsertFence() { return be_fence(this); }
void IDirect3DDevice9::BlockOnFence(DWORD f) { be_wait(this, f); }
BOOL IDirect3DDevice9::IsFencePending(DWORD f) { return !be_fence_done(this, f); }
void IDirect3DDevice9::BlockUntilIdle() { be_idle(this); }

void IDirect3DDevice9::InvalidateGpuCache(void *addr, DWORD size, DWORD flags)
{
    (void)addr; (void)size; (void)flags;
    be_written(this, NULL);
}

void d3dps3_stats(char *out, size_t n) { be_stats(out, n); }

void d3dps3_refresh_backbuffer(IDirect3DDevice9 *dev)
{
    if (dev) be_backbuffer(dev, dev->backBuffer);
}

// ---------------------------------------------------------------- XG

UINT XGSetTextureHeader(UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, UINT baseOffset, UINT mipOffset,
                        UINT pitch, IDirect3DTexture9 *tex, UINT *baseSize, UINT *mipSize)
{
    (void)levels; (void)pool; (void)baseOffset; (void)mipOffset;
    tex->width = w;
    tex->height = h;
    tex->format = fmt;
    tex->usage = usage;
    tex->pitch = pitch ? pitch : d3dps3_pitch(fmt, w);
    tex->bytes = surface_bytes(fmt, w, h, tex->pitch);
    tex->mem = PS3MEM_EXTERNAL;
    if (baseSize) *baseSize = tex->bytes;
    if (mipSize) *mipSize = 0;
    return tex->bytes;
}

void d3dps3_external_address(Ps3Resource *r, void *addr);   // d3d9rsx.cpp / d3d9soft.cpp

void XGOffsetResourceAddress(IDirect3DTexture9 *tex, void *addr)
{
    tex->data = (u8 *)addr;
    d3dps3_external_address(tex, addr);
}

// Sul PS3 le texture sono lineari: "togliere la tassellatura" è una copia di righe.
void XGUntileSurface(void *dst, UINT dstPitch, const POINT *dstPoint, const void *src, UINT srcW, UINT srcH, const RECT *srcRect,
                     UINT texelPitch)
{
    UINT spitch = (srcW * texelPitch + 63) & ~63u;
    UINT x0 = 0, y0 = 0, x1 = srcW, y1 = srcH;
    if (srcRect) {
        x0 = (UINT)srcRect->left;
        y0 = (UINT)srcRect->top;
        x1 = (UINT)srcRect->right;
        y1 = (UINT)srcRect->bottom;
    }
    UINT dx = dstPoint ? (UINT)dstPoint->x : 0, dy = dstPoint ? (UINT)dstPoint->y : 0;
    for (UINT y = y0; y < y1; y++)
        memcpy((u8 *)dst + (dy + (y - y0)) * dstPitch + dx * texelPitch, (const u8 *)src + y * spitch + x0 * texelPitch,
               (x1 - x0) * texelPitch);
}

// ---------------------------------------------------------------- Win32: thread e sincronizzazione

enum { H_THREAD = 1, H_SEM, H_EVENT };

struct Ps3Handle
{
    int type;
    // thread
    plat_thread_t thread;
    LPTHREAD_START_ROUTINE fn;
    LPVOID arg;
    int started, joined;
    SIZE_T stack;
    // semaforo / evento
    plat_sem_t sem;
    plat_mutex_t lock;
    volatile int signaled;
    int manual;
};

static void thread_entry(void *a)
{
    Ps3Handle *h = (Ps3Handle *)a;
    h->fn(h->arg);
}

HANDLE CreateThread(void *attr, SIZE_T stack, LPTHREAD_START_ROUTINE fn, LPVOID arg, DWORD flags, DWORD *id)
{
    (void)attr;
    Ps3Handle *h = new Ps3Handle;
    memset(h, 0, sizeof(*h));
    h->type = H_THREAD;
    h->fn = fn;
    h->arg = arg;
    h->stack = stack ? stack : 64 * 1024;
    if (id) *id = 1;
    if (!(flags & CREATE_SUSPENDED)) ResumeThread(h);
    return h;
}

DWORD ResumeThread(HANDLE h)
{
    if (!h || h->type != H_THREAD || h->started) return 0;
    h->started = 1;
    int kb = (int)((h->stack + 1023) / 1024);
    if (kb < 64) kb = 64;
    if (plat_thread_start_joinable(&h->thread, thread_entry, h, "laika_worker", kb, 0) != 0) h->started = 0;
    return 1;
}

HANDLE CreateSemaphore(void *attr, LONG initial, LONG max, const char *name)
{
    (void)attr; (void)max; (void)name;
    Ps3Handle *h = new Ps3Handle;
    memset(h, 0, sizeof(*h));
    h->type = H_SEM;
    plat_sem_init(&h->sem, initial);
    return h;
}

BOOL ReleaseSemaphore(HANDLE h, LONG count, LONG *prev)
{
    if (prev) *prev = 0;
    if (!h || h->type != H_SEM) return FALSE;
    for (LONG i = 0; i < count; i++) plat_sem_post(&h->sem);
    return TRUE;
}

HANDLE CreateEvent(void *attr, BOOL manualReset, BOOL initial, const char *name)
{
    (void)attr; (void)name;
    Ps3Handle *h = new Ps3Handle;
    memset(h, 0, sizeof(*h));
    h->type = H_EVENT;
    h->manual = manualReset;
    h->signaled = initial;
    plat_sem_init(&h->sem, 0);
    return h;
}

BOOL SetEvent(HANDLE h)
{
    if (!h || h->type != H_EVENT) return FALSE;
    h->signaled = 1;
    __sync_synchronize();
    plat_sem_post(&h->sem);
    return TRUE;
}

BOOL ResetEvent(HANDLE h)
{
    if (!h || h->type != H_EVENT) return FALSE;
    h->signaled = 0;
    return TRUE;
}

DWORD WaitForSingleObject(HANDLE h, DWORD ms)
{
    if (!h) return WAIT_OBJECT_0;
    if (h->type == H_THREAD) {
        if (h->started && !h->joined) {
            plat_thread_join(&h->thread);
            h->joined = 1;
        }
        return WAIT_OBJECT_0;
    }
    if (h->type == H_SEM) return plat_sem_wait(&h->sem, ms == INFINITE ? -1 : (int)ms) == 0 ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
    // evento: il semaforo sveglia, il flag dice se è segnalato
    uint64_t end = plat_ticks_ms() + (ms == INFINITE ? 0 : ms);
    for (;;) {
        if (h->signaled) {
            if (!h->manual) h->signaled = 0;
            return WAIT_OBJECT_0;
        }
        int left = ms == INFINITE ? 50 : (int)(end - plat_ticks_ms());
        if (ms != INFINITE && left <= 0) return WAIT_TIMEOUT;
        plat_sem_wait(&h->sem, left > 50 ? 50 : left);
    }
}

BOOL CloseHandle(HANDLE h)
{
    if (!h) return FALSE;
    if (h->type == H_THREAD) {
        if (h->started && !h->joined) plat_thread_join(&h->thread);
    } else {
        plat_sem_destroy(&h->sem);
    }
    delete h;
    return TRUE;
}

void *XPhysicalAlloc(SIZE_T bytes, ULONG_PTR maxAddr, ULONG_PTR align, DWORD protect)
{
    (void)maxAddr; (void)protect;
    return d3dps3_gpu_alloc((u32)bytes, (u32)(align < 128 ? 128 : align));
}

void XPhysicalFree(void *p) { d3dps3_gpu_free(p); }
