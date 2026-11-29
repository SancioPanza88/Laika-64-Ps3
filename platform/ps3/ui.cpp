// LAIKA 64 PS3 - interfaccia: elenco delle ROM, impostazioni, informazioni, menu di pausa.
// Tutto è disegnato via software nel backbuffer 1280x720 (stesso stile di SSPI PS3).
#include "ui.h"
#include "emu.h"
#include "config.h"
#include "platform.h"
#include "gfx.h"
#include "util.h"

#include "common/h64_version.h"
#include "cart/h64_rom.h"
#include "cart/h64_save.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <strings.h>
#include <vector>
#include <string>
#include <algorithm>

// ---------------------------------------------------------------- input

static uint32_t s_prevHeld, s_pressed;
static uint64_t s_repeatAt, s_now;
static uint32_t s_repeatBtn;

static void input_update(void)
{
    uint32_t held = plat_buttons();
    s_now = plat_ticks_ms();
    s_pressed = held & ~s_prevHeld;
    const uint32_t rep = BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT | BTN_L1 | BTN_R1;
    uint32_t r = held & rep;
    if (s_pressed & rep) {
        s_repeatBtn = s_pressed & rep;
        s_repeatAt = s_now + 380;
    } else if (r && (r & s_repeatBtn) && s_now >= s_repeatAt) {
        s_pressed |= r & s_repeatBtn;
        s_repeatAt = s_now + 70;
    } else if (!r) {
        s_repeatBtn = 0;
    }
    s_prevHeld = held;
}

static int btn(uint32_t b) { return (s_pressed & b) != 0; }

// Aspetta che tutti i tasti siano rilasciati (es. uscendo dal gioco con SELECT)
static void input_flush(void)
{
    s_prevHeld = plat_buttons();
    s_pressed = 0;
}

// ---------------------------------------------------------------- disegno di base

enum { G_CROSS, G_CIRCLE, G_SQUARE, G_TRIANGLE, G_DPAD, G_L1, G_R1, G_L2, G_R2, G_START, G_SELECT };
struct hint_t { int glyph; const char *label; };

static int glyph_btn(int x, int cy, int g)
{
    if (plat_enter_is_circle()) { if (g == G_CROSS) g = G_CIRCLE; else if (g == G_CIRCLE) g = G_CROSS; }
    float r = 12.0f, cx = x + r;
    switch (g) {
    case G_CROSS:
        gfx_ring(cx, cy, r, 1.6f, COL_TEXT2, 255);
        gfx_line(cx - 5, cy - 5, cx + 5, cy + 5, 2.0f, COL_BTN_CROSS, 255);
        gfx_line(cx + 5, cy - 5, cx - 5, cy + 5, 2.0f, COL_BTN_CROSS, 255);
        return 24;
    case G_CIRCLE:
        gfx_ring(cx, cy, r, 1.6f, COL_TEXT2, 255);
        gfx_ring(cx, cy, 6.0f, 2.0f, COL_BTN_CIRCLE, 255);
        return 24;
    case G_SQUARE:
        gfx_ring(cx, cy, r, 1.6f, COL_TEXT2, 255);
        gfx_rrect_outline((int)cx - 5, cy - 5, 11, 11, 1, 2, COL_BTN_SQUARE, 255);
        return 24;
    case G_TRIANGLE:
        gfx_ring(cx, cy, r, 1.6f, COL_TEXT2, 255);
        gfx_line(cx, cy - 6, cx + 6, cy + 4.5f, 1.8f, COL_BTN_TRI, 255);
        gfx_line(cx + 6, cy + 4.5f, cx - 6, cy + 4.5f, 1.8f, COL_BTN_TRI, 255);
        gfx_line(cx - 6, cy + 4.5f, cx, cy - 6, 1.8f, COL_BTN_TRI, 255);
        return 24;
    case G_DPAD:
        gfx_rrect(x + 8, cy - 11, 8, 22, 2, COL_TEXT2, 255);
        gfx_rrect(x + 1, cy - 4, 22, 8, 2, COL_TEXT2, 255);
        return 24;
    default: {
        const char *t = g == G_L1 ? "L1" : g == G_R1 ? "R1" : g == G_L2 ? "L2" : g == G_R2 ? "R2" : g == G_START ? "START" : "SELECT";
        int w = gfx_text_w(FONT_SMALL, t) + 12;
        gfx_rrect_outline(x, cy - 11, w, 22, 6, 2, COL_TEXT2, 255);
        gfx_text(FONT_SMALL, x + 6, cy - 9, t, COL_TEXT, 255);
        return w;
    }
    }
}

static int glyph_w(int g)
{
    if (g >= G_L1) {
        const char *t = g == G_START ? "START" : g == G_SELECT ? "SELECT" : "L1";
        return gfx_text_w(FONT_SMALL, t) + 12;
    }
    return 24;
}

static void draw_hints(int cx, int cy, const hint_t *h, int n)
{
    int w = 0;
    for (int i = 0; i < n; i++) w += glyph_w(h[i].glyph) + 8 + gfx_text_w(FONT_BODY, h[i].label) + 26;
    int x = cx - (w - 26) / 2;
    for (int i = 0; i < n; i++) {
        x += glyph_btn(x, cy, h[i].glyph) + 8;
        x += gfx_text(FONT_BODY, x, cy - 11, h[i].label, COL_TEXT, 255) + 26;
    }
}

static void draw_background(void)
{
    gfx_vgrad(0, 0, SCREEN_W, SCREEN_H, COL_BG_TOP, COL_BG_BOTTOM);
}

