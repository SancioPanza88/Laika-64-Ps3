// LAIKA 64 PS3 - interfaccia interna fra la parte comune dello strato Direct3D (d3d9common.cpp)
// e i due motori: RSX (d3d9rsx.cpp, PS3) e software (d3d9soft.cpp, prove su PC).
#ifndef LAIKA_D3D9IMPL_H
#define LAIKA_D3D9IMPL_H

#include "d3d9ps3.h"

// Bit di "stato cambiato" (il motore rimanda i comandi all'ultimo momento)
enum
{
    DIRTY_TARGET = 1 << 0,
    DIRTY_VIEWPORT = 1 << 1,
    DIRTY_SCISSOR = 1 << 2,
    DIRTY_BLEND = 1 << 3,
    DIRTY_DEPTH = 1 << 4,
    DIRTY_ALPHATEST = 1 << 5,
    DIRTY_RASTER = 1 << 6,
    DIRTY_TEXTURES = 1 << 7,
    DIRTY_VS = 1 << 8,
    DIRTY_PS = 1 << 9,
    DIRTY_VSCONST = 1 << 10,
    DIRTY_PSCONST = 1 << 11,
    DIRTY_ALL = 0xFFFF
};

struct Ps3DeviceImpl;

// Motore
int be_init(IDirect3DDevice9 *dev);
void be_shutdown(IDirect3DDevice9 *dev);
// Memoria di una risorsa: r->bytes già calcolato; preferMain = 1 per le risorse lette dalla CPU
int be_alloc(Ps3Resource *r, int preferMain);
void be_free(Ps3Resource *r);
void be_dirty(IDirect3DDevice9 *dev, u32 bits);
void be_draw(IDirect3DDevice9 *dev, D3DPRIMITIVETYPE type, UINT vertices, const void *data, UINT stride);
void be_clear(IDirect3DDevice9 *dev, int x, int y, int w, int h, DWORD flags, D3DCOLOR color, float z, DWORD stencil);
void be_copy(IDirect3DDevice9 *dev, Ps3Resource *src, int sx, int sy, Ps3Resource *dst, int dx, int dy, int w, int h);
DWORD be_fence(IDirect3DDevice9 *dev);
void be_wait(IDirect3DDevice9 *dev, DWORD fence);
int be_fence_done(IDirect3DDevice9 *dev, DWORD fence);
void be_idle(IDirect3DDevice9 *dev);
void be_present(IDirect3DDevice9 *dev);
// Puntatore leggibile dalla CPU (una copia se la risorsa è nella memoria video)
u8 *be_cpu_read(IDirect3DDevice9 *dev, Ps3Resource *r);
// La CPU ha scritto in una texture
void be_written(IDirect3DDevice9 *dev, Ps3Resource *r);
// Il back buffer attuale (cambia a ogni Present)
void be_backbuffer(IDirect3DDevice9 *dev, IDirect3DSurface9 *bb);
int be_shader_load(IDirect3DDevice9 *dev, IDirect3DPixelShader9 *ps);
void be_shader_free(IDirect3DPixelShader9 *ps);
int be_vshader_load(IDirect3DDevice9 *dev, IDirect3DVertexShader9 *vs);
void be_stats(char *out, size_t n);

IDirect3DDevice9 *d3dps3_current_device(void);

#endif
