/* Run random instructions on the interpreter and on Unicorn, and compare.
 *
 *   kf_insn_check [cases per instruction form] [seed]
 */
#include "kf_cpu.h"
#include "kf_insn_cases.h"

#include <stdlib.h>
#include <time.h>
#include <unicorn/unicorn.h>

#define RAM_SIZE 0x80000u
#define BATCH 8192 /* code slots before the code area is reused */

static uint8_t g_interp_ram[RAM_SIZE], g_uc_ram[RAM_SIZE];
static uint8_t g_fill[KFC_DATA_SIZE];

static int ram_read(void *ctx, uint32_t addr, int size, uint32_t *out)
{
    (void)ctx;
    uint32_t at = addr - KFC_RAM;
    if (at > RAM_SIZE - 4u)
        return -1;
    *out = 0;
    memcpy(out, g_interp_ram + at, (size_t)size);
    return 0;
}

static int ram_write(void *ctx, uint32_t addr, int size, uint32_t value)
{
    (void)ctx;
    uint32_t at = addr - KFC_RAM;
    if (at > RAM_SIZE - 4u)
        return -1;
    memcpy(g_interp_ram + at, &value, (size_t)size);
    return 0;
}

#define CODE(ram) ((ram) + (KFC_CODE - KFC_RAM))
#define DATA(ram) ((ram) + (KFC_DATA - KFC_RAM))

static int g_ids[15 + 2 + 32 + 1];
static void *g_ptrs[15 + 2 + 32 + 1];
static struct {
    uint32_t r[15], xpsr, fpscr, s[32], pc;
} g_io;

static void bind_registers(void)
{
    static const int core[15] = {UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R4,
                                 UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7, UC_ARM_REG_R8, UC_ARM_REG_R9,
                                 UC_ARM_REG_R10, UC_ARM_REG_R11, UC_ARM_REG_R12, UC_ARM_REG_SP, UC_ARM_REG_LR};
    int n = 0;
    for (int i = 0; i < 15; i++, n++)
        g_ids[n] = core[i], g_ptrs[n] = &g_io.r[i];
    g_ids[n] = UC_ARM_REG_XPSR, g_ptrs[n++] = &g_io.xpsr;
    g_ids[n] = UC_ARM_REG_FPSCR, g_ptrs[n++] = &g_io.fpscr;
    for (int i = 0; i < 32; i++, n++)
        g_ids[n] = UC_ARM_REG_S0 + i, g_ptrs[n] = &g_io.s[i];
    g_ids[n] = UC_ARM_REG_PC, g_ptrs[n] = &g_io.pc;
}

/* Unicorn's M-profile Cortex-M7 has no double precision, so those cases run on
 * a second machine with every feature, as in kf_emu.c. */
static uc_engine *open_uc(int mode, int model)
{
    uint32_t cpacr = 0x00F00000u, fpexc = 0x40000000u, pc = KFC_CODE;
    uint32_t mode_flags = 0x1FFu; /* system mode, or the first case switches SP and LR banks */
    static const uint8_t vmov[4] = {0xB0, 0xEE, 0x40, 0x0A}; /* vmov.f32 s0, s0 */
    uc_engine *uc;
    if (uc_open(UC_ARCH_ARM, (uc_mode)mode, &uc) != UC_ERR_OK)
        return NULL;
    uc_ctl_set_cpu_model(uc, model);
    if (uc_mem_map_ptr(uc, KFC_RAM, RAM_SIZE, UC_PROT_ALL, g_uc_ram) != UC_ERR_OK)
        return NULL;
    uc_reg_write(uc, UC_ARM_REG_C1_C0_2, &cpacr);
    uc_reg_write(uc, UC_ARM_REG_FPEXC, &fpexc);
    if (!(mode & UC_MODE_MCLASS))
        uc_reg_write(uc, UC_ARM_REG_CPSR, &mode_flags);
    /* The first floating-point instruction resets FPSCR. */
    memcpy(CODE(g_uc_ram), vmov, 4);
    uc_err err = uc_emu_start(uc, pc | 1u, pc + 4u, 0, 0);
    if (err != UC_ERR_OK) {
        fprintf(stderr, "Unicorn: %s\n", uc_strerror(err));
        return NULL;
    }
    return uc;
}