static void draw_topbar(const char *right)
{
    gfx_rect(0, 0, SCREEN_W, 84, COL_BAR);
    gfx_rect(0, 84, SCREEN_W, 1, COL_LINE);
    gfx_image(&g_logo_small, 36, 14, 255);
    gfx_text(FONT_SMALL, 36 + g_logo_small.w + 10, 34, "PS3", COL_ACCENT, 255);
    if (right) gfx_text_right(FONT_SMALL, SCREEN_W - 40, 32, right, COL_TEXT2, 255);
}

static void draw_footer(const char *screen, const hint_t *h, int n)
{
    gfx_rect(0, SCREEN_H - 66, SCREEN_W, 66, COL_BAR);
    gfx_rect(0, SCREEN_H - 66, SCREEN_W, 1, COL_LINE);
    gfx_text(FONT_BODY, 40, SCREEN_H - 44, screen, COL_TEXT, 255);
    draw_hints(SCREEN_W / 2 + 40, SCREEN_H - 33, h, n);
    char v[64];
    str_printf(v, sizeof(v), "v%s", LAIKA_PS3_VERSION);
    gfx_text_right(FONT_SMALL, SCREEN_W - 40, SCREEN_H - 41, v, COL_TEXT3, 255);
}

static void card(int x, int y, int w, int h, int selected)
{
    if (selected) {
        gfx_rrect(x, y, w, h, 10, COL_CARD_SEL, 255);
        gfx_rrect_outline(x, y, w, h, 10, 2, COL_BORDER_SEL, 255);
    } else {
        gfx_rrect(x, y, w, h, 10, COL_CARD, 255);
    }
}

static void chip(int x, int y, const char *text, uint32_t fg, uint32_t bg)
{
    int w = gfx_text_w(FONT_SMALL, text) + 16;
    gfx_rrect(x, y, w, 24, 12, bg, 255);
    gfx_text(FONT_SMALL, x + 8, y + 3, text, fg, 255);
}

static void scrollbar(int x, int y, int h, int first, int visible, int total)
{
    if (total <= visible) return;
    gfx_rrect(x, y, 4, h, 2, COL_LINE, 255);
    int th = MAX(30, h * visible / total);
    int ty = y + (h - th) * first / MAX(1, total - visible);
    gfx_rrect(x, ty, 4, th, 2, COL_TEXT3, 255);
}

static void list_nav(int *sel, int *scroll, int count, int visible)
{
    if (count <= 0) { *sel = 0; *scroll = 0; return; }
    if (btn(BTN_DOWN)) (*sel)++;
    if (btn(BTN_UP)) (*sel)--;
    if (btn(BTN_R1)) *sel += visible;
    if (btn(BTN_L1)) *sel -= visible;
    if (*sel < 0) *sel = btn(BTN_UP) && !btn(BTN_L1) ? count - 1 : 0;
    if (*sel >= count) *sel = btn(BTN_DOWN) && !btn(BTN_R1) ? 0 : count - 1;
    if (*sel < *scroll) *scroll = *sel;
    if (*sel >= *scroll + visible) *scroll = *sel - visible + 1;
    *scroll = CLAMP(*scroll, 0, MAX(0, count - visible));
}

// ---------------------------------------------------------------- messaggi

static char s_toast[96];
static uint64_t s_toastUntil;

void ui_set_toast(const char *text)
{
    str_copy(s_toast, text, sizeof(s_toast));
    s_toastUntil = plat_ticks_ms() + 2200;
}

const char *ui_toast_text(uint64_t now)
{
    return (s_toast[0] && now < s_toastUntil) ? s_toast : NULL;
}

static void draw_dialog(const char *title, const char *text, const hint_t *h, int n)
{
    gfx_rect_a(0, 0, SCREEN_W, SCREEN_H, 0x000000, 170);
    int w = 720, x = (SCREEN_W - w) / 2;
    int th = gfx_text_wrap(FONT_BODY, 0, -1000, text, w - 80, 12, COL_TEXT2, 0);
    int hgt = 150 + th;
    int y = (SCREEN_H - hgt) / 2;
    gfx_rrect(x, y, w, hgt, 14, COL_CARD, 255);
    gfx_rrect_outline(x, y, w, hgt, 14, 1, COL_LINE, 255);
    gfx_text(FONT_LARGE, x + 40, y + 28, title, COL_TEXT, 255);
    gfx_text_wrap(FONT_BODY, x + 40, y + 78, text, w - 80, 12, COL_TEXT2, 255);
    draw_hints(SCREEN_W / 2, y + hgt - 34, h, n);
}

void ui_message(const char *title, const char *text)
{
    fb_t *fb = plat_backbuffer();
    std::vector<uint32_t> saved(fb->px, fb->px + SCREEN_W * SCREEN_H);
    input_flush();
    for (;;) {
        input_update();
        if (plat_should_exit()) return;
        if (btn(BTN_OK | BTN_BACK)) break;
        gfx_begin(fb);
        memcpy(fb->px, &saved[0], SCREEN_W * SCREEN_H * 4);
        hint_t h[] = { { G_CROSS, "OK" } };
        draw_dialog(title, text, h, 1);
        plat_present();
        plat_sleep_ms(16);
    }
    input_flush();
}

static int ui_confirm(const char *title, const char *text)
{
    fb_t *fb = plat_backbuffer();
    std::vector<uint32_t> saved(fb->px, fb->px + SCREEN_W * SCREEN_H);
    input_flush();
    int r = 0;
    for (;;) {
        input_update();
        if (plat_should_exit()) return 1;
        if (btn(BTN_OK)) { r = 1; break; }
        if (btn(BTN_BACK)) { r = 0; break; }
        gfx_begin(fb);
        memcpy(fb->px, &saved[0], SCREEN_W * SCREEN_H * 4);
        hint_t h[] = { { G_CROSS, L("Sì", "Yes") }, { G_CIRCLE, "No" } };
        draw_dialog(title, text, h, 2);
        plat_present();
        plat_sleep_ms(16);
    }
    input_flush();
    return r;
}

