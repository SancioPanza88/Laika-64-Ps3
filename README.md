# LAIKA 64 PS3

Emulatore **Nintendo 64** per **PlayStation 3**, portato dal core di [LAIKA 64](https://github.com/ErickaguirreD/Laika64)
(emulatore N64 per Xbox 360 di ErickaguirreD). Si installa come pacchetto `.pkg` e compare nell'XMB sotto *Giochi*.

![icona](pkgfiles/ICON0.PNG)

## Cosa c'è

- **CPU N64**: ricompilatore dinamico MIPS → PowerPC (lo stesso di LAIKA 64 per Xbox 360, che ha un processore
  della stessa famiglia del Cell) quando il sistema concede memoria eseguibile; altrimenti interprete, con salto
  automatico dei cicli di attesa.
- **RSP** in HLE (grafica e audio), con ripiego automatico sull'RSP a basso livello per i microcodici sconosciuti.
- **RDP software** (derivato da ParaLLEl-RDP) che può girare sul **secondo thread hardware** del PPU mentre la CPU N64
  va avanti.
- Immagine ingrandita dalla **GPU del PS3** (motore 2D dell'RSX, filtro bilineare o nitido), formato 4:3, 16:9 o
  4:3 a scala intera.
- **Audio** a 48 kHz con controllo dinamico del ritmo (niente scricchiolii quando la velocità oscilla di poco).
- Fino a **4 controller**, levette analogiche, **vibrazione** (Rumble Pak), Controller Pak.
- **Salvataggi** della cartuccia (EEPROM, SRAM, FlashRAM, Controller Pak) scritti in automatico e **10 slot di
  stati** per gioco.
- ROM `.z64`, `.n64`, `.v64`, `.bin`, `.rom` e **`.zip`**, da HDD o da chiavetta USB.
- Interfaccia in italiano e inglese, impostazioni salvate.

## Requisiti

- PS3 con **CFW** o **PS3HEN** (serve per qualunque homebrew).
- Per il **ricompilatore** serve **PS3MAPI**: c'è in PS3HEN e nei CFW con Cobra (es. Evilnat). Senza PS3MAPI
  l'emulatore funziona lo stesso, con l'interprete (molto più lento).

## Installazione

1. Scarica `LAIKA64-PS3.pkg` dalla [pagina delle build](https://github.com/SancioPanza88/Laika-64-Ps3/tree/pkg)
   (o dalle Release).
2. Copialo su una chiavetta USB (FAT32) o in `/dev_hdd0/packages` e installalo da *Package Manager → Install Package Files*.
3. Metti le ROM in una di queste cartelle (vengono cercate anche nelle sottocartelle):

   | HDD | USB |
   |---|---|
   | `/dev_hdd0/ROMS/N64` | `/dev_usb000/ROMS/N64` |
   | `/dev_hdd0/roms/n64` | `/dev_usb000/roms/n64` |
   | `/dev_hdd0/N64` | `/dev_usb000/N64` |
   | `/dev_hdd0/game/LAIK00064/USRDIR/roms` | (e lo stesso su `/dev_usb001` ... `/dev_usb007`) |

Le ROM non sono incluse: usa solo copie dei giochi che possiedi.

## Comandi

| PS3 | Nintendo 64 |
|---|---|
| Levetta sinistra | Levetta analogica |
| Croce / Quadrato | A / B |
| L2 o R2 | Z |
| L1 / R1 | L / R |
| Levetta destra | Tasti C |
| Croce direzionale | Croce direzionale |
| START | START |

Nelle impostazioni (*Comandi*) c'è una seconda mappa che aggiunge i tasti C su Triangolo (su), Cerchio (destra), L3
(sinistra) e R3 (giù).

Scorciatoie in gioco (SELECT non esiste sull'N64, quindi è libero):

- **SELECT** (premuto e rilasciato): menu di pausa — riprendi, salva/carica stato (slot 0-9), riavvia, impostazioni,
  torna all'elenco, esci all'XMB.
- **SELECT + R1 / L1**: salva / carica lo stato nello slot attuale.
- **SELECT + su / giù**: cambia slot.
- **SELECT + R2**: avanti veloce sì/no.
- **SELECT + L2**: mostra la velocità (percentuale e fotogrammi al secondo).

Nell'elenco delle ROM: Croce gioca, Triangolo impostazioni, Quadrato aggiorna l'elenco, START informazioni,
L1/R1 scorrono di una pagina.

## Impostazioni

| Voce | Note |
|---|---|
| CPU | *Ricompilatore se possibile* (predefinito) o *Solo interprete*. |
| Cicli per istruzione | 2 è il valore preciso; 3 e 4 fanno girare meno istruzioni N64 al secondo (più veloce, meno fedele). |
| Salto fotogrammi | Automatico, mai, o fisso (1 su 2, 3, 4). |
| Formato immagine | 4:3, schermo intero, 4:3 a scala intera. |
| Filtro immagine | Morbido (bilineare) o nitido. |
| Uscita video N64 | *Veloce* (predefinito: l'immagine del framebuffer così com'è) o *Completo* (filtri VI dell'N64: anti-aliasing, dither; molto più pesante). |
| Grafica in parallelo | Disegna sul secondo thread del PPU. Se un gioco mostra difetti, prova a disattivarla. |
| Audio, Mostra FPS, Vibrazione, Lingua | |

Se una partita con il ricompilatore si chiude in modo anomalo (crash), all'avvio successivo LAIKA 64 lo nota e usa
l'interprete per quella sessione.

## Dove sono i file

- Salvataggi: `/dev_hdd0/game/LAIK00064/USRDIR/userdata/saves/<nome gioco>/` (`eeprom.bin`, `sram.bin`, `flash.bin`,
  `pak1.bin`: gli stessi file di LAIKA 64 per Xbox 360, quindi si possono spostare tra le due console).
- Stati: `.../userdata/states/<nome gioco>/slotN.st`
- Impostazioni: `.../userdata/settings.ini` — registro dell'ultima sessione: `.../userdata/laika.log` (ogni 10 secondi
  scrive dove va il tempo di un fotogramma: utile per segnalare problemi di velocità).

## Limiti (onestamente)

- Il port è stato **compilato automaticamente e provato su PC** (stesso codice dell'interfaccia e del core, con ROM
  di prova di pubblico dominio), **non su una PS3 vera**. Le prime prove sulla console diranno quanto va.
- Il PS3 ha **un solo core PPU** (due thread hardware), contro i tre core dello Xbox 360, e qui l'RDP è **software**
  (sullo Xbox 360 LAIKA 64 disegna con la GPU). I giochi 2D e quelli leggeri hanno le migliori possibilità; i giochi
  3D pesanti saranno più lenti del tempo reale. Le SPU non sono ancora usate.
- Senza PS3MAPI (niente ricompilatore) la CPU N64 va con l'interprete: molto più lento.
- Non ci sono (rispetto alla versione Xbox 360): gioco online, texture HD, video di anteprima, copertine, temi.

## Compilare

La build ufficiale la fa GitHub Actions (`.github/workflows/build.yml`): a ogni push su `main` crea
`LAIKA64-PS3.pkg` (firmato NPDRM per i CFW/HEN), `LAIKA64-PS3-debug.pkg` ed `EBOOT.BIN`, e li pubblica nel ramo
[`pkg`](https://github.com/SancioPanza88/Laika-64-Ps3/tree/pkg).

In locale, con [PSL1GHT](https://github.com/ps3dev/PSL1GHT) installato:

```sh
export PS3DEV=/usr/local/ps3dev PSL1GHT=$PS3DEV
make pkg JOBS=8
```

Versione di prova su PC Linux (stessa interfaccia e stesso core, senza finestra: i fotogrammi si salvano come immagini
e i tasti arrivano da uno script, vedi `platform/ps3/platform_host.c`):

```sh
make -f tools/host.mk -j8
LAIKA_ROOT=/tmp/prova LAIKA_ROM=/percorso/demo.z64 ./host/laika-host
```

## Licenza e ringraziamenti

GPL-2.0 (vedi `LICENSE`), come LAIKA 64. Il core è di **ErickaguirreD** e dei contributori di LAIKA 64 (già
Harissa64), che a loro volta usano codice di ares, ParaLLEl-RDP, mupen64plus, libdragon e zlib: i dettagli sono in
`THIRD_PARTY.md`. Font Inter (SIL OFL 1.1). Questo progetto non è affiliato a Nintendo né a Sony Interactive
Entertainment.
