// LAIKA 64 PS3 - Direct3D 9 (variante Xbox 360) sopra l'RSX del PS3.
//
// Il renderer GPU e l'interfaccia di LAIKA 64 per Xbox 360 sono scritti per Direct3D 9 dell'XDK.
// Questo strato offre le stesse classi e funzioni (solo la parte che il codice usa) e le traduce
// in comandi RSX (PSL1GHT), così quel codice compila sul PS3 quasi invariato.
// Differenze di fondo:
// - niente EDRAM: le superfici di rendering sono normali buffer nella memoria video; Resolve()
//   è una copia della GPU (motore di trasferimento) verso la texture di destinazione;
// - niente compilatore di shader a runtime: gli shader sono programmi Cg precompilati
//   (platform/ps3/shaders), scelti per tipo; il combiner usa uno shader unico a pesi;
// - le costanti dei fragment program sul RSX stanno dentro il programma: ogni combinazione
//   di programma e costanti diventa una copia del programma (in cache).
// Su PC (build di prova) lo stesso strato disegna via software (d3d9soft.cpp).
#ifndef LAIKA_D3D9PS3_H
#define LAIKA_D3D9PS3_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "xdk_ps3.h"

// ---------------------------------------------------------------- tipi di base

typedef long HRESULT;
typedef uint32_t D3DCOLOR;
#define S_OK ((HRESULT)0)
#define E_FAIL ((HRESULT)0x80004005L)
#define E_OUTOFMEMORY ((HRESULT)0x8007000EL)
#define D3DERR_INVALIDCALL ((HRESULT)0x8876086CL)
#define SUCCEEDED(hr) (((HRESULT)(hr)) >= 0)
#define FAILED(hr) (((HRESULT)(hr)) < 0)
#define D3DCOLOR_ARGB(a, r, g, b) ((D3DCOLOR)((((a) & 0xff) << 24) | (((r) & 0xff) << 16) | (((g) & 0xff) << 8) | ((b) & 0xff)))
#define D3DCOLOR_XRGB(r, g, b) D3DCOLOR_ARGB(0xff, r, g, b)
#define D3DCOLOR_RGBA(r, g, b, a) D3DCOLOR_ARGB(a, r, g, b)

struct RECT { LONG left, top, right, bottom; };
struct POINT { LONG x, y; };
struct D3DRECT { LONG x1, y1, x2, y2; };
struct D3DPOINT { LONG x, y; };
struct D3DVECTOR4 { float x, y, z, w; };

enum D3DFORMAT
{
    D3DFMT_UNKNOWN = 0,
    D3DFMT_A8R8G8B8 = 1,
    D3DFMT_LIN_A8R8G8B8 = 2,
    D3DFMT_X8R8G8B8 = 3,
    D3DFMT_LIN_X8R8G8B8 = 4,
    D3DFMT_D24S8 = 5,
    D3DFMT_LIN_DXT1 = 6,
    D3DFMT_LIN_DXT3 = 7,
    D3DFMT_LIN_DXT5 = 8,
    D3DFMT_DXT1 = 9,
    D3DFMT_DXT3 = 10,
    D3DFMT_DXT5 = 11,
    D3DFMT_A8 = 12,
    D3DFMT_LIN_A8 = 13,
    D3DFMT_L8 = 14,
    D3DFMT_LIN_L8 = 15,
    D3DFMT_R5G6B5 = 16,
    D3DFMT_LIN_R5G6B5 = 17,
    D3DFMT_A4R4G4B4 = 18,
    D3DFMT_LIN_A4R4G4B4 = 19,
    D3DFMT_A1R5G5B5 = 20,
    D3DFMT_LIN_A1R5G5B5 = 21,
};

enum D3DPOOL { D3DPOOL_DEFAULT = 0, D3DPOOL_MANAGED = 1, D3DPOOL_SYSTEMMEM = 2 };
enum D3DMULTISAMPLE_TYPE { D3DMULTISAMPLE_NONE = 0, D3DMULTISAMPLE_2_SAMPLES = 2, D3DMULTISAMPLE_4_SAMPLES = 4 };
enum D3DBACKBUFFER_TYPE { D3DBACKBUFFER_TYPE_MONO = 0 };
enum D3DPRIMITIVETYPE { D3DPT_POINTLIST = 1, D3DPT_LINELIST = 2, D3DPT_LINESTRIP = 3, D3DPT_TRIANGLELIST = 4, D3DPT_TRIANGLESTRIP = 5,
                        D3DPT_TRIANGLEFAN = 6, D3DPT_RECTLIST = 8, D3DPT_QUADLIST = 13 };