void ui_busy(const char *text)
{
    fb_t *fb = plat_backbuffer();
    gfx_begin(fb);
    draw_background();
    gfx_image(&g_logo_big, (SCREEN_W - g_logo_big.w) / 2, 220, 255);
    gfx_text_center(FONT_MEDIUM, SCREEN_W / 2, 420, text, COL_TEXT2, 255);
    plat_present();
}

// ---------------------------------------------------------------- elenco ROM

struct RomEntry
{
    std::string path, name, dev, folder;
    uint64_t size;
    int hdrState;   // 0 da leggere, 1 letta, -1 non valida
    rom_header_t hdr;
};

static std::vector<RomEntry> s_roms;
static int s_sel, s_scroll;
static std::vector<std::string> s_scanned;

static int rom_ext(const char *name)
{
    static const char *ext[] = { ".z64", ".n64", ".v64", ".rom", ".bin", ".zip" };
    for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++)
        if (str_ends_ci(name, ext[i])) return 1;
    return 0;
}

struct ScanCtx { const char *dir; const char *dev; int depth; };

static void scan_dir(const char *dir, const char *dev, int depth);

static void scan_cb(const char *name, int is_dir, uint64_t size, void *ctx)
{
    ScanCtx *c = (ScanCtx *)ctx;
    char full[1024];
    path_join(full, sizeof(full), c->dir, name);
    if (is_dir) {
        if (c->depth < 2 && name[0] != '.') scan_dir(full, c->dev, c->depth + 1);
        return;
    }
    if (!rom_ext(name) || size < 4096 || size > (128ull << 20)) return;
    RomEntry e;
    e.path = full;
    std::string n = name;
    size_t dot = n.rfind('.');
    if (dot != std::string::npos) n = n.substr(0, dot);
    e.name = n;
    e.dev = c->dev;
    e.folder = c->dir;
    e.size = size;
    e.hdrState = 0;
    memset(&e.hdr, 0, sizeof(e.hdr));
    s_roms.push_back(e);
}

static void scan_dir(const char *dir, const char *dev, int depth)
{
    for (size_t i = 0; i < s_scanned.size(); i++)
        if (str_eq_ci(s_scanned[i].c_str(), dir)) return;   // stessa cartella con un altro nome (maiuscole)
    s_scanned.push_back(dir);
    ScanCtx c = { dir, dev, depth };
    plat_list_dir(dir, scan_cb, &c);
}

static const char *const s_romDirs[] = { "ROMS/N64", "roms/n64", "ROMS/n64", "roms/N64", "N64", "n64", "ROMS/Nintendo 64", "roms/nintendo64" };

static bool rom_less(const RomEntry &a, const RomEntry &b)
{
    int c = strcasecmp(a.name.c_str(), b.name.c_str());
    if (c) return c < 0;
    return a.path < b.path;
}

static void scan_roms(void)
{
    char d[1024];
    s_roms.clear();
    s_scanned.clear();
    for (size_t i = 0; i < sizeof(s_romDirs) / sizeof(s_romDirs[0]); i++) {
        path_join(d, sizeof(d), plat_hdd_root(), s_romDirs[i]);
        if (plat_is_dir(d)) scan_dir(d, "HDD", 0);
    }
    path_join(d, sizeof(d), plat_app_dir(), "roms");
    plat_mkdirs(d);
    scan_dir(d, "HDD", 0);
    for (int u = 0; u < plat_usb_count(); u++) {
        const char *root = plat_usb_root(u);
        if (!plat_is_dir(root)) continue;
        char dev[16];
        str_printf(dev, sizeof(dev), "USB%d", u);
        for (size_t i = 0; i < sizeof(s_romDirs) / sizeof(s_romDirs[0]); i++) {
            path_join(d, sizeof(d), root, s_romDirs[i]);
            if (plat_is_dir(d)) scan_dir(d, dev, 0);
        }
    }
    std::sort(s_roms.begin(), s_roms.end(), rom_less);
    // ripristina la selezione dell'ultima ROM giocata
    s_sel = 0;
    for (size_t i = 0; i < s_roms.size(); i++)
        if (g_cfg.last_rom[0] && s_roms[i].path == g_cfg.last_rom) { s_sel = (int)i; break; }
    s_scroll = MAX(0, s_sel - 5);
}

static const char *region_name(int r)
{
    switch (r) {
    case 'E': return L("USA", "USA");
    case 'J': return L("Giappone", "Japan");
    case 'P': case 'X': case 'Y': return L("Europa", "Europe");
    case 'D': return L("Germania", "Germany");
    case 'F': return L("Francia", "France");
    case 'I': return L("Italia", "Italy");
    case 'S': return L("Spagna", "Spain");
    case 'U': return "Australia";
    case 'A': return L("Asia / tutte", "Asia / all");
    default: return "?";
    }
}

static int has_files(const char *dir)
{
    struct C { int n; };
    C c = { 0 };
    plat_list_dir(dir, [](const char *, int, uint64_t, void *x) { ((C *)x)->n++; }, &c);
    return c.n;
}

