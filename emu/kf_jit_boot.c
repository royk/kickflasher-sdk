/* Boot stock firmware on the interpreter, with the Wasm JIT when built in.
 *
 * --insn-check [cases per instruction form] [seed] compares the JIT with the
 * interpreter on random instructions instead.
 */

#include "kf_cpu.h"
#include "kf_insn_cases.h"
#include "kf_interp.h"
#include "kf_jit.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

/* A block is translated once it has run 16 times, so each instruction runs this
 * often, with new registers every time. */
#define RUNS 20

static void load_state(KfCpu *cpu, const KfcState *in, uint32_t pc)
{
    memcpy(cpu->r, in->r, sizeof(in->r));
    cpu->r[15] = pc;
    cpu->xpsr = in->nzcv | 0x01000000u;
    cpu->fpscr = in->fpscr;
    memcpy(cpu->d, in->s, sizeof(in->s));
    cpu->fault = 0;
    cpu->fault_msg[0] = 0;
}

static KfcState save_state(const KfCpu *cpu)
{
    KfcState out;
    memcpy(out.r, cpu->r, sizeof(out.r));
    out.nzcv = cpu->xpsr & 0xF0000000u;
    out.fpscr = cpu->fpscr & 0xF0000000u;
    memcpy(out.s, cpu->d, sizeof(out.s));
    return out;
}