#define D3DUSAGE_RENDERTARGET 0x00000001L
#define D3DUSAGE_DEPTHSTENCIL 0x00000002L
#define D3DUSAGE_DYNAMIC 0x00000200L
#define D3DUSAGE_CPU_CACHED_MEMORY 0x00100000L
#define D3DLOCK_READONLY 0x00000010L
#define D3DLOCK_NOOVERWRITE 0x00001000L
#define D3DLOCK_DISCARD 0x00002000L
#define D3DLOCK_NOSYSLOCK 0x00000800L
#define D3DCLEAR_TARGET 0x00000001L
#define D3DCLEAR_ZBUFFER 0x00000002L
#define D3DCLEAR_STENCIL 0x00000004L
#define D3DRESOLVE_RENDERTARGET0 0x00000000L
#define D3DRESOLVE_DEPTHSTENCIL 0x00000004L
#define D3DRESOLVE_ALLFRAGMENTS 0x00000000L
#define D3DRESOLVE_CLEARRENDERTARGET 0x00000040L
#define D3DRESOLVE_CLEARDEPTHSTENCIL 0x00000080L

enum D3DRENDERSTATETYPE
{
    D3DRS_ZENABLE = 7,
    D3DRS_FILLMODE = 8,
    D3DRS_ZWRITEENABLE = 14,
    D3DRS_ALPHATESTENABLE = 15,
    D3DRS_SRCBLEND = 19,
    D3DRS_DESTBLEND = 20,
    D3DRS_CULLMODE = 22,
    D3DRS_ZFUNC = 23,
    D3DRS_ALPHAREF = 24,
    D3DRS_ALPHAFUNC = 25,
    D3DRS_DITHERENABLE = 26,
    D3DRS_ALPHABLENDENABLE = 27,
    D3DRS_STENCILENABLE = 52,
    D3DRS_COLORWRITEENABLE = 168,
    D3DRS_BLENDOP = 171,
    D3DRS_SCISSORTESTENABLE = 174,
    D3DRS_SLOPESCALEDEPTHBIAS = 175,
    D3DRS_SEPARATEALPHABLENDENABLE = 206,
    D3DRS_SRCBLENDALPHA = 207,
    D3DRS_DESTBLENDALPHA = 208,
    D3DRS_BLENDOPALPHA = 209,
    D3DRS_BLENDFACTOR = 193,
    D3DRS_DEPTHBIAS = 195,
    D3DRS_VIEWPORTENABLE = 300,
    D3DRS_HALFPIXELOFFSET = 301,
    D3DRS_PRESENTINTERVAL = 302,
    D3DRS_PRESENTIMMEDIATETHRESHOLD = 303,
    D3DRS_MAX = 304
};

enum D3DSAMPLERSTATETYPE
{
    D3DSAMP_ADDRESSU = 1,
    D3DSAMP_ADDRESSV = 2,
    D3DSAMP_ADDRESSW = 3,
    D3DSAMP_BORDERCOLOR = 4,
    D3DSAMP_MAGFILTER = 5,
    D3DSAMP_MINFILTER = 6,
    D3DSAMP_MIPFILTER = 7,
    D3DSAMP_MAX = 8
};

enum { D3DTADDRESS_WRAP = 1, D3DTADDRESS_MIRROR = 2, D3DTADDRESS_CLAMP = 3, D3DTADDRESS_BORDER = 4 };
enum { D3DTEXF_NONE = 0, D3DTEXF_POINT = 1, D3DTEXF_LINEAR = 2, D3DTEXF_ANISOTROPIC = 3 };
enum { D3DBLEND_ZERO = 1, D3DBLEND_ONE = 2, D3DBLEND_SRCCOLOR = 3, D3DBLEND_INVSRCCOLOR = 4, D3DBLEND_SRCALPHA = 5,
       D3DBLEND_INVSRCALPHA = 6, D3DBLEND_DESTALPHA = 7, D3DBLEND_INVDESTALPHA = 8, D3DBLEND_DESTCOLOR = 9,
       D3DBLEND_INVDESTCOLOR = 10, D3DBLEND_SRCALPHASAT = 11, D3DBLEND_BLENDFACTOR = 14, D3DBLEND_INVBLENDFACTOR = 15 };
