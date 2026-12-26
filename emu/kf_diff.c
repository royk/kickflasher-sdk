/* Lockstep the interpreter against the Unicorn oracle from reset. */

#include "kf_emu.h"
#include "kf_interp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void dump_regs(const char *tag, const uint32_t r[16], uint32_t xpsr)
{
    fprintf(stderr, "%s pc=%08x sp=%08x lr=%08x xpsr=%08x\n",
            tag, r[15], r[13], r[14], xpsr);
    for (int i = 0; i < 13; i++)
        fprintf(stderr, "  r%-2d %08x%s", i, r[i], (i % 4) == 3 ? "\n" : "");
    fprintf(stderr, "\n");
}

int main(int argc, char **argv)
{
    const char *image = "firmware/build/Kickflasher.elf";
    int limit = 200000;
    if (argc > 1)
        image = argv[1];
    if (argc > 2)
        limit = atoi(argv[2]);

    KfMachine *oracle = kf_create();
    KfInterp *interp = kfi_create();
    if (!oracle || !interp) {
        fprintf(stderr, "failed to create machines\n");
        return 1;
    }
    if (kf_load_file(oracle, image) != 0 || kfi_load_file(interp, image) != 0) {
        fprintf(stderr, "load failed\n");
        return 1;
    }

    uint32_t prev_pc = 0;
    for (int i = 0; i < limit; i++) {
        uint32_t ur[16], ir[16], ux = 0, ix = 0, uf = 0, iff = 0;
        uint64_t ud[16], id[16];
        kf_regs(oracle, ur, &ux, &uf);
        kfi_regs(interp, ir, &ix);
        kf_vfp_regs(oracle, ud, &uf);
        kfi_vfp_regs(interp, id, &iff);
        int mismatch = 0;
        for (int reg = 0; reg < 16; reg++) {
            if (ur[reg] != ir[reg])
                mismatch = 1;
        }
        if ((ux ^ ix) & 0xF8000000u)
            mismatch = 1;
        for (int reg = 0; reg < 16; reg++) {
            if (ud[reg] != id[reg])
                mismatch = 1;
        }
        if (uf != iff)
            mismatch = 1;
        if (mismatch) {
            uint16_t insn[2] = {0, 0};
            kf_mem_read(oracle, ur[15], insn, 4);
            uint16_t prev[2] = {0, 0};
            uint16_t iprev[2] = {0, 0};
            kf_mem_read(oracle, prev_pc, prev, 4);
            kfi_mem_read(interp, prev_pc, iprev, 4);
            fprintf(stderr, "mismatch before step %d prev_pc=%08x prev=%04x %04x interp_mem=%04x %04x insn=%04x %04x\n",
                    i, prev_pc, prev[0], prev[1], iprev[0], iprev[1], insn[0], insn[1]);
            dump_regs("unicorn", ur, ux);
            dump_regs("interp", ir, ix);
            fprintf(stderr, "unicorn fpscr=%08x interp fpscr=%08x\n", uf, iff);
            for (int reg = 0; reg < 16; reg++) {
                if (ud[reg] != id[reg])
                    fprintf(stderr, "  d%-2d unicorn=%016llx interp=%016llx\n",
                            reg, (unsigned long long)ud[reg], (unsigned long long)id[reg]);
            }
            return 1;
        }
        if (kf_step(oracle, 1) != 0) {
            fprintf(stderr, "unicorn stop at step %d pc=%08x: %s\n",
                    i, kf_pc(oracle), kf_stop_reason(oracle) ? kf_stop_reason(oracle) : "");
            return 1;
        }
        prev_pc = ur[15];
        uint16_t head = 0;
        kf_mem_read(oracle, ur[15], &head, 2);
        int it_block = (head & 0xFF00u) == 0xBF00u && (head & 0xFu) != 0;
        int interp_steps = 1;
        if (it_block) {
            /* Unicorn does not count IT itself; one step covers the IT block. */
            uint32_t mask = head & 0xFu;
            int inside = 1;
            if (mask & 1u)
                inside = 4;
            else if (mask & 2u)
                inside = 3;
            else if (mask & 4u)
                inside = 2;
            interp_steps = 1 + inside;
        }
        if (kfi_step(interp, interp_steps) != 0) {
            fprintf(stderr, "interp stop at step %d pc=%08x: %s\n",
                    i, ur[15], kfi_stop_reason(interp) ? kfi_stop_reason(interp) : "");
            dump_regs("before", ur, ux);
            return 1;
        }
        if ((i + 1) % 50000 == 0)
            fprintf(stderr, "matched %d steps pc=%08x\n", i + 1, kf_pc(oracle));
    }

    uint32_t ur[16], ir[16], ux = 0, ix = 0, uf = 0;
    kf_regs(oracle, ur, &ux, &uf);
    kfi_regs(interp, ir, &ix);
    (void)uf;
    printf("matched %d steps pc=%08x\n", limit, ur[15]);
    kf_destroy(oracle);
    kfi_destroy(interp);
    return 0;
}