static int insn_check(int per, uint32_t seed)
{
    static uint8_t fill[KFC_DATA_SIZE], after[KFC_DATA_SIZE];
    KfcRng rng = {seed ? seed : 1u};
    clock_t started = clock();
    KfInterp *m = kfi_create();
    uint8_t *ram = NULL;
    for (int i = 0; m && i < 16; i++) {
        uint32_t base, size;
        uint8_t *ptr;
        if (kfi_plain_ram(m, i, &base, &size, &ptr) && base == KFC_RAM)
            ram = ptr;
    }
    if (!ram) {
        fprintf(stderr, "no RAM for the instruction check\n");
        return 1;
    }
    KfCpu *cpu = kfi_cpu(m);
    uint8_t *data = ram + (KFC_DATA - KFC_RAM);
    int failures = 0, forms = 0, translated = 0, compared = 0;
    int *bad = calloc((size_t)KFC_TEMPLATES, sizeof(int));
    for (uint32_t i = 0; i < KFC_DATA_SIZE; i++)
        fill[i] = (uint8_t)kfc_rand(&rng);
    for (int n = 0; n < per * KFC_TEMPLATES; n++) {
        /* The translator keeps up to 4096 blocks. */
        uint32_t slot = (uint32_t)n % 4000u;
        if (n && slot == 0)
            kf_jit_reset();
        int form = n % KFC_TEMPLATES;
        uint32_t pc = KFC_CODE + slot * KFC_STRIDE;
        KfcCase c = kfc_case(&rng, form);
        kfc_encode(&c, (uint16_t *)(void *)(ram + (pc - KFC_RAM)));
        for (int run = 0; run < RUNS; run++) {
            KfcState in = kfc_state(&rng, &c), want, got;
            int rc = 0;
            memcpy(data, fill, KFC_DATA_SIZE);
            load_state(cpu, &in, pc);
            if (kf_jit_block_compiled(pc)) {
                for (int k = 0; k < c.count && rc == 0; k++)
                    rc = kf_cpu_step(cpu);
                uint32_t want_pc = cpu->r[15] & ~1u;
                want = save_state(cpu);
                memcpy(after, data, KFC_DATA_SIZE);
                memcpy(data, fill, KFC_DATA_SIZE);
                load_state(cpu, &in, pc);
                int ok = rc == 0 && kf_jit_run(m, c.count) == 0;
                got = save_state(cpu);
                compared++;
                if (!ok && !bad[form])
                    printf("FAIL insn %s: %08x: %s\n", c.t->name, c.insn, cpu->fault_msg);
                if (ok)
                    ok = kfc_agree(&c, &in, "jit", "interpreter", &got, cpu->r[15] & ~1u, &want, want_pc,
                                   memcmp(data, after, KFC_DATA_SIZE) == 0, bad[form] > 0);
                if (!ok) {
                    forms += !bad[form];
                    bad[form]++;
                    failures++;
                }
            } else if (kf_jit_run(m, c.count) != 0) {
                /* The interpreter alone; the native check covers its results. */
                break;
            }
        }
        translated += kf_jit_block_compiled(pc);
    }
    /* Forms the translator leaves to the interpreter are not compared. */
    int ok = failures == 0 && translated > per * KFC_TEMPLATES / 2;
    printf("%s insn jit=interpreter cases=%d translated=%d/%d", ok ? "PASS" : "FAIL", compared, translated,
           per * KFC_TEMPLATES);
    if (failures)
        printf(" wrong=%d in %d forms", failures, forms);
    printf(" seed=%u sec=%.3f\n", seed, (double)(clock() - started) / CLOCKS_PER_SEC);
    free(bad);
    kfi_destroy(m);
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    const char *image = "firmware/build/Kickflasher.elf";
    if (argc > 1 && strcmp(argv[1], "--insn-check") == 0)
        return insn_check(argc > 2 ? atoi(argv[2]) : 60, argc > 3 ? (uint32_t)strtoul(argv[3], NULL, 0) : 1u);
    if (argc > 1)
        image = argv[1];
    KfInterp *m = kfi_create();
    if (!m || kfi_load_file(m, image) != 0) {
        fprintf(stderr, "load failed\n");
        return 1;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("loaded\n");
    clock_t started = clock();
    for (int i = 0; i < 4000; i++) {
        if (kfi_run_slice(m, 80000) != 0) {
            fprintf(stderr, "boot failed: %s pc=0x%08x audio=%d spi1=%d fb=%d compiled=%d executed=%d\n",
                    kfi_stop_reason(m) ? kfi_stop_reason(m) : "", kfi_pc(m),
                    kfi_audio_callbacks(m), kfi_spi1_bytes(m), kfi_fb_nonzero(m),
                    kf_jit_blocks_compiled(), kf_jit_blocks_executed());
            return 1;
        }
        if (i < 5 || i % 50 == 0)
            printf("slice=%d pc=%08x audio=%d spi=%d fb=%d compiled=%d executed=%d\n",
                   i, kfi_pc(m), kfi_audio_callbacks(m), kfi_spi1_bytes(m), kfi_fb_nonzero(m),
                   kf_jit_blocks_compiled(), kf_jit_blocks_executed());
        if (kfi_audio_callbacks(m) >= 8 && kfi_spi1_bytes(m) > 200000 && kfi_fb_nonzero(m) > 1000)
            break;
    }
    if (kfi_fb_nonzero(m) < 1000) {
        fprintf(stderr, "boot failed: no frame pc=0x%08x\n", kfi_pc(m));
        return 1;
    }
    for (int i = 0; i < 400; i++) {
        uint32_t pc = kfi_pc(m);
        if (pc >= 0x080082b8u && pc <= 0x080082e2u && kfi_fb_nonzero(m) == 76800)
            break;
        if (kfi_run_slice(m, 80000) != 0) {
            fprintf(stderr, "settle failed: %s\n", kfi_stop_reason(m));
            return 1;
        }
    }
    const uint16_t *fb = kfi_framebuffer(m);
    uint32_t hash = 2166136261u;
    for (int i = 0; i < 76800; i++) {
        hash ^= fb[i];
        hash *= 16777619u;
    }
    printf("audio=%d fb=%d effect=%d spi1=%d pc=0x%08x hash=%08x compiled=%d executed=%d ms=%d\n",
           kfi_audio_callbacks(m), kfi_fb_nonzero(m), kfi_effect_index(m),
           kfi_spi1_bytes(m), kfi_pc(m), hash, kf_jit_blocks_compiled(), kf_jit_blocks_executed(),
           (int)((clock() - started) * 1000 / CLOCKS_PER_SEC));
    printf("chained=%d\n", kf_jit_blocks_chained());
    printf("hot fill=%d update=%d spi=%d delay=%d memcpy=%d\n",
           kf_jit_block_compiled(0x08001896u), kf_jit_block_compiled(0x08001c12u),
           kf_jit_block_compiled(0x0801105eu), kf_jit_block_compiled(0x080082d8u),
           kf_jit_block_compiled(0x08018592u));
    clock_t frame_started = clock();
    int spi_before = kfi_spi1_bytes(m);
    int jit_before = kf_jit_compiled_insns();
    int interp_before = kf_jit_interp_insns();
    kf_jit_reset_interp_profile();
    for (int i = 0; i < 400; i++) {
        if (kfi_run_slice(m, 12000) != 0) {
            fprintf(stderr, "frame failed\n");
            return 1;
        }
        if (kfi_spi1_bytes(m) >= spi_before + 153600)
            break;
    }
    printf("frame_ms=%d spi_delta=%d compiled=%d jit_insns=%d interp_insns=%d\n",
           (int)((clock() - frame_started) * 1000 / CLOCKS_PER_SEC),
           kfi_spi1_bytes(m) - spi_before, kf_jit_blocks_compiled(),
           kf_jit_compiled_insns() - jit_before, kf_jit_interp_insns() - interp_before);
    kf_jit_print_interp_profile();
    kfi_destroy(m);
    return kfi_fb_nonzero(m) == 76800 ? 0 : 1;
}