enum { D3DBLENDOP_ADD = 1, D3DBLENDOP_SUBTRACT = 2, D3DBLENDOP_REVSUBTRACT = 3, D3DBLENDOP_MIN = 4, D3DBLENDOP_MAX = 5 };
enum { D3DCMP_NEVER = 1, D3DCMP_LESS = 2, D3DCMP_EQUAL = 3, D3DCMP_LESSEQUAL = 4, D3DCMP_GREATER = 5,
       D3DCMP_NOTEQUAL = 6, D3DCMP_GREATEREQUAL = 7, D3DCMP_ALWAYS = 8 };
enum { D3DCULL_NONE = 1, D3DCULL_CW = 2, D3DCULL_CCW = 3 };
#define D3DPRESENT_INTERVAL_DEFAULT 0x00000000L
#define D3DPRESENT_INTERVAL_ONE 0x00000001L
#define D3DPRESENT_INTERVAL_TWO 0x00000002L
#define D3DPRESENT_INTERVAL_IMMEDIATE 0x80000000L
#define D3DCOLORWRITEENABLE_RED 1
#define D3DCOLORWRITEENABLE_GREEN 2
#define D3DCOLORWRITEENABLE_BLUE 4
#define D3DCOLORWRITEENABLE_ALPHA 8
#define D3DCOLORWRITEENABLE_ALL 15

enum D3DDECLTYPE { D3DDECLTYPE_FLOAT1 = 0, D3DDECLTYPE_FLOAT2 = 1, D3DDECLTYPE_FLOAT3 = 2, D3DDECLTYPE_FLOAT4 = 3,
                   D3DDECLTYPE_D3DCOLOR = 4, D3DDECLTYPE_UNUSED = 17 };
#define D3DDECLTYPE_FLOAT D3DDECLTYPE_FLOAT4
enum { D3DDECLMETHOD_DEFAULT = 0 };
enum D3DDECLUSAGE { D3DDECLUSAGE_POSITION = 0, D3DDECLUSAGE_NORMAL = 3, D3DDECLUSAGE_TEXCOORD = 5, D3DDECLUSAGE_COLOR = 10 };

struct D3DVERTEXELEMENT9 { WORD Stream; WORD Offset; DWORD Type; BYTE Method; BYTE Usage; BYTE UsageIndex; };
#define D3DDECL_END() { 0xFF, 0, D3DDECLTYPE_UNUSED, 0, 0, 0 }

struct D3DLOCKED_RECT { INT Pitch; void *pBits; };
struct D3DSURFACE_DESC { D3DFORMAT Format; DWORD Type; DWORD Usage; D3DPOOL Pool; D3DMULTISAMPLE_TYPE MultiSampleType; DWORD MultiSampleQuality; UINT Width; UINT Height; };
struct D3DVIEWPORT9 { DWORD X, Y, Width, Height; float MinZ, MaxZ; };
struct D3DSURFACE_PARAMETERS { DWORD Base; DWORD HierarchicalZBase; INT ColorExpBias; };
struct D3DRESOLVE_PARAMETERS { DWORD dummy; };

// ---------------------------------------------------------------- risorse

enum { PS3RES_TEXTURE = 1, PS3RES_SURFACE = 2 };
enum { PS3MEM_NONE = 0, PS3MEM_VRAM = 1, PS3MEM_MAIN = 2, PS3MEM_EXTERNAL = 3 };

// Una risorsa: pixel in memoria lineare (RSX: memoria video o principale mappata).
struct Ps3Resource
{
    int kind;              // PS3RES_*
    int refs;
    D3DFORMAT format;
    UINT width, height;
    UINT pitch;            // byte per riga
    UINT bytes;
    DWORD usage;
    u8 *data;              // indirizzo per la CPU
    u32 offset;            // offset per la GPU
    int mem;               // PS3MEM_* (chi possiede la memoria)
    int inMain;            // 1: memoria principale (GCM_LOCATION_CELL), 0: memoria video
    u32 lastFence;         // ultima fence di un comando che la usa
    void *staging;         // copia leggibile dalla CPU (LockRect READONLY di memoria video)
    Ps3Resource();
    virtual ~Ps3Resource();
    ULONG AddRef() { return (ULONG)++refs; }
    ULONG Release();
};