int main(int argc, char **argv)
{
    int per = argc > 1 ? atoi(argv[1]) : 1000;
    uint32_t seed = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 0) : 1u;
    KfcRng rng = {seed ? seed : 1u};
    clock_t started = clock();
    uc_engine *m7 = open_uc(UC_MODE_THUMB | UC_MODE_MCLASS, UC_CPU_ARM_CORTEX_M7);
    uc_engine *full = open_uc(UC_MODE_THUMB, UC_CPU_ARM_MAX);

    if (!m7 || !full) {
        fprintf(stderr, "failed to start Unicorn\n");
        return 1;
    }
    bind_registers();
    for (uint32_t i = 0; i < KFC_DATA_SIZE; i++)
        g_fill[i] = (uint8_t)kfc_rand(&rng);

    KfCpu cpu;
    memset(&cpu, 0, sizeof(cpu));
    cpu.bus.read = ram_read;
    cpu.bus.write = ram_write;

    int failures = 0, forms = 0, cases = 0;
    static KfcCase batch[BATCH];
    int total = per * KFC_TEMPLATES;
    int *bad = calloc((size_t)KFC_TEMPLATES, sizeof(int));
    for (int from = 0; from < total; from += BATCH) {
        int n = total - from < BATCH ? total - from : BATCH;
        for (int i = 0; i < n; i++) {
            batch[i] = kfc_case(&rng, (from + i) % KFC_TEMPLATES);
            kfc_encode(&batch[i], (uint16_t *)(void *)(CODE(g_uc_ram) + (uint32_t)i * KFC_STRIDE));
        }
        memcpy(CODE(g_interp_ram), CODE(g_uc_ram), BATCH * KFC_STRIDE);
        uc_ctl_flush_tb(m7);
        uc_ctl_flush_tb(full);
        for (int i = 0; i < n; i++, cases++) {
            const KfcCase *c = &batch[i];
            uint32_t pc = KFC_CODE + (uint32_t)i * KFC_STRIDE;
            KfcState in = kfc_state(&rng, c), got, want;
            memcpy(DATA(g_interp_ram), g_fill, KFC_DATA_SIZE);
            memcpy(DATA(g_uc_ram), g_fill, KFC_DATA_SIZE);

            memcpy(g_io.r, in.r, sizeof(in.r));
            g_io.xpsr = in.nzcv | 0x01000000u;
            g_io.fpscr = in.fpscr;
            memcpy(g_io.s, in.s, sizeof(in.s));
            uc_engine *uc = c->f64 ? full : m7;
            g_ids[15] = c->f64 ? UC_ARM_REG_CPSR : UC_ARM_REG_XPSR;
            if (c->f64)
                g_io.xpsr = in.nzcv | 0x1FFu;
            uc_reg_write_batch(uc, g_ids, g_ptrs, 49);
            int branch = c->t->flags & KFC_BRANCH;
            uc_err err = uc_emu_start(uc, pc | 1u, branch ? 0xFFFFFFFEu : pc + c->end, 0, branch ? 1 : 0);
            if (err != UC_ERR_OK) {
                if (!bad[(from + i) % KFC_TEMPLATES]++)
                    printf("FAIL insn %s: %08x refused by Unicorn: %s\n", c->t->name, c->insn, uc_strerror(err));
                failures++;
                continue;
            }
            uc_reg_read_batch(uc, g_ids, g_ptrs, 50);
            memcpy(want.r, g_io.r, sizeof(want.r));
            want.nzcv = g_io.xpsr & 0xF0000000u;
            want.fpscr = g_io.fpscr & 0xF0000000u;
            memcpy(want.s, g_io.s, sizeof(want.s));

            memcpy(cpu.r, in.r, sizeof(in.r));
            cpu.r[15] = pc;
            cpu.xpsr = in.nzcv | 0x01000000u;
            cpu.fpscr = in.fpscr;
            memcpy(cpu.d, in.s, sizeof(in.s));
            cpu.fault = 0;
            int rc = 0;
            for (int k = 0; k < c->count && rc == 0; k++)
                rc = kf_cpu_step(&cpu);
            memcpy(got.r, cpu.r, sizeof(got.r));
            got.nzcv = cpu.xpsr & 0xF0000000u;
            got.fpscr = cpu.fpscr & 0xF0000000u;
            memcpy(got.s, cpu.d, sizeof(got.s));

            /* One report per form is enough to start on. */
            int form = (from + i) % KFC_TEMPLATES;
            int same_memory = memcmp(DATA(g_interp_ram), DATA(g_uc_ram), KFC_DATA_SIZE) == 0;
            int ok = rc == 0;
            if (!ok && !bad[form])
                printf("FAIL insn %s: %08x: %s\n", c->t->name, c->insn, cpu.fault_msg);
            if (ok)
                ok = kfc_agree(c, &in, "interpreter", "unicorn", &got, cpu.r[15] & ~1u, &want, g_io.pc & ~1u,
                               same_memory, bad[form] > 0);
            if (!ok) {
                forms += !bad[form];
                bad[form]++;
                failures++;
            }
        }
    }
    printf("%s insn interpreter=unicorn cases=%d forms=%d", failures ? "FAIL" : "PASS", cases, KFC_TEMPLATES);
    if (failures)
        printf(" wrong=%d in %d forms", failures, forms);
    printf(" seed=%u sec=%.3f\n", seed, (double)(clock() - started) / CLOCKS_PER_SEC);
    free(bad);
    uc_close(m7);
    uc_close(full);
    return failures ? 1 : 0;
}
