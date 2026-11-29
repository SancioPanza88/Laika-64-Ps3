/* Sessione di gioco: carica una ROM, fa girare il core di LAIKA 64 e lo collega a video, audio e controller. */
#ifndef LAIKA_EMU_H
#define LAIKA_EMU_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Intestazione di una ROM (letta senza caricarla tutta) */
typedef struct {
    char name[24];     /* nome interno */
    char code[8];      /* codice gioco, es. NSME */
    int region;        /* carattere regione */
    int pal;
    uint32_t crc1;
    int order;         /* 0 z64, 1 v64, 2 n64, -1 sconosciuto */
} rom_header_t;

int emu_read_header(const char *path, rom_header_t *h);

/* Gioca la ROM; ritorna 0 quando si torna all'elenco, -1 con un messaggio in err */
int emu_run(const char *path, char *err, size_t err_len);

/* Stato del ricompilatore per la schermata informazioni */
const char *emu_cpu_status(void);
/* 1 se all'avvio precedente il gioco si è chiuso in modo anomalo con il ricompilatore attivo */
int emu_jit_crashed_last_time(void);
void emu_init(void);
void emu_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