static void draw_rom_details(RomEntry &e, int x, int y, int w)
{
    if (e.hdrState == 0) e.hdrState = emu_read_header(e.path.c_str(), &e.hdr) == 0 ? 1 : -1;
    card(x, y, w, 470, 0);
    int cx = x + 28, cy = y + 24;
    gfx_text_fit(FONT_LARGE, cx, cy, e.name.c_str(), w - 56, COL_TEXT, 255);
    cy += 52;
    char line[256], sz[32];
    if (e.hdrState > 0) {
        str_printf(line, sizeof(line), "%s:  %s", L("Nome interno", "Internal name"), e.hdr.name[0] ? e.hdr.name : "-");
        gfx_text_fit(FONT_BODY, cx, cy, line, w - 56, COL_TEXT2, 255);
        cy += 32;
        str_printf(line, sizeof(line), "%s:  %s   %s:  %s (%s)", L("Codice", "Code"), e.hdr.code, L("Regione", "Region"),
                   region_name(e.hdr.region), e.hdr.pal ? "PAL 50 Hz" : "NTSC 60 Hz");
        gfx_text_fit(FONT_BODY, cx, cy, line, w - 56, COL_TEXT2, 255);
        cy += 32;
        static const char *orders[] = { "z64 (big endian)", "v64 (byte swapped)", "n64 (little endian)" };
        format_size(e.size, sz, sizeof(sz));
        str_printf(line, sizeof(line), "%s:  %s   %s:  %s", L("Formato", "Format"),
                   str_ends_ci(e.path.c_str(), ".zip") ? "zip" : orders[CLAMP(e.hdr.order, 0, 2)], L("Dimensione", "Size"), sz);
        gfx_text_fit(FONT_BODY, cx, cy, line, w - 56, COL_TEXT2, 255);
        cy += 32;
    } else {
        gfx_text(FONT_BODY, cx, cy, L("Intestazione non riconosciuta: forse non è una ROM N64.",
                                      "Unrecognised header: maybe not an N64 ROM."), COL_WARN, 255);
        cy += 32;
    }
    str_printf(line, sizeof(line), "%s:  %s", L("Posizione", "Location"), e.path.c_str());
    cy += gfx_text_wrap(FONT_SMALL, cx, cy, line, w - 56, 3, COL_TEXT3, 255) + 18;

    // chip: dispositivo, stati salvati
    int chx = cx;
    chip(chx, cy, e.dev.c_str(), 0xFFFFFF, e.dev == "HDD" ? 0x3A5F9E : 0x6A4A9E);
    chx += gfx_text_w(FONT_SMALL, e.dev.c_str()) + 26;
    if (e.hdrState > 0) {
        // la cartella degli stati ha lo stesso nome che userà il core
        char st[700], nm[64], base[600];
        H64Rom r;
        memset(&r, 0, sizeof(r));
        str_copy(r.name, e.hdr.name, sizeof(r.name));
        str_copy(r.gameCode, e.hdr.code, sizeof(r.gameCode));
        r.crc1 = e.hdr.crc1;
        h64_save_folder_name(&r, nm, sizeof(nm));
        path_join(base, sizeof(base), plat_data_dir(), "states");
        path_join(st, sizeof(st), base, nm);
        if (plat_is_dir(st) && has_files(st)) {
            chip(chx, cy, L("Stati salvati", "Saved states"), 0x101012, COL_OK);
            chx += gfx_text_w(FONT_SMALL, L("Stati salvati", "Saved states")) + 26;
        }
    }
    cy += 50;
    gfx_rect(cx, cy, w - 56, 1, COL_LINE);
    cy += 18;
    gfx_text(FONT_MEDIUM, cx, cy, L("Comandi in gioco", "In-game controls"), COL_TEXT, 255);
    cy += 36;
    const char *help = L("Croce = A   Quadrato = B   L2/R2 = Z   L1/R1 = L/R\n"
                         "Levetta sinistra = levetta N64   Levetta destra = tasti C\n"
                         "SELECT: menu di pausa   SELECT+R1/L1: salva/carica stato\n"
                         "SELECT+R2: avanti veloce   SELECT+L2: mostra FPS",
                         "Cross = A   Square = B   L2/R2 = Z   L1/R1 = L/R\n"
                         "Left stick = N64 stick   Right stick = C buttons\n"
                         "SELECT: pause menu   SELECT+R1/L1: save/load state\n"
                         "SELECT+R2: fast forward   SELECT+L2: show FPS");
    gfx_text_wrap(FONT_SMALL, cx, cy, help, w - 56, 6, COL_TEXT2, 255);
}

static void draw_empty(void)
{
    gfx_image(&g_logo_big, (SCREEN_W - g_logo_big.w) / 2, 170, 120);
    gfx_text_center(FONT_LARGE, SCREEN_W / 2, 350, L("Nessuna ROM trovata", "No ROMs found"), COL_TEXT, 255);
    gfx_text_center(FONT_BODY, SCREEN_W / 2, 400,
                    L("Copia le ROM (.z64 .n64 .v64 .zip) in una di queste cartelle e premi Quadrato:",
                      "Copy your ROMs (.z64 .n64 .v64 .zip) into one of these folders and press Square:"), COL_TEXT2, 255);
    gfx_text_center(FONT_BODY, SCREEN_W / 2, 440, "/dev_hdd0/ROMS/N64      /dev_usb000/ROMS/N64      /dev_usb000/N64", COL_ACCENT, 255);
    gfx_text_center(FONT_SMALL, SCREEN_W / 2, 478, "/dev_hdd0/game/LAIK00064/USRDIR/roms", COL_TEXT3, 255);
}

// ---------------------------------------------------------------- impostazioni

struct Setting { const char *it, *en; int *val; int lo, hi; };