struct IDirect3DBaseTexture9 : public Ps3Resource
{
};

struct IDirect3DTexture9 : public IDirect3DBaseTexture9
{
    IDirect3DTexture9() { kind = PS3RES_TEXTURE; }
    HRESULT LockRect(UINT level, D3DLOCKED_RECT *lr, const RECT *rect, DWORD flags);
    HRESULT UnlockRect(UINT level);
    void BlockUntilNotBusy();
    HRESULT GetLevelDesc(UINT level, D3DSURFACE_DESC *d);
};
typedef IDirect3DTexture9 D3DTexture;

struct IDirect3DSurface9 : public Ps3Resource
{
    int isBackBuffer;
    int isDepth;
    IDirect3DSurface9() { kind = PS3RES_SURFACE; isBackBuffer = 0; isDepth = 0; }
    HRESULT GetDesc(D3DSURFACE_DESC *d);
    HRESULT LockRect(D3DLOCKED_RECT *lr, const RECT *rect, DWORD flags);
    HRESULT UnlockRect();
};
typedef IDirect3DSurface9 D3DSurface;

// Shader: tipi riconosciuti dallo strato (vedi d3dps3_shader_* e compile_ps nel renderer).
enum
{
    PS3PS_COPY = 1, PS3PS_MIX, PS3PS_FILL, PS3PS_FALLBACK, PS3PS_SMOOTH, PS3PS_DISPLAY, PS3PS_COMB, PS3PS_COUNT
};
#define PS3_COMB_WEIGHTS 37   // k0..k36 dello shader del combiner

struct IDirect3DPixelShader9
{
    int refs;
    int type;                   // PS3PS_*
    int variant;                // DISPLAY: s|f|x; COMB: point3 | depth << 1 | adither << 2
    float k[PS3_COMB_WEIGHTS][4];
    u32 id;                     // numero unico (chiave della cache dei programmi)
    void *program;              // stato del backend (programma Cg caricato)
    IDirect3DPixelShader9();
    ULONG AddRef() { return (ULONG)++refs; }
    ULONG Release();
};

struct IDirect3DVertexShader9
{
    int refs;
    void *program;
    IDirect3DVertexShader9() : refs(1), program(0) {}
    ULONG AddRef() { return (ULONG)++refs; }
    ULONG Release();
};

struct IDirect3DVertexDeclaration9
{
    int refs;
    D3DVERTEXELEMENT9 el[16];
    int count;
    IDirect3DVertexDeclaration9() : refs(1), count(0) {}
    ULONG AddRef() { return (ULONG)++refs; }
    ULONG Release();
};

// ---------------------------------------------------------------- dispositivo

#define PS3_MAX_SAMPLERS 4
#define PS3_PS_CONSTS 16
#define PS3_VS_CONSTS 8

struct Ps3DeviceState
{
    DWORD rs[D3DRS_MAX];
    DWORD samp[PS3_MAX_SAMPLERS][D3DSAMP_MAX];
    IDirect3DBaseTexture9 *tex[PS3_MAX_SAMPLERS];
    IDirect3DSurface9 *rt, *ds;
    IDirect3DPixelShader9 *ps;
    IDirect3DVertexShader9 *vs;
    IDirect3DVertexDeclaration9 *decl;
    float psc[PS3_PS_CONSTS][4];
    float vsc[PS3_VS_CONSTS][4];
    D3DVIEWPORT9 vp;
    RECT scissor;
};

struct IDirect3DDevice9
{
    Ps3DeviceState s;
    IDirect3DSurface9 *backBuffer;
    void *impl;   // stato del backend

    IDirect3DDevice9();
    ~IDirect3DDevice9();

    HRESULT CreateTexture(UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture9 **out, HANDLE *shared);
    HRESULT CreateRenderTarget(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL lockable, IDirect3DSurface9 **out,
                               const D3DSURFACE_PARAMETERS *p);
    HRESULT CreateDepthStencilSurface(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL discard,
                                      IDirect3DSurface9 **out, const D3DSURFACE_PARAMETERS *p);
    HRESULT CreateVertexDeclaration(const D3DVERTEXELEMENT9 *el, IDirect3DVertexDeclaration9 **out);
    HRESULT CreatePixelShader(const DWORD *code, IDirect3DPixelShader9 **out);
    HRESULT CreateVertexShader(const DWORD *code, IDirect3DVertexShader9 **out);
    HRESULT GetBackBuffer(UINT swap, UINT idx, D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **out);
    HRESULT GetRenderTarget(DWORD idx, IDirect3DSurface9 **out);
    HRESULT GetDepthStencilSurface(IDirect3DSurface9 **out);

