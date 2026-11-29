// Temporaneo: verifica che il core di LAIKA 64 si compili e si colleghi con PSL1GHT.
#include "system/h64_system.h"
#include "vi/h64_vi.h"
#include "savestate/h64_state.h"
#include "common/h64_fenv.h"
#include <stdlib.h>
#include <stdio.h>

static volatile int probe = 0;

int main(int argc, char **argv)
{
    h64_fenv_init();
    if (probe) {
        H64System *sys = (H64System *)calloc(1, sizeof(H64System));
        static u8 rom[4096];
        if (h64_system_init(sys, rom, sizeof(rom), 0) == 0) {
            h64_system_run_cycles(sys, 1000);
            static u8 rgb[640 * 576 * 3];
            int w, h;
            h64_vi_render(sys, rgb, 640, 576, &w, &h);
            std::vector<u8> st;
            h64_state_save(sys, &st);
            h64_system_free(sys);
        }
        free(sys);
    }
    return 0;
}