static const char *setting_value(int idx, int v)
{
    static char buf[64];
    switch (idx) {
    case 0: return v ? "English" : "Italiano";
    case 1: return v == CPU_AUTO ? L("Ricompilatore se possibile", "Recompiler if possible") : L("Solo interprete", "Interpreter only");
    case 2: return v <= 2 ? L("2 - precisa", "2 - accurate") : v == 3 ? L("3 - più veloce", "3 - faster") : L("4 - la più veloce", "4 - fastest");
    case 3:
        if (v < 0) return L("Automatico", "Automatic");
        if (v == 0) return L("Mai", "Never");
        str_printf(buf, sizeof(buf), L("Mostra 1 fotogramma su %d", "Show 1 frame in %d"), v + 1);
        return buf;
    case 4: return v == ASPECT_43 ? "4:3" : v == ASPECT_FULL ? L("Schermo intero (16:9)", "Full screen (16:9)")
                 : v == ASPECT_WIDE ? L("16:9 panoramico (solo GPU)", "16:9 widescreen (GPU only)") : L("4:3 a scala intera", "4:3 integer scale");
    case 5: return v ? L("Morbido (bilineare)", "Smooth (bilinear)") : L("Nitido (pixel)", "Sharp (pixels)");
    case 6: return v ? L("Completo (come la console)", "Full (like the console)") : L("Veloce (senza filtri)", "Fast (no filters)");
    case 7: case 8: case 9: case 10: return v ? L("Sì", "On") : "No";
    case 11: return v == PADMAP_STANDARD ? L("Standard", "Standard") : L("Tasti C anche su Triangolo/Cerchio", "C buttons also on Triangle/Circle");
    case 12: return v ? L("Software (come l'N64)", "Software (like the N64)") : L("GPU del PS3 (come la 360)", "PS3 GPU (like the 360)");
    case 13: return v == 0 ? "320x240" : v == 1 ? "640x480" : "960x720";
    case 14: return v == 0 ? L("3 punti (come l'N64)", "3-point (like the N64)") : v == 1 ? L("Bilineare", "Bilinear") : L("Nitido", "Sharp");
    case 15: return v ? L("Sì", "On") : "No";
    case 16: {
        static const char *it[9] = { "Nessuno", "Linee", "CRT", "CRT curvo", "LCD", "Linee leggere", "Vignetta", "Griglia RGB", "Punti" };
        static const char *en[9] = { "None", "Scanlines", "CRT", "Curved CRT", "LCD", "Light scanlines", "Vignette", "Aperture grille", "Dot matrix" };
        return g_lang ? en[v % 9] : it[v % 9];
    }
    }
    return "";
}