    HRESULT SetRenderTarget(DWORD idx, IDirect3DSurface9 *s);
    HRESULT SetDepthStencilSurface(IDirect3DSurface9 *s);
    HRESULT SetRenderState(D3DRENDERSTATETYPE st, DWORD v);
    HRESULT GetRenderState(D3DRENDERSTATETYPE st, DWORD *v);
    HRESULT SetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE st, DWORD v);
    HRESULT SetTexture(DWORD stage, IDirect3DBaseTexture9 *t);
    HRESULT SetPixelShader(IDirect3DPixelShader9 *ps);
    HRESULT SetVertexShader(IDirect3DVertexShader9 *vs);
    HRESULT SetVertexDeclaration(IDirect3DVertexDeclaration9 *d);
    HRESULT SetPixelShaderConstantF(UINT start, const float *data, UINT count);
    HRESULT SetVertexShaderConstantF(UINT start, const float *data, UINT count);
    HRESULT SetViewport(const D3DVIEWPORT9 *vp);
    HRESULT GetViewport(D3DVIEWPORT9 *vp);
    HRESULT SetScissorRect(const RECT *r);

    HRESULT Clear(DWORD count, const D3DRECT *rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil);
    HRESULT DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT primCount, const void *data, UINT stride);
    HRESULT Resolve(DWORD flags, const D3DRECT *src, IDirect3DBaseTexture9 *dst, const D3DPOINT *dstPoint, UINT level, UINT slice,
                    const D3DVECTOR4 *clearColor, float clearZ, DWORD clearStencil, const D3DRESOLVE_PARAMETERS *params);
    HRESULT Present(const RECT *a, const RECT *b, void *wnd, void *region);
    DWORD InsertFence();
    void BlockOnFence(DWORD fence);
    BOOL IsFencePending(DWORD fence);
    void BlockUntilIdle();
    void InvalidateGpuCache(void *addr, DWORD size, DWORD flags);
    void SynchronizeToPresentationInterval() {}
};

// ---------------------------------------------------------------- funzioni XG (xgraphics.h)

#define XGHEADER_CONTIGUOUS_MIP_OFFSET 0xFFFFFFFF
UINT XGSetTextureHeader(UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, UINT baseOffset, UINT mipOffset,
                        UINT pitch, IDirect3DTexture9 *tex, UINT *baseSize, UINT *mipSize);
void XGOffsetResourceAddress(IDirect3DTexture9 *tex, void *addr);
void XGUntileSurface(void *dst, UINT dstPitch, const POINT *dstPoint, const void *src, UINT srcW, UINT srcH, const RECT *srcRect,
                     UINT texelPitch);

// ---------------------------------------------------------------- funzioni del port

// Crea il dispositivo sopra la piattaforma (dopo plat_init). NULL se l'RSX non è pronto.
IDirect3DDevice9 *d3dps3_create_device(void);
void d3dps3_destroy_device(IDirect3DDevice9 *dev);
// Shader per tipo (sostituisce la compilazione HLSL della 360)
IDirect3DPixelShader9 *d3dps3_pixel_shader(IDirect3DDevice9 *dev, int type, int variant);
IDirect3DVertexShader9 *d3dps3_vertex_shader(IDirect3DDevice9 *dev);
// Memoria leggibile dalla GPU per le texture create dal codice (arena): XPhysicalAlloc la usa.
void *d3dps3_gpu_alloc(u32 bytes, u32 align);
void d3dps3_gpu_free(void *p);
// Byte per riga di una texture lineare di larghezza w (stessa regola di CreateTexture)
UINT d3dps3_pitch(D3DFORMAT fmt, UINT w);
// Statistiche per il registro
void d3dps3_stats(char *out, size_t n);
// Il back buffer è cambiato fuori dallo strato (l'interfaccia ha mostrato dei fotogrammi)
void d3dps3_refresh_backbuffer(IDirect3DDevice9 *dev);

#endif
