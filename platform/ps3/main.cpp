// LAIKA 64 PS3 - punto di ingresso.
#include "platform.h"
#include "config.h"
#include "emu.h"
#include "ui.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (plat_init() != 0) return 1;
    config_load();
    emu_init();
    ui_init();
    // test su PC: LAIKA_ROM avvia direttamente un gioco
    const char *direct = getenv("LAIKA_ROM");
    if (direct && direct[0]) {
        char err[256];
        if (emu_run(direct, err, sizeof(err)) != 0) fprintf(stderr, "emu_run: %s\n", err);
    } else {
        ui_run();
    }
    config_save();
    emu_shutdown();
    plat_shutdown();
    return 0;
}