static void ui_settings(int inGame)
{
    Setting s[] = {
        { "Lingua", "Language", &g_cfg.lang, 0, 1 },
        { "CPU", "CPU", &g_cfg.cpu, 0, 1 },
        { "Cicli per istruzione", "Cycles per instruction", &g_cfg.cpi, 2, 4 },
        { "Salto fotogrammi", "Frame skip", &g_cfg.frameskip, -1, 3 },
        { "Formato immagine", "Aspect ratio", &g_cfg.aspect, 0, 3 },
        { "Filtro immagine", "Image filter", &g_cfg.smooth, 0, 1 },
        { "Uscita video N64", "N64 video output", &g_cfg.vi_full, 0, 1 },
        { "Audio", "Audio", &g_cfg.audio, 0, 1 },
        { "Grafica in parallelo (2° thread)", "Parallel graphics (2nd thread)", &g_cfg.async_gfx, 0, 1 },
        { "Mostra FPS", "Show FPS", &g_cfg.show_fps, 0, 1 },
        { "Vibrazione", "Rumble", &g_cfg.rumble, 0, 1 },
        { "Comandi", "Controls", &g_cfg.padmap, 0, 1 },
        { "Renderer grafico", "Graphics renderer", &g_cfg.renderer, 0, 1 },
        { "Risoluzione interna (GPU)", "Internal resolution (GPU)", &g_cfg.gpu_res, 0, 2 },
        { "Filtro texture (GPU)", "Texture filter (GPU)", &g_cfg.tex_filter, 0, 2 },
        { "Bordi ammorbiditi FXAA (GPU)", "FXAA edge smoothing (GPU)", &g_cfg.fxaa, 0, 1 },
        { "Effetto schermo (GPU)", "Screen effect (GPU)", &g_cfg.screen_fx, 0, 8 },
    };
    const char *desc[] = {
        L("Lingua dell'interfaccia.", "Interface language."),
        L("Il ricompilatore traduce il codice MIPS in PowerPC ed è molto più veloce, ma serve un CFW con Cobra o PS3HEN (PS3MAPI). Vale dalla prossima partita.",
          "The recompiler translates MIPS code to PowerPC and is much faster, but needs a CFW with Cobra or PS3HEN (PS3MAPI). Applies from the next game."),
        L("Valori più alti fanno girare meno istruzioni N64 al secondo: più velocità, ma qualche gioco può rallentare o comportarsi diversamente. Vale dalla prossima partita.",
          "Higher values run fewer N64 instructions per second: faster, but some games may slow down or behave differently. Applies from the next game."),
        L("Salta il disegno di alcuni fotogrammi quando l'emulazione è in ritardo.", "Skips drawing some frames when the emulation falls behind."),
        L("4:3 è il formato originale. 16:9 panoramico (solo GPU) allarga il 3D senza deformarlo, come sulla 360.",
          "4:3 is the original shape. 16:9 widescreen (GPU only) widens the 3D without stretching it, as on the 360."),
        L("Filtro della GPU del PS3 per ingrandire l'immagine.", "PS3 GPU filter used to enlarge the picture."),
        L("Completo applica anti-aliasing e dither come l'N64; Veloce mostra direttamente l'immagine (più leggero).",
          "Full applies anti-aliasing and dither like the N64; Fast shows the picture directly (lighter)."),
        L("Disattivarlo rende l'emulazione un po' più leggera.", "Turning it off makes emulation a little lighter."),
        L("Disegna la grafica sul secondo thread del processore mentre la CPU N64 va avanti. Disattivalo se un gioco mostra difetti. Vale dalla prossima partita.",
          "Draws graphics on the processor's second thread while the N64 CPU keeps going. Turn it off if a game shows glitches. Applies from the next game."),
        L("Percentuale di velocità e fotogrammi al secondo in alto a sinistra.", "Speed percentage and frames per second, top left."),
        L("Rumble Pak: il controller vibra nei giochi che lo supportano.", "Rumble Pak: the controller vibrates in games that support it."),
        L("Standard: Croce A, Quadrato B, L2/R2 Z, levetta destra tasti C. L'altra aggiunge i tasti C su Triangolo (su), Cerchio (destra), L3/R3.",
          "Standard: Cross A, Square B, L2/R2 Z, right stick C buttons. The other adds C buttons on Triangle (up), Circle (right), L3/R3."),
        L("GPU: il renderer di LAIKA 64 per Xbox 360 portato sull'RSX (veloce). Software: l'RDP disegnato dal processore (preciso ma lento). Vale dalla prossima partita.",
          "GPU: the LAIKA 64 Xbox 360 renderer ported to the RSX (fast). Software: the RDP drawn by the processor (accurate but slow). Applies from the next game."),
        L("Quanti pixel disegna la GPU: più alta = immagine più definita, ma più lavoro per l'RSX.", "How many pixels the GPU draws: higher = sharper picture, more work for the RSX."),
        L("Come vengono filtrate le texture dei giochi.", "How the games' textures are filtered."),
        L("Ammorbidisce i bordi dei poligoni (al posto dell'anti-aliasing dell'N64).", "Smooths polygon edges (instead of the N64's anti-aliasing)."),
        L("Effetti dello schermo della versione 360: linee di scansione, tubo catodico, LCD...", "The 360 version's screen effects: scanlines, CRT tube, LCD..."),
    };
    const int n = (int)(sizeof(s) / sizeof(s[0]));
    int sel = 0, scroll = 0, visible = 10;
    input_flush();
    for (;;) {
        input_update();
        if (plat_should_exit()) break;
        if (btn(BTN_BACK) || btn(BTN_TRIANGLE)) break;
        if (btn(BTN_DOWN)) sel = (sel + 1) % n;
        if (btn(BTN_UP)) sel = (sel + n - 1) % n;
        if (sel < scroll) scroll = sel;
        if (sel >= scroll + visible) scroll = sel - visible + 1;
        int d = btn(BTN_RIGHT) || btn(BTN_OK) ? 1 : btn(BTN_LEFT) ? -1 : 0;
        if (d) {
            int v = *s[sel].val + d;
            if (v > s[sel].hi) v = s[sel].lo;
            if (v < s[sel].lo) v = s[sel].hi;
            *s[sel].val = v;
            if (sel == 0) g_lang = g_cfg.lang;
        }

        gfx_begin(plat_backbuffer());
        draw_background();
        draw_topbar(inGame ? L("Impostazioni (in gioco)", "Settings (in game)") : NULL);
        gfx_text(FONT_LARGE, 60, 110, L("Impostazioni", "Settings"), COL_TEXT, 255);
        int y = 166;
        for (int i = scroll; i < n && i < scroll + visible; i++) {
            int on = i == sel;
            card(60, y, SCREEN_W - 120, 38, on);
            gfx_text(FONT_BODY, 84, y + 8, g_lang ? s[i].en : s[i].it, on ? COL_TEXT : COL_TEXT2, 255);
            const char *v = setting_value(i, *s[i].val);
            int vw = gfx_text_w(FONT_BODY, v);
            gfx_text(FONT_BODY, SCREEN_W - 120 - vw, y + 8, v, on ? COL_ACCENT : COL_TEXT, 255);
            if (on) {
                gfx_text(FONT_BODY, SCREEN_W - 140 - vw, y + 8, "\xE2\x80\xB9", COL_TEXT3, 255);
                gfx_text(FONT_BODY, SCREEN_W - 110, y + 8, "\xE2\x80\xBA", COL_TEXT3, 255);
            }
            y += 42;
        }
        scrollbar(SCREEN_W - 50, 166, visible * 42 - 4, scroll, visible, n);
        gfx_text_wrap(FONT_SMALL, 60, 166 + visible * 42 + 8, desc[sel], SCREEN_W - 120, 2, COL_TEXT3, 255);
        hint_t h[] = { { G_DPAD, L("Cambia", "Change") }, { G_CIRCLE, L("Indietro", "Back") } };
        draw_footer(L("Impostazioni", "Settings"), h, 2);
        plat_present();
        plat_sleep_ms(16);
    }
    config_save();
    input_flush();
}

// ---------------------------------------------------------------- informazioni

