/* Boot stock firmware on the interpreter, with the Wasm JIT when built in. */

#include "kf_interp.h"
#include "kf_jit.h"

#include <stdio.h>
#include <time.h>

int main(int argc, char **argv)
{
    const char *image = "firmware/build/Kickflasher.elf";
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
