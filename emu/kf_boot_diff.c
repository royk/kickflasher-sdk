/* Boot the Unicorn oracle and the interpreter, then compare the panel state. */

#include "kf_emu.h"
#include "kf_image.h"
#include "kf_interp.h"

#include <stdio.h>
#include <string.h>

static uint32_t fb_hash(const uint16_t *fb)
{
    uint32_t hash = 2166136261u;
    for (int i = 0; fb && i < KF_FB_PIXELS; i++) {
        hash ^= fb[i];
        hash *= 16777619u;
    }
    return hash;
}

int main(int argc, char **argv)
{
    const char *image = "firmware/build/Kickflasher.elf";
    if (argc > 1)
        image = argv[1];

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
    if (kf_boot(oracle) != 0) {
        fprintf(stderr, "oracle boot failed: %s pc=0x%08x\n",
                kf_stop_reason(oracle) ? kf_stop_reason(oracle) : "", kf_pc(oracle));
        return 1;
    }
    if (kfi_boot(interp) != 0) {
        fprintf(stderr, "interp boot failed: %s pc=0x%08x audio=%d spi1=%d fb=%d\n",
                kfi_stop_reason(interp) ? kfi_stop_reason(interp) : "",
                kfi_pc(interp), kfi_audio_callbacks(interp), kfi_spi1_bytes(interp),
                kfi_fb_nonzero(interp));
        return 1;
    }

    /* Slice length is not a shared clock: Unicorn drops half the remaining
     * instruction budget when a slice hits exception return. Compare the
     * panel only after both machines have drawn the whole Drive screen. */
    for (int i = 0; i < 400; i++) {
        int o_idle = fb_hash(kf_framebuffer(oracle)) == KF_DRIVE_HASH;
        int i_idle = fb_hash(kfi_framebuffer(interp)) == KF_DRIVE_HASH;
        if (o_idle && i_idle)
            break;
        if (!o_idle && kf_run_slice(oracle, 80000) != 0) {
            fprintf(stderr, "oracle settle failed: %s\n", kf_stop_reason(oracle));
            return 1;
        }
        if (!i_idle && kfi_run_slice(interp, 80000) != 0) {
            fprintf(stderr, "interp settle failed: %s\n", kfi_stop_reason(interp));
            return 1;
        }
    }

    const uint16_t *ofb = kf_framebuffer(oracle);
    const uint16_t *ifb = kfi_framebuffer(interp);
    int fb_diff = 0;
    if (!ofb || !ifb) {
        fb_diff = -1;
    } else {
        for (int i = 0; i < KF_FB_PIXELS; i++) {
            if (ofb[i] != ifb[i])
                fb_diff++;
        }
    }

    printf("oracle audio=%d fb=%d effect=%d spi1=%d pc=0x%08x\n",
           kf_audio_callbacks(oracle), kf_fb_nonzero(oracle), kf_effect_index(oracle),
           kf_spi1_bytes(oracle), kf_pc(oracle));
    printf("interp audio=%d fb=%d effect=%d spi1=%d pc=0x%08x\n",
           kfi_audio_callbacks(interp), kfi_fb_nonzero(interp), kfi_effect_index(interp),
           kfi_spi1_bytes(interp), kfi_pc(interp));
    printf("framebuffer_mismatches=%d\n", fb_diff);

    int ok = kf_audio_callbacks(oracle) > 0 && kfi_audio_callbacks(interp) > 0 &&
             kf_fb_nonzero(oracle) == KF_FB_PIXELS &&
             kfi_fb_nonzero(interp) == KF_FB_PIXELS &&
             kf_effect_index(oracle) == kfi_effect_index(interp) &&
             kf_spi1_bytes(oracle) > 153600 && kfi_spi1_bytes(interp) > 153600 &&
             fb_diff == 0;
    kf_destroy(oracle);
    kfi_destroy(interp);
    return ok ? 0 : 1;
}