static void ui_about(void)
{
    char fw[16] = "?", cpu[256];
    plat_firmware(fw, sizeof(fw));
    const char *st = emu_cpu_status();
    str_printf(cpu, sizeof(cpu), "%s: %s", L("CPU all'ultima partita", "CPU in the last game"), st[0] ? st : L("nessuna partita ancora", "no game yet"));
    input_flush();
    for (;;) {
        input_update();
        if (plat_should_exit() || btn(BTN_BACK | BTN_OK | BTN_START)) break;
        gfx_begin(plat_backbuffer());
        draw_background();
        draw_topbar(NULL);
        gfx_image(&g_logo_big, 60, 110, 255);
        int y = 280;
        char line[256];
        str_printf(line, sizeof(line), "LAIKA 64 PS3 %s  -  core LAIKA 64 %s  -  firmware %s", LAIKA_PS3_VERSION, H64_VERSION_STRING, fw);
        gfx_text(FONT_MEDIUM, 60, y, line, COL_TEXT, 255);
        y += 44;
        gfx_text(FONT_BODY, 60, y, cpu, COL_TEXT2, 255);
        y += 40;
        const char *par[3] = {
            L("Emulatore Nintendo 64 portato su PlayStation 3 dal core di LAIKA 64 (Xbox 360) di ErickaguirreD, "
              "licenza GPL-2.0. CPU: ricompilatore MIPS -> PowerPC quando il sistema concede memoria eseguibile "
              "(CFW Cobra o PS3HEN con PS3MAPI), altrimenti interprete. RSP in HLE, RDP software, immagine "
              "ingrandita dalla GPU del PS3.",
              "Nintendo 64 emulator ported to PlayStation 3 from the LAIKA 64 core (Xbox 360) by ErickaguirreD, "
              "GPL-2.0 licence. CPU: MIPS -> PowerPC recompiler when the system grants executable memory "
              "(Cobra CFW or PS3HEN with PS3MAPI), otherwise interpreter. HLE RSP, software RDP, picture "
              "enlarged by the PS3 GPU."),
            L("Salvataggi e stati: /dev_hdd0/game/LAIK00064/USRDIR/userdata (cartelle saves e states). Registro: userdata/laika.log",
              "Saves and states: /dev_hdd0/game/LAIK00064/USRDIR/userdata (saves and states folders). Log: userdata/laika.log"),
            L("Le ROM non sono incluse: usa solo copie dei giochi che possiedi.", "ROMs are not included: only use copies of games you own."),
        };
        for (int i = 0; i < 3; i++) y += gfx_text_wrap(FONT_BODY, 60, y, par[i], SCREEN_W - 120, 8, COL_TEXT2, 255) + 18;
        hint_t h[] = { { G_CIRCLE, L("Indietro", "Back") } };
        draw_footer(L("Informazioni", "About"), h, 1);
        plat_present();
        plat_sleep_ms(16);
    }
    input_flush();
}

// ---------------------------------------------------------------- menu di pausa

static std::vector<uint32_t> s_pauseBg;

static void build_pause_bg(const pause_info_t *pi)
{
    s_pauseBg.assign(SCREEN_W * SCREEN_H, 0x0A0A0B);
    if (!pi->frame || pi->frame_w <= 0 || pi->frame_h <= 0) return;
    int dh = SCREEN_H, dw = SCREEN_H * 4 / 3, ox = (SCREEN_W - dw) / 2;
    for (int y = 0; y < dh; y++) {
        const uint32_t *src = pi->frame + (y * pi->frame_h / dh) * pi->frame_pitch;
        uint32_t *row = &s_pauseBg[y * SCREEN_W + ox];
        for (int x = 0; x < dw; x++) {
            uint32_t c = src[x * pi->frame_w / dw];
            row[x] = (c >> 2) & 0x3F3F3F;   // scurito
        }
    }
}

int ui_pause_menu(pause_info_t *pi)
{
    enum { I_RESUME, I_SAVE, I_LOAD, I_RESET, I_SETTINGS, I_EXIT, I_QUIT, I_COUNT };
    int sel = 0;
    build_pause_bg(pi);
    input_flush();
    for (;;) {
        input_update();
        if (plat_should_exit()) return PAUSE_QUIT_APP;
        if (btn(BTN_BACK) || btn(BTN_SELECT) || btn(BTN_START)) return PAUSE_RESUME;
        if (btn(BTN_DOWN)) sel = (sel + 1) % I_COUNT;
        if (btn(BTN_UP)) sel = (sel + I_COUNT - 1) % I_COUNT;
        if ((sel == I_SAVE || sel == I_LOAD) && btn(BTN_LEFT)) pi->slot = (pi->slot + 9) % 10;
        if ((sel == I_SAVE || sel == I_LOAD) && btn(BTN_RIGHT)) pi->slot = (pi->slot + 1) % 10;
        if (btn(BTN_OK)) {
            switch (sel) {
            case I_RESUME: return PAUSE_RESUME;
            case I_SAVE:
                if (!pi->slot_used[pi->slot] || ui_confirm(L("Salva stato", "Save state"),
                                                         L("Lo slot contiene già uno stato: sovrascriverlo?", "The slot already holds a state: overwrite it?")))
                    return PAUSE_SAVE;
                break;
            case I_LOAD: return PAUSE_LOAD;
            case I_RESET:
                if (ui_confirm(L("Riavvia", "Reset"), L("Riavviare il gioco? I progressi non salvati andranno persi.",
                                                        "Reset the game? Unsaved progress will be lost.")))
                    return PAUSE_RESET;
                break;
            case I_SETTINGS:
                ui_settings(1);
                build_pause_bg(pi);
                break;
            case I_EXIT: return PAUSE_EXIT;
            case I_QUIT:
                if (ui_confirm(L("Esci", "Quit"), L("Tornare all'XMB? I salvataggi della cartuccia vengono scritti.",
                                                    "Return to the XMB? Cartridge saves are written.")))
                    return PAUSE_QUIT_APP;
                break;
            }
        }

        fb_t *fb = plat_backbuffer();
        gfx_begin(fb);
        memcpy(fb->px, &s_pauseBg[0], SCREEN_W * SCREEN_H * 4);
        int pw = 520, ph = 520, px = (SCREEN_W - pw) / 2, py = 80;
        gfx_rrect(px, py, pw, ph, 16, COL_CARD, 235);
        gfx_rrect_outline(px, py, pw, ph, 16, 1, COL_LINE, 255);
        gfx_image(&g_logo_small, px + (pw - g_logo_small.w) / 2, py + 18, 255);
        gfx_text_center(FONT_BODY, SCREEN_W / 2, py + 84, pi->title, COL_TEXT, 255);
        gfx_text_center(FONT_SMALL, SCREEN_W / 2, py + 110, pi->cpu, COL_TEXT3, 255);
        char lab[I_COUNT][64];
        str_copy(lab[I_RESUME], L("Riprendi", "Resume"), 64);
        str_printf(lab[I_SAVE], 64, "%s   \xE2\x80\xB9 %d \xE2\x80\xBA%s", L("Salva stato", "Save state"), pi->slot, pi->slot_used[pi->slot] ? "  \xE2\x97\x8F" : "");
        str_printf(lab[I_LOAD], 64, "%s   \xE2\x80\xB9 %d \xE2\x80\xBA%s", L("Carica stato", "Load state"), pi->slot, pi->slot_used[pi->slot] ? "  \xE2\x97\x8F" : "");
        str_copy(lab[I_RESET], L("Riavvia il gioco", "Reset the game"), 64);
        str_copy(lab[I_SETTINGS], L("Impostazioni", "Settings"), 64);
        str_copy(lab[I_EXIT], L("Torna all'elenco dei giochi", "Back to the game list"), 64);
        str_copy(lab[I_QUIT], L("Esci all'XMB", "Quit to the XMB"), 64);
        int y = py + 146;
        for (int i = 0; i < I_COUNT; i++) {
            int on = i == sel;
            card(px + 30, y, pw - 60, 42, on);
            gfx_text(FONT_BODY, px + 52, y + 10, lab[i], on ? COL_TEXT : COL_TEXT2, 255);
            y += 48;
        }
        hint_t h[] = { { G_CROSS, "OK" }, { G_CIRCLE, L("Riprendi", "Resume") } };
        draw_footer(L("Pausa", "Paused"), h, 2);
        plat_present();
        plat_sleep_ms(16);
    }
}

