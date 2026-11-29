// LAIKA 64 PS3 - motore software dello strato Direct3D (solo per le prove su PC).
// Rasterizza i triangoli con gli stessi shader del PS3 riscritti in C++ (il combiner con le
// stesse formule di fp_comb.fcg), così si può verificare il renderer della 360 portato senza RSX.
#if !defined(H64_PS3)
#include "d3d9impl.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

struct V4 { float x, y, z, w; };

static inline V4 v4(float x, float y, float z, float w) { V4 r = { x, y, z, w }; return r; }
static inline V4 add(V4 a, V4 b) { return v4(a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w); }
static inline V4 sub(V4 a, V4 b) { return v4(a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w); }
static inline V4 mul(V4 a, float s) { return v4(a.x * s, a.y * s, a.z * s, a.w * s); }
static inline V4 mulv(V4 a, V4 b) { return v4(a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w); }
static inline float sat(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static inline V4 sat4(V4 a) { return v4(sat(a.x), sat(a.y), sat(a.z), sat(a.w)); }
static inline float fracf(float v) { return v - floorf(v); }

static u32 s_fence, s_draws, s_pixels;

int be_init(IDirect3DDevice9 *dev) { (void)dev; return 0; }
void be_shutdown(IDirect3DDevice9 *dev) { (void)dev; }

int be_alloc(Ps3Resource *r, int preferMain)
{
    (void)preferMain;
    void *p = NULL;
    if (posix_memalign(&p, 128, r->bytes ? r->bytes : 64) != 0) return -1;
    memset(p, 0, r->bytes);
    r->data = (u8 *)p;
    r->mem = PS3MEM_MAIN;
    return 0;
}

void be_free(Ps3Resource *r)
{
    free(r->data);
    r->data = NULL;
    r->mem = PS3MEM_NONE;
}

void *d3dps3_gpu_alloc(u32 bytes, u32 align)
{
    void *p = NULL;
    if (posix_memalign(&p, align < 128 ? 128 : align, bytes) != 0) return NULL;
    return p;
}

void d3dps3_gpu_free(void *p) { free(p); }
void d3dps3_external_address(Ps3Resource *r, void *addr) { (void)r; (void)addr; }

void be_dirty(IDirect3DDevice9 *dev, u32 bits) { (void)dev; (void)bits; }
DWORD be_fence(IDirect3DDevice9 *dev) { (void)dev; return ++s_fence; }
void be_wait(IDirect3DDevice9 *dev, DWORD f) { (void)dev; (void)f; }
int be_fence_done(IDirect3DDevice9 *dev, DWORD f) { (void)dev; (void)f; return 1; }
void be_idle(IDirect3DDevice9 *dev) { (void)dev; }
u8 *be_cpu_read(IDirect3DDevice9 *dev, Ps3Resource *r) { (void)dev; return r->data; }
void be_written(IDirect3DDevice9 *dev, Ps3Resource *r) { (void)dev; (void)r; }
int be_shader_load(IDirect3DDevice9 *dev, IDirect3DPixelShader9 *ps) { (void)dev; (void)ps; return 0; }
void be_shader_free(IDirect3DPixelShader9 *ps) { (void)ps; }
int be_vshader_load(IDirect3DDevice9 *dev, IDirect3DVertexShader9 *vs) { (void)dev; (void)vs; return 0; }

void be_stats(char *out, size_t n)
{
    snprintf(out, n, "soft: %u draws, %u pixels", s_draws, s_pixels);
    s_draws = s_pixels = 0;
}

void be_backbuffer(IDirect3DDevice9 *dev, IDirect3DSurface9 *bb)
{
    (void)dev;
    fb_t *fb = plat_backbuffer();
    bb->width = (UINT)fb->w;
    bb->height = (UINT)fb->h;
    bb->pitch = (UINT)fb->w * 4;
    bb->bytes = bb->pitch * bb->height;
    bb->data = (u8 *)fb->px;
}

void be_present(IDirect3DDevice9 *dev)
{
    (void)dev;
    plat_present();
}

void be_clear(IDirect3DDevice9 *dev, int x, int y, int w, int h, DWORD flags, D3DCOLOR color, float z, DWORD stencil)
{
    if ((flags & D3DCLEAR_TARGET) && dev->s.rt && dev->s.rt->data) {
        Ps3Resource *r = dev->s.rt;
        for (int yy = y; yy < y + h && yy < (int)r->height; yy++) {
            u32 *row = (u32 *)(r->data + yy * r->pitch);
            for (int xx = x; xx < x + w && xx < (int)r->width; xx++) row[xx] = color;
        }
    }
    if ((flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) && dev->s.ds && dev->s.ds->data) {
        Ps3Resource *r = dev->s.ds;
        u32 v = ((u32)(sat(z) * 16777215.0f + 0.5f) << 8) | (stencil & 0xFF);
        for (int yy = y; yy < y + h && yy < (int)r->height; yy++) {
            u32 *row = (u32 *)(r->data + yy * r->pitch);
            for (int xx = x; xx < x + w && xx < (int)r->width; xx++) row[xx] = v;
        }
    }
}

void be_copy(IDirect3DDevice9 *dev, Ps3Resource *src, int sx, int sy, Ps3Resource *dst, int dx, int dy, int w, int h)
{
    (void)dev;
    if (!src->data || !dst->data) return;
    for (int y = 0; y < h; y++)
        memmove(dst->data + (dy + y) * dst->pitch + dx * 4, src->data + (sy + y) * src->pitch + sx * 4, (size_t)w * 4);
}

// ---------------------------------------------------------------- texture

static V4 texel(const Ps3Resource *t, int x, int y)
{
    if (t->format == D3DFMT_LIN_DXT1 || t->format == D3DFMT_LIN_DXT3 || t->format == D3DFMT_LIN_DXT5)
        return v4(1, 0, 1, 1);   // le prove su PC non usano pacchetti HD
    u32 c = *(const u32 *)(t->data + y * t->pitch + x * 4);
    return v4(((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f, (c >> 24) / 255.0f);
}

static int address(int i, int n, DWORD mode)
{
    if (mode == D3DTADDRESS_WRAP) { i %= n; if (i < 0) i += n; return i; }
    if (mode == D3DTADDRESS_MIRROR) {
        int p = n * 2;
        i %= p;
        if (i < 0) i += p;
        return i < n ? i : p - 1 - i;
    }
    return i < 0 ? 0 : i >= n ? n - 1 : i;
}

static V4 tex2d(IDirect3DDevice9 *dev, int stage, float u, float v)
{
    const Ps3Resource *t = dev->s.tex[stage];
    if (!t || !t->data || !t->width || !t->height) return v4(0, 0, 0, 0);
    DWORD au = dev->s.samp[stage][D3DSAMP_ADDRESSU], av = dev->s.samp[stage][D3DSAMP_ADDRESSV];
    int W = (int)t->width, H = (int)t->height;
    float x = u * W - 0.5f, y = v * H - 0.5f;
    if (dev->s.samp[stage][D3DSAMP_MAGFILTER] != D3DTEXF_LINEAR) {
        int ix = (int)floorf(u * W), iy = (int)floorf(v * H);
        return texel(t, address(ix, W, au), address(iy, H, av));
    }
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    V4 a = texel(t, address(x0, W, au), address(y0, H, av)), b = texel(t, address(x0 + 1, W, au), address(y0, H, av));
    V4 c = texel(t, address(x0, W, au), address(y0 + 1, H, av)), d = texel(t, address(x0 + 1, W, au), address(y0 + 1, H, av));
    V4 top = add(mul(a, 1 - fx), mul(b, fx)), bot = add(mul(c, 1 - fx), mul(d, fx));
    return add(mul(top, 1 - fy), mul(bot, fy));
}

static V4 tex3p(IDirect3DDevice9 *dev, int stage, float u, float v, const float *ts)
{
    float px = u * ts[0] - 0.5f, py = v * ts[1] - 0.5f;
    float fx = fracf(px), fy = fracf(py);
    float bx = (floorf(px) + 0.5f) * ts[2], by = (floorf(py) + 0.5f) * ts[3];
    V4 c00 = tex2d(dev, stage, bx, by), c10 = tex2d(dev, stage, bx + ts[2], by);
    V4 c01 = tex2d(dev, stage, bx, by + ts[3]), c11 = tex2d(dev, stage, bx + ts[2], by + ts[3]);
    if (fx + fy < 1.0f) return add(add(c00, mul(sub(c10, c00), fx)), mul(sub(c01, c00), fy));
    return add(add(c11, mul(sub(c01, c11), 1 - fx)), mul(sub(c10, c11), 1 - fy));
}

// ---------------------------------------------------------------- pixel shader

struct Frag
{
    V4 col, tc, lcol, lw;
    float wx, wy;
    float dzdx, dzdy;   // per ZOUT
};

static V4 cvec(const float *c) { return v4(c[0], c[1], c[2], c[3]); }

static V4 comb_cycle(V4 comb, V4 t0, V4 t1, V4 prim, V4 shade, V4 env, V4 noise, V4 keyc, V4 keys, V4 misc, float k[][4], int base)
{
    float (*w)[4] = &k[base];
#define RGB3(e) e
    float A[3], B[3], C[3], D[3];
    for (int i = 0; i < 3; i++) {
        float cb = (&comb.x)[i], a0 = (&t0.x)[i], a1 = (&t1.x)[i], p = (&prim.x)[i], s = (&shade.x)[i], e = (&env.x)[i];
        A[i] = w[0][0] * cb + w[0][1] * a0 + w[0][2] * a1 + w[0][3] * p + w[1][0] * s + w[1][1] * e + w[1][2] + w[1][3] * (&noise.x)[i];
        B[i] = w[2][0] * cb + w[2][1] * a0 + w[2][2] * a1 + w[2][3] * p + w[3][0] * s + w[3][1] * e + w[3][2] * (&keyc.x)[i] +
               w[3][3] * misc.y;
        C[i] = w[4][0] * cb + w[4][1] * a0 + w[4][2] * a1 + w[4][3] * p + w[5][0] * s + w[5][1] * e + w[5][2] * (&keys.x)[i] +
               w[5][3] * comb.w + w[6][0] * t0.w + w[6][1] * t1.w + w[6][2] * prim.w + w[6][3] * shade.w + w[7][0] * env.w +
               w[7][1] * misc.w + w[7][2] * misc.x + w[7][3] * misc.z;
        D[i] = w[8][0] * cb + w[8][1] * a0 + w[8][2] * a1 + w[8][3] * p + w[9][0] * s + w[9][1] * e + w[9][2];
    }
    float al0[4] = { comb.w, t0.w, t1.w, prim.w }, al1[4] = { shade.w, env.w, 1.0f, 0.0f };
    float ac0[4] = { misc.w, t0.w, t1.w, prim.w }, ac1[4] = { shade.w, env.w, misc.x, 0.0f };
    float Aa = 0, Ba = 0, Ca = 0, Da = 0;
    for (int j = 0; j < 4; j++) {
        Aa += al0[j] * w[10][j] + al1[j] * w[11][j];
        Ba += al0[j] * w[12][j] + al1[j] * w[13][j];
        Ca += ac0[j] * w[14][j] + ac1[j] * w[15][j];
        Da += al0[j] * w[16][j] + al1[j] * w[17][j];
    }
    return v4(sat((A[0] - B[0]) * C[0] + D[0]), sat((A[1] - B[1]) * C[1] + D[1]), sat((A[2] - B[2]) * C[2] + D[2]),
              sat((Aa - Ba) * Ca + Da));
}

// Ritorna 0 se il pixel è scartato
static int run_ps(IDirect3DDevice9 *dev, const Frag *f, V4 *out, float *depth, int *writesDepth)
{
    IDirect3DPixelShader9 *ps = dev->s.ps;
    float (*c)[4] = dev->s.psc;
    *writesDepth = 0;
    int type = ps ? ps->type : PS3PS_COPY;
    switch (type) {
    case PS3PS_FILL: *out = cvec(c[0]); return 1;
    case PS3PS_MIX: *out = mul(add(tex2d(dev, 0, f->tc.x, f->tc.y), tex2d(dev, 1, f->tc.x, f->tc.y)), 0.5f); return 1;
    case PS3PS_FALLBACK: *out = mulv(tex2d(dev, 0, f->tc.x, f->tc.y), f->col); return 1;
    case PS3PS_DISPLAY: {
        // la parte essenziale del passaggio di visualizzazione (senza effetti schermo)
        V4 rcp = cvec(c[0]), prm = cvec(c[1]), prm2 = cvec(c[2]), prm3 = cvec(c[3]);
        float u = f->tc.x, v = f->tc.y;
        float lox = prm3.x + 0.5f * rcp.x, hix = prm.x - 0.5f * rcp.x, loy = prm3.y + 0.5f * rcp.y, hiy = prm.y - 0.5f * rcp.y;
        u = u < lox ? lox : u > hix ? hix : u;
        v = v < loy ? loy : v > hiy ? hiy : v;
        V4 t = tex2d(dev, 0, u, v);
        float r = t.x * c[4][0] + t.y * c[4][1] + t.z * c[4][2];
        float g = t.x * c[5][0] + t.y * c[5][1] + t.z * c[5][2];
        float b = t.x * c[6][0] + t.y * c[6][1] + t.z * c[6][2];
        float p = prm2.y > 0 ? prm2.y : 1.0f;
        *out = v4(powf(sat(r), p), powf(sat(g), p), powf(sat(b), p), 1.0f);
        return 1;
    }
    case PS3PS_COMB: {
        V4 prim = cvec(c[0]), env = cvec(c[1]), fogc = cvec(c[2]), misc = cvec(c[4]), keyc = cvec(c[5]), keys = cvec(c[6]);
        V4 shade = sat4(mul(f->lcol, 1.0f / f->lw.x));
        int point3 = ps->variant & 1, zout = (ps->variant >> 1) & 1, adither = (ps->variant >> 2) & 1;
        V4 t0 = point3 ? tex3p(dev, 0, f->tc.x, f->tc.y, c[8]) : tex2d(dev, 0, f->tc.x, f->tc.y);
        V4 t1 = point3 ? tex3p(dev, 1, f->tc.z, f->tc.w, c[9]) : tex2d(dev, 1, f->tc.z, f->tc.w);
        float nz = fracf(sinf(f->wx * 12.9898f + f->wy * 78.233f) * 43758.5453f);
        V4 noise = v4(nz, nz, nz, nz);
        V4 comb = v4(0, 0, 0, 0);
        comb = comb_cycle(comb, t0, t1, prim, shade, env, noise, keyc, keys, misc, ps->k, 0);
        comb = comb_cycle(comb, t0, t1, prim, shade, env, noise, keyc, keys, misc, ps->k, 18);
        float *k36 = ps->k[36];
        for (int i = 0; i < 3; i++) {
            float *cc = &comb.x + i;
            float fg = (&fogc.x)[i];
            *cc = *cc + (fg - *cc) * (shade.w * k36[0]);
            *cc = *cc + (fg - *cc) * k36[1];
        }
        comb.w = comb.w + (shade.w - comb.w) * k36[2];
        if (adither) {
            float th = fracf(sinf((f->wx + c[10][0]) * 12.9898f + (f->wy + c[10][1]) * 78.233f) * 43758.5453f);
            if (comb.w - th - 0.002f < 0) return 0;
        }
        if (zout) {
            float z = f->lw.y / f->lw.x;
            float dd = fabsf(f->dzdx) > fabsf(f->dzdy) ? fabsf(f->dzdx) : fabsf(f->dzdy);
            *depth = sat(z + c[7][0] + c[7][1] * dd);
            *writesDepth = 1;
        }
        *out = comb;
        return 1;
    }
    default:   // COPY, SMOOTH
        *out = tex2d(dev, 0, f->tc.x, f->tc.y);
        return 1;
    }
}

// ---------------------------------------------------------------- raster

struct SVtx
{
    float x, y, z, w;   // finestra (x, y in pixel; z 0..1), w di clip
    V4 col, tc, lcol, lw;
};

static int test(DWORD func, float a, float b)
{
    switch (func) {
    case D3DCMP_NEVER: return 0;
    case D3DCMP_LESS: return a < b;
    case D3DCMP_EQUAL: return a == b;
    case D3DCMP_LESSEQUAL: return a <= b;
    case D3DCMP_GREATER: return a > b;
    case D3DCMP_NOTEQUAL: return a != b;
    case D3DCMP_GREATEREQUAL: return a >= b;
    default: return 1;
    }
}

static V4 factor(DWORD f, V4 src, V4 dst, V4 bf)
{
    switch (f) {
    case D3DBLEND_ZERO: return v4(0, 0, 0, 0);
    case D3DBLEND_ONE: return v4(1, 1, 1, 1);
    case D3DBLEND_SRCCOLOR: return src;
    case D3DBLEND_INVSRCCOLOR: return sub(v4(1, 1, 1, 1), src);
    case D3DBLEND_SRCALPHA: return v4(src.w, src.w, src.w, src.w);
    case D3DBLEND_INVSRCALPHA: return v4(1 - src.w, 1 - src.w, 1 - src.w, 1 - src.w);
    case D3DBLEND_DESTALPHA: return v4(dst.w, dst.w, dst.w, dst.w);
    case D3DBLEND_INVDESTALPHA: return v4(1 - dst.w, 1 - dst.w, 1 - dst.w, 1 - dst.w);
    case D3DBLEND_DESTCOLOR: return dst;
    case D3DBLEND_INVDESTCOLOR: return sub(v4(1, 1, 1, 1), dst);
    case D3DBLEND_BLENDFACTOR: return bf;
    case D3DBLEND_INVBLENDFACTOR: return sub(v4(1, 1, 1, 1), bf);
    default: return v4(1, 1, 1, 1);
    }
}

static V4 unpack(u32 c) { return v4(((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f, (c >> 24) / 255.0f); }
static u32 pack(V4 c)
{
    c = sat4(c);
    return ((u32)(c.w * 255.0f + 0.5f) << 24) | ((u32)(c.x * 255.0f + 0.5f) << 16) | ((u32)(c.y * 255.0f + 0.5f) << 8) |
           (u32)(c.z * 255.0f + 0.5f);
}

static inline float edge(float ax, float ay, float bx, float by, float px, float py)
{
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

static void raster(IDirect3DDevice9 *dev, const SVtx *a, const SVtx *b, const SVtx *c)
{
    Ps3Resource *rt = dev->s.rt, *ds = dev->s.ds;
    DWORD *rs = dev->s.rs;
    float area = edge(a->x, a->y, b->x, b->y, c->x, c->y);
    if (fabsf(area) < 1e-8f) return;
    int W = (int)rt->width, H = (int)rt->height;
    int x0 = 0, y0 = 0, x1 = W, y1 = H;
    // viewport
    int vx0 = (int)dev->s.vp.X, vy0 = (int)dev->s.vp.Y, vx1 = vx0 + (int)dev->s.vp.Width, vy1 = vy0 + (int)dev->s.vp.Height;
    if (vx0 > x0) x0 = vx0;
    if (vy0 > y0) y0 = vy0;
    if (vx1 < x1) x1 = vx1;
    if (vy1 < y1) y1 = vy1;
    if (rs[D3DRS_SCISSORTESTENABLE]) {
        if (dev->s.scissor.left > x0) x0 = dev->s.scissor.left;
        if (dev->s.scissor.top > y0) y0 = dev->s.scissor.top;
        if (dev->s.scissor.right < x1) x1 = dev->s.scissor.right;
        if (dev->s.scissor.bottom < y1) y1 = dev->s.scissor.bottom;
    }
    float minx = fminf(a->x, fminf(b->x, c->x)), maxx = fmaxf(a->x, fmaxf(b->x, c->x));
    float miny = fminf(a->y, fminf(b->y, c->y)), maxy = fmaxf(a->y, fmaxf(b->y, c->y));
    int bx0 = (int)floorf(minx), bx1 = (int)ceilf(maxx), by0 = (int)floorf(miny), by1 = (int)ceilf(maxy);
    if (bx0 > x0) x0 = bx0;
    if (by0 > y0) y0 = by0;
    if (bx1 < x1) x1 = bx1;
    if (by1 < y1) y1 = by1;
    if (x0 >= x1 || y0 >= y1) return;
    float inv = 1.0f / area;
    float iwa = 1.0f / a->w, iwb = 1.0f / b->w, iwc = 1.0f / c->w;
    int zEnable = rs[D3DRS_ZENABLE] && ds && ds->data;
    int zWrite = zEnable && rs[D3DRS_ZWRITEENABLE];
    float bias = 0;
    if (zEnable) {
        DWORD db = rs[D3DRS_DEPTHBIAS];
        memcpy(&bias, &db, 4);
    }
    V4 bf = unpack(rs[D3DRS_BLENDFACTOR]);
    DWORD mask = rs[D3DRS_COLORWRITEENABLE];
    // gradiente di z = lw.y / lw.x per ZOUT (lungo x e y)
    for (int y = y0; y < y1; y++) {
        float py = y + 0.5f;
        for (int x = x0; x < x1; x++) {
            float px = x + 0.5f;
            float w0 = edge(b->x, b->y, c->x, c->y, px, py) * inv;
            float w1 = edge(c->x, c->y, a->x, a->y, px, py) * inv;
            float w2 = 1.0f - w0 - w1;
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;
            // prospettiva
            float p0 = w0 * iwa, p1 = w1 * iwb, p2 = w2 * iwc, ps = 1.0f / (p0 + p1 + p2);
            p0 *= ps; p1 *= ps; p2 *= ps;
            Frag f;
            f.col = add(add(mul(a->col, p0), mul(b->col, p1)), mul(c->col, p2));
            f.tc = add(add(mul(a->tc, p0), mul(b->tc, p1)), mul(c->tc, p2));
            f.lcol = add(add(mul(a->lcol, p0), mul(b->lcol, p1)), mul(c->lcol, p2));
            f.lw = add(add(mul(a->lw, p0), mul(b->lw, p1)), mul(c->lw, p2));
            f.wx = px;
            f.wy = py;
            f.dzdx = f.dzdy = 0;
            if (dev->s.ps && dev->s.ps->type == PS3PS_COMB && (dev->s.ps->variant & 2)) {
                // derivate di z vicino al pixel (come ddx/ddy)
                for (int k = 0; k < 2; k++) {
                    float qx = px + (k == 0), qy = py + (k == 1);
                    float q0 = edge(b->x, b->y, c->x, c->y, qx, qy) * inv, q1 = edge(c->x, c->y, a->x, a->y, qx, qy) * inv;
                    float q2 = 1.0f - q0 - q1;
                    float r0 = q0 * iwa, r1 = q1 * iwb, r2 = q2 * iwc, rs_ = 1.0f / (r0 + r1 + r2);
                    r0 *= rs_; r1 *= rs_; r2 *= rs_;
                    float lx = a->lw.x * r0 + b->lw.x * r1 + c->lw.x * r2, ly = a->lw.y * r0 + b->lw.y * r1 + c->lw.y * r2;
                    float dz = ly / lx - f.lw.y / f.lw.x;
                    if (k == 0) f.dzdx = dz; else f.dzdy = dz;
                }
            }
            V4 col;
            float zps = 0;
            int wd;
            if (!run_ps(dev, &f, &col, &zps, &wd)) continue;
            if (rs[D3DRS_ALPHATESTENABLE]) {
                float ref = (rs[D3DRS_ALPHAREF] & 255) / 255.0f;
                float av = floorf(sat(col.w) * 255.0f + 0.5f) / 255.0f;
                if (!test(rs[D3DRS_ALPHAFUNC], av, ref)) continue;
            }
            u32 *zp = NULL;
            u32 znew = 0;
            if (zEnable) {
                float z = wd ? zps : (a->z * w0 + b->z * w1 + c->z * w2) + bias;
                zp = (u32 *)(ds->data + y * ds->pitch) + x;
                znew = (u32)(sat(z) * 16777215.0f + 0.5f);
                if (!test(rs[D3DRS_ZFUNC], (float)znew, (float)(*zp >> 8))) continue;
            }
            u32 *cp = (u32 *)(rt->data + y * rt->pitch) + x;
            V4 dst = unpack(*cp), outc = col;
            if (rs[D3DRS_ALPHABLENDENABLE]) {
                V4 sf = factor(rs[D3DRS_SRCBLEND], col, dst, bf), df = factor(rs[D3DRS_DESTBLEND], col, dst, bf);
                outc = add(mulv(col, sf), mulv(dst, df));
            }
            u32 pk = pack(outc), old = *cp, m = 0;
            if (mask & D3DCOLORWRITEENABLE_RED) m |= 0x00FF0000u;
            if (mask & D3DCOLORWRITEENABLE_GREEN) m |= 0x0000FF00u;
            if (mask & D3DCOLORWRITEENABLE_BLUE) m |= 0x000000FFu;
            if (mask & D3DCOLORWRITEENABLE_ALPHA) m |= 0xFF000000u;
            *cp = (pk & m) | (old & ~m);
            if (zWrite) *zp = (znew << 8) | (*zp & 0xFF);
            s_pixels++;
        }
    }
}

void be_draw(IDirect3DDevice9 *dev, D3DPRIMITIVETYPE type, UINT n, const void *data, UINT stride)
{
    if (!dev->s.rt || !dev->s.rt->data) return;
    // formato del vertice dalla dichiarazione (posizione, colore, coordinate)
    int offPos = 0, offCol = 16, offTc = 32;
    if (dev->s.decl)
        for (int i = 0; i < dev->s.decl->count; i++) {
            const D3DVERTEXELEMENT9 &e = dev->s.decl->el[i];
            if (e.Usage == D3DDECLUSAGE_POSITION) offPos = e.Offset;
            else if (e.Usage == D3DDECLUSAGE_COLOR) offCol = e.Offset;
            else if (e.Usage == D3DDECLUSAGE_TEXCOORD) offTc = e.Offset;
        }
    SVtx *v = (SVtx *)malloc(sizeof(SVtx) * n);
    const float *c0 = dev->s.vsc[0];
    const D3DVIEWPORT9 &vp = dev->s.vp;
    for (UINT i = 0; i < n; i++) {
        const u8 *p = (const u8 *)data + i * stride;
        const float *pos = (const float *)(p + offPos), *col = (const float *)(p + offCol), *tc = (const float *)(p + offTc);
        float w = pos[3];
        // vertex shader (vs_main.vcg)
        float cx = (pos[0] * c0[0] - 1.0f) * w, cy = (pos[1] * c0[1] + 1.0f) * w, cz = sat(pos[2]) * w;
        V4 cc = sat4(v4(col[0], col[1], col[2], col[3]));
        v[i].w = w;
        v[i].col = cc;
        v[i].tc = v4(tc[0], tc[1], tc[2], tc[3]);
        v[i].lcol = mul(cc, w);
        v[i].lw = v4(w, pos[2] * w, cz, 0);
        float iw = w != 0 ? 1.0f / w : 0;
        v[i].x = vp.X + (cx * iw + 1.0f) * 0.5f * vp.Width;
        v[i].y = vp.Y + (1.0f - cy * iw) * 0.5f * vp.Height;
        v[i].z = vp.MinZ + cz * iw * (vp.MaxZ - vp.MinZ);
    }
    s_draws++;
    if (type == D3DPT_TRIANGLELIST) {
        for (UINT i = 0; i + 2 < n; i += 3)
            if (v[i].w > 0 && v[i + 1].w > 0 && v[i + 2].w > 0) raster(dev, &v[i], &v[i + 1], &v[i + 2]);
    } else if (type == D3DPT_TRIANGLESTRIP) {
        for (UINT i = 0; i + 2 < n; i++)
            if (v[i].w > 0 && v[i + 1].w > 0 && v[i + 2].w > 0) raster(dev, &v[i], &v[i + 1], &v[i + 2]);
    } else if (type == D3DPT_TRIANGLEFAN) {
        for (UINT i = 1; i + 1 < n; i++) raster(dev, &v[0], &v[i], &v[i + 1]);
    } else if (type == D3DPT_QUADLIST) {
        for (UINT i = 0; i + 3 < n; i += 4) {
            raster(dev, &v[i], &v[i + 1], &v[i + 2]);
            raster(dev, &v[i], &v[i + 2], &v[i + 3]);
        }
    }
    free(v);
}
#endif
