/* Interfaccia: elenco delle ROM, impostazioni, menu di pausa, messaggi. */
#ifndef LAIKA_UI_H
#define LAIKA_UI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { PAUSE_RESUME = 0, PAUSE_SAVE, PAUSE_LOAD, PAUSE_RESET, PAUSE_EXIT, PAUSE_QUIT_APP };

typedef struct {
    const uint32_t *frame;   /* ultimo fotogramma (XRGB) per lo sfondo, pitch = frame_pitch */
    int frame_w, frame_h, frame_pitch;
    const char *title;       /* nome del gioco */
    const char *cpu;         /* "Ricompilatore" / "Interprete" */
    int slot;                /* slot degli stati 0..9 (modificabile) */
    int slot_used[10];       /* 1 se lo slot ha uno stato */
    char slot_time[10][24];  /* data dello stato, se nota */
} pause_info_t;

void ui_init(void);
void ui_run(void);                        /* elenco ROM fino all'uscita */
int ui_pause_menu(pause_info_t *info);    /* PAUSE_* */
void ui_message(const char *title, const char *text);   /* aspetta OK */
void ui_busy(const char *text);           /* un solo fotogramma "attendere" */
/* Messaggio breve sopra al gioco, disegnato nel fotogramma */
void ui_set_toast(const char *text);
const char *ui_toast_text(uint64_t now_ms);

#ifdef __cplusplus
}
#endif

#endif