// ---------------------------------------------------------------- schermata principale

void ui_init(void)
{
    s_prevHeld = 0;
}

void ui_run(void)
{
    ui_busy(L("Ricerca delle ROM...", "Looking for ROMs..."));
    scan_roms();
    if (emu_jit_crashed_last_time())
        ui_message(L("Avviso", "Notice"),
                   L("L'ultima partita con il ricompilatore si è chiusa in modo anomalo. Per questa sessione si usa l'interprete. "
                     "Se il problema si ripete, imposta CPU = Solo interprete.",
                     "The last game with the recompiler ended abnormally. This session uses the interpreter. "
                     "If it happens again, set CPU = Interpreter only."));
    input_flush();
    const int visible = 11;
    for (;;) {
        input_update();
        if (plat_should_exit()) break;
        int n = (int)s_roms.size();
        list_nav(&s_sel, &s_scroll, n, visible);
        if (btn(BTN_SQUARE)) {
            ui_busy(L("Ricerca delle ROM...", "Looking for ROMs..."));
            scan_roms();
            continue;
        }
        if (btn(BTN_TRIANGLE)) { ui_settings(0); continue; }
        if (btn(BTN_START)) { ui_about(); continue; }
        if (btn(BTN_BACK)) {
            if (ui_confirm(L("Esci", "Quit"), L("Tornare all'XMB?", "Return to the XMB?"))) break;
            continue;
        }
        if (btn(BTN_OK) && n > 0) {
            RomEntry &e = s_roms[s_sel];
            str_copy(g_cfg.last_rom, e.path.c_str(), sizeof(g_cfg.last_rom));
            g_cfg.last_index = s_sel;
            config_save();
            char err[256];
            if (emu_run(e.path.c_str(), err, sizeof(err)) != 0)
                ui_message(L("Impossibile avviare il gioco", "Cannot start the game"), err);
            if (plat_should_exit()) break;
            input_flush();
            continue;
        }

        gfx_begin(plat_backbuffer());
        draw_background();
        char right[64];
        str_printf(right, sizeof(right), "%d %s", n, n == 1 ? L("gioco", "game") : L("giochi", "games"));
        draw_topbar(right);
        if (n == 0) {
            draw_empty();
        } else {
            int lx = 40, lw = 560, y = 110;
            for (int i = s_scroll; i < n && i < s_scroll + visible; i++) {
                int on = i == s_sel;
                card(lx, y, lw, 44, on);
                gfx_text_fit(FONT_BODY, lx + 20, y + 11, s_roms[i].name.c_str(), lw - 110, on ? COL_TEXT : COL_TEXT2, 255);
                gfx_text_right(FONT_SMALL, lx + lw - 18, y + 13, s_roms[i].dev.c_str(), COL_TEXT3, 255);
                y += 49;
            }
            scrollbar(lx + lw + 10, 110, visible * 49 - 5, s_scroll, visible, n);
            draw_rom_details(s_roms[s_sel], 630, 110, SCREEN_W - 630 - 40);
        }
        hint_t h[] = { { G_CROSS, L("Gioca", "Play") }, { G_TRIANGLE, L("Impostazioni", "Settings") },
                       { G_SQUARE, L("Aggiorna", "Refresh") }, { G_START, L("Info", "About") } };
        draw_footer(L("Giochi", "Games"), h, 4);
        plat_present();
        plat_sleep_ms(16);
    }
}
