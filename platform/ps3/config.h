/* Impostazioni di LAIKA 64 PS3 (file di testo chiave=valore in userdata/settings.ini). */
#ifndef LAIKA_CONFIG_H
#define LAIKA_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

enum { CPU_AUTO = 0, CPU_INTERP = 1 };
enum { ASPECT_43 = 0, ASPECT_FULL = 1, ASPECT_INTEGER = 2, ASPECT_WIDE = 3 };
enum { PADMAP_STANDARD = 0, PADMAP_CBUTTONS = 1 };

typedef struct {
    int lang;          /* 0 italiano, 1 inglese */
    int cpu;           /* CPU_AUTO: ricompilatore se il sistema lo permette */
    int cpi;           /* cicli per istruzione: 2 preciso, 3-4 più veloce */
    int frameskip;     /* -1 automatico, 0 nessuno, 1..3 fissi */
    int aspect;
    int smooth;        /* filtro bilineare */
    int vi_full;       /* 1: filtri VI completi (anti-aliasing, dither), 0: immagine diretta */
    int audio;
    int async_gfx;     /* grafica sul secondo thread hardware del PPU */
    int show_fps;
    int rumble;
    int padmap;
    int renderer;      /* 0 GPU (renderer della 360 sull'RSX), 1 software */
    int gpu_res;       /* risoluzione interna GPU: 0 320x240, 1 640x480, 2 960x720 */
    int tex_filter;    /* 0 filtro a 3 punti dell'N64, 1 bilineare, 2 nitido */
    int fxaa;          /* bordi ammorbiditi (FXAA) */
    int screen_fx;     /* effetto schermo: 0 nessuno, 1 linee, 2 CRT, 3 CRT curvo, 4 LCD, 5 linee leggere, 6 vignetta, 7 griglia, 8 punti */
    int last_index;    /* ultima ROM selezionata */
    char last_rom[512];
} config_t;

extern config_t g_cfg;

void config_defaults(config_t *c);
void config_load(void);
void config_save(void);

#ifdef __cplusplus
}
#endif

#endif
