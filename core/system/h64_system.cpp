#include "h64_system.h"

#include <stdlib.h>
#include <string.h>

#include "../common/h64_endian.h"
#include "../common/h64_fenv.h"
#include "../common/h64_mem.h"
#include "../common/h64_log.h"
#include "../hle/h64_hle.h"

int h64_system_init(H64System *sys, const u8 *romFile, u32 romSize, const H64Options *opt)
{
    memset(sys, 0, sizeof(*sys));
    if (opt) sys->options = *opt;
    else { sys->options.hleBoot = 1; sys->options.emux = 1; }
    sys->rdram = (u8 *)h64_big_alloc(H64_RDRAM_SIZE);   // large pages on the Xbox 360
    if (!sys->rdram)
        return -1;
    sys->save = (H64SaveMem *)malloc(sizeof(H64SaveMem));
    if (!sys->save || h64_rom_load(&sys->rom, romFile, romSize))
    {
        free(sys->save);
        h64_big_free(sys->rdram);
        sys->save = 0;
        sys->rdram = 0;
        return -1;
    }
    {
        int pak, type = h64_save_type_for_rom(&sys->rom, &pak);
        h64_save_init(sys->save, type, pak);
        H64_INFO("[save] save type: %s%s", h64_save_type_name(type), pak ? ", Controller Pak" : "");
    }
    h64_fenv_init();
    h64_system_reset(sys);
    return 0;
}

void h64_system_free(H64System *sys)
{
    int i;
    for (i = 0; i < 4; i++)
    {
        free(sys->cpuSprite[i].data);
        sys->cpuSprite[i].data = 0;
        sys->cpuSprite[i].bytes = 0;
    }
    h64_rom_free(&sys->rom);
    h64_rdp_free(sys);
    h64_jit_free(sys);
    if (sys->hle) h64_hle_free(sys->hle);
    sys->hle = 0;
    h64_big_free(sys->rdram);
    sys->rdram = 0;
    free(sys->save);
    sys->save = 0;
}

void h64_system_reset(H64System *sys)
{
    memset(sys->rdram, 0, H64_RDRAM_SIZE);
    memset(sys->spMem, 0, sizeof(sys->spMem));
    sys->tvType = h64_rom_tv_type(&sys->rom);
    h64_sched_init(&sys->sched);
    h64_cpu_reset(&sys->cpu);
    h64_pif_reset(sys);
    h64_devices_reset(sys);
    h64_rsp_reset(sys);
    h64_rdp_reset(sys);
    h64_jit_reset(sys);
    if (sys->hle) h64_hle_free(sys->hle);
    sys->hle = h64_hle_create(sys);
    h64_cpu_reschedule_compare(sys);
    if (sys->options.hleBoot)
        h64_hle_boot(sys);
    else
        H64_WARN("[boot] low-level boot (running IPL3) is not available yet; use the HLE boot");
}

static u32 fnv_u64(u32 h, u64 v)
{
    int i;
    for (i = 0; i < 8; i++) { h ^= (u32)(v >> (i * 8)) & 0xFF; h *= 16777619u; }
    return h;
}

void h64_system_state_hash(const H64System *sys, u32 *cpuHash, u32 *ramHash)
{
    u32 h = 2166136261u, i;
    for (i = 0; i < 32; i++) h = fnv_u64(h, sys->cpu.gpr[i]);
    for (i = 0; i < 32; i++) h = fnv_u64(h, sys->cpu.fgr[i]);
    for (i = 0; i < 32; i++) if (i != CP0_RANDOM) h = fnv_u64(h, sys->cpu.cop0[i]);
    h = fnv_u64(h, sys->cpu.hi);
    h = fnv_u64(h, sys->cpu.lo);
    h = fnv_u64(h, sys->cpu.fcr31);
    *cpuHash = h;
    if (!ramHash) return;
    h = 2166136261u;
    for (i = 0; i < H64_RDRAM_SIZE; i++) { h ^= sys->rdram[i]; h *= 16777619u; }
    *ramHash = h;
}

void h64_system_step(H64System *sys)
{
    while (sys->sched.next <= sys->cpu.cycles)
    {
        int ev = h64_sched_pop_due(&sys->sched, sys->cpu.cycles);
        if (ev < 0) break;
        h64_device_event(sys, ev);
    }
    h64_cpu_step(sys);
}

// PS3 port: the interpreter's idle loops. "b ." or "j ." with a nop in its
// delay slot (libultra's idle thread, the test ROMs' end loop) changes nothing
// until an event: interrupts, DMA, the RSP and the VI all come through the
// scheduler, as the recompiler's idle-loop skip relies on (h64_jit.cpp). Its
// iterations up to the next event (or the end of the run) are counted at once:
// the same cycles and instruction count as running them one by one.
static int interp_idle_skip(H64System *sys, u64 end)
{
    H64Cpu *cpu = &sys->cpu;
    u32 pc32 = (u32)cpu->pc, pa, op, sr;
    u64 limit, k, per;
    if (!sys->options.idleSkip || cpu->branchPending || cpu->pc != (u64)(s64)(s32)pc32 || (pc32 >> 30) != 2) return 0;
    if (cpu->nextPc != cpu->pc + 4) return 0;
    pa = pc32 & 0x1FFFFFFFu;
    if (pa + 8 > H64_RDRAM_SIZE) return 0;
    op = h64_load_be32(sys->rdram + pa);
    if (h64_load_be32(sys->rdram + pa + 4) != 0) return 0;
    if (op != 0x1000FFFFu && !((op >> 26) == 2 && ((((pc32 + 4) & 0xF0000000u) | ((op & 0x03FFFFFFu) << 2)) == pc32)))
        return 0;
    sr = (u32)cpu->cop0[CP0_STATUS];
    if ((sr & SR_IE) && !(sr & (SR_EXL | SR_ERL)) && (cpu->cop0[CP0_CAUSE] & sr & SR_IM)) return 0;
    limit = sys->sched.next < end ? sys->sched.next : end;
    if (limit == H64_NEVER || limit <= cpu->cycles) return 0;
    per = 2ull * cpu->cpi;
    k = (limit - cpu->cycles) / per;
    if (!k) return 0;
    cpu->cycles += k * per;
    cpu->instructions += 2 * k;
    return 1;
}

void h64_system_run_cycles(H64System *sys, u64 cycles)
{
    if (sys->jit) { h64_jit_run(sys, cycles); return; }
    u64 end = sys->cpu.cycles + cycles;
    sys->stop = 0;
    while (sys->cpu.cycles < end && !sys->stop)
    {
        while (sys->sched.next <= sys->cpu.cycles)
        {
            int ev = h64_sched_pop_due(&sys->sched, sys->cpu.cycles);
            if (ev < 0) break;
            h64_device_event(sys, ev);
        }
        if (interp_idle_skip(sys, end)) continue;
        h64_cpu_step(sys);
    }
}
