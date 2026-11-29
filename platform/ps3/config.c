#include "config.h"
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

config_t g_cfg;

void config_defaults(config_t *c)
{
    memset(c, 0, sizeof(*c));
    c->lang = 0;
    c->cpu = CPU_AUTO;
    c->cpi = 2;
    c->frameskip = -1;
    c->aspect = ASPECT_43;
    c->smooth = 1;
    c->vi_full = 0;   /* i filtri VI completi costano molto sul PPU */
    c->audio = 1;
    c->async_gfx = 1;
    c->show_fps = 0;
    c->rumble = 1;
    c->padmap = PADMAP_STANDARD;
    c->renderer = 0;
    c->gpu_res = 1;
    c->tex_filter = 1;
    c->fxaa = 0;
    c->screen_fx = 0;
    c->last_index = 0;
}

static void path_of(char *out, size_t n)
{
    path_join(out, n, plat_data_dir(), "settings.ini");
}

void config_load(void)
{
    char p[1024];
    size_t len;
    config_defaults(&g_cfg);
    path_of(p, sizeof(p));
    char *t = file_read_all(p, &len, 64 * 1024);
    if (!t) return;
    char *line = t;
    while (line && *line) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *eq = strchr(line, '=');
        if (eq) {
            *eq = 0;
            char *k = line, *v = eq + 1;
            str_trim(k);
            str_trim(v);
            int iv = atoi(v);
            if (!strcmp(k, "lang")) g_cfg.lang = CLAMP(iv, 0, 1);
            else if (!strcmp(k, "cpu")) g_cfg.cpu = CLAMP(iv, 0, 1);
            else if (!strcmp(k, "cpi")) g_cfg.cpi = CLAMP(iv, 1, 4);
            else if (!strcmp(k, "frameskip")) g_cfg.frameskip = CLAMP(iv, -1, 3);
            else if (!strcmp(k, "aspect")) g_cfg.aspect = CLAMP(iv, 0, 3);
            else if (!strcmp(k, "renderer")) g_cfg.renderer = CLAMP(iv, 0, 1);
            else if (!strcmp(k, "gpu_res")) g_cfg.gpu_res = CLAMP(iv, 0, 2);
            else if (!strcmp(k, "tex_filter")) g_cfg.tex_filter = CLAMP(iv, 0, 2);
            else if (!strcmp(k, "fxaa")) g_cfg.fxaa = iv != 0;
            else if (!strcmp(k, "screen_fx")) g_cfg.screen_fx = CLAMP(iv, 0, 8);
            else if (!strcmp(k, "smooth")) g_cfg.smooth = iv != 0;
            else if (!strcmp(k, "vi_full")) g_cfg.vi_full = iv != 0;
            else if (!strcmp(k, "audio")) g_cfg.audio = iv != 0;
            else if (!strcmp(k, "async_gfx")) g_cfg.async_gfx = iv != 0;
            else if (!strcmp(k, "show_fps")) g_cfg.show_fps = iv != 0;
            else if (!strcmp(k, "rumble")) g_cfg.rumble = iv != 0;
            else if (!strcmp(k, "padmap")) g_cfg.padmap = CLAMP(iv, 0, 1);
            else if (!strcmp(k, "last_index")) g_cfg.last_index = iv < 0 ? 0 : iv;
            else if (!strcmp(k, "last_rom")) str_copy(g_cfg.last_rom, v, sizeof(g_cfg.last_rom));
        }
        line = next;
    }
    free(t);
    g_lang = g_cfg.lang;
}

void config_save(void)
{
    char p[1024], buf[2048];
    path_of(p, sizeof(p));
    str_printf(buf, sizeof(buf),
               "lang=%d\ncpu=%d\ncpi=%d\nframeskip=%d\naspect=%d\nsmooth=%d\nvi_full=%d\naudio=%d\n"
               "async_gfx=%d\nshow_fps=%d\nrumble=%d\npadmap=%d\nlast_index=%d\nlast_rom=%s\n"
               "renderer=%d\ngpu_res=%d\ntex_filter=%d\nfxaa=%d\nscreen_fx=%d\n",
               g_cfg.lang, g_cfg.cpu, g_cfg.cpi, g_cfg.frameskip, g_cfg.aspect, g_cfg.smooth, g_cfg.vi_full,
               g_cfg.audio, g_cfg.async_gfx, g_cfg.show_fps, g_cfg.rumble, g_cfg.padmap, g_cfg.last_index, g_cfg.last_rom,
               g_cfg.renderer, g_cfg.gpu_res, g_cfg.tex_filter, g_cfg.fxaa, g_cfg.screen_fx);
    plat_mkdirs(plat_data_dir());
    file_write_atomic(p, buf, strlen(buf));
}
