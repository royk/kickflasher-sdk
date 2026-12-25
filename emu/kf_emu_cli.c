#include "kf_emu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void write_ppm(const char *path, const uint16_t *fb)
{
    FILE *fp = fopen(path, "wb");
    if (!fp)
        return;
    fprintf(fp, "P6\n%d %d\n255\n", KF_TFT_W, KF_TFT_H);
    for (int i = 0; i < KF_FB_PIXELS; i++) {
        uint16_t pix = fb[i];
        unsigned char rgb[3] = {
            (unsigned char)(((pix >> 11) & 0x1F) * 255 / 31),
            (unsigned char)(((pix >> 5) & 0x3F) * 255 / 63),
            (unsigned char)((pix & 0x1F) * 255 / 31),
        };
        fwrite(rgb, 1, 3, fp);
    }
    fclose(fp);
}

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
    const char *image = "firmware/build/Kickflasher.elf";
    const char *ppm = NULL;
    int bench_blocks = 0;
    int host_audio = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--elf") && i + 1 < argc)
            image = argv[++i];
        else if (!strcmp(argv[i], "--bin") && i + 1 < argc)
            image = argv[++i];
        else if (!strcmp(argv[i], "--ppm") && i + 1 < argc)
            ppm = argv[++i];
        else if (!strcmp(argv[i], "--bench") && i + 1 < argc)
            bench_blocks = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--host-audio"))
            host_audio = 1;
        else {
            fprintf(stderr, "usage: %s [--elf file] [--bin file] [--ppm file] [--bench blocks] [--host-audio]\n",
                    argv[0]);
            return 2;
        }
    }

    KfMachine *m = kf_create();
    if (!m) {
        fprintf(stderr, "failed to create machine\n");
        return 1;
    }
    if (kf_load_file(m, image) != 0) {
        fprintf(stderr, "load failed: %s\n", kf_stop_reason(m));
        kf_destroy(m);
        return 1;
    }

    double t0 = now_sec();
    if (kf_boot(m) != 0) {
        fprintf(stderr, "boot failed: %s pc=0x%08x audio=%d spi1=%d fb=%d\n",
                kf_stop_reason(m) ? kf_stop_reason(m) : "unknown",
                kf_pc(m), kf_audio_callbacks(m), kf_spi1_bytes(m), kf_fb_nonzero(m));
        kf_destroy(m);
        return 1;
    }
    double t1 = now_sec();

    printf("pc=0x%08x\n", kf_pc(m));
    printf("spi1_bytes=%d\n", kf_spi1_bytes(m));
    printf("framebuffer_nonzero=%d\n", kf_fb_nonzero(m));
    printf("audio_callbacks=%d\n", kf_audio_callbacks(m));
    printf("effect_index=%d\n", kf_effect_index(m));
    printf("boot_sec=%.3f\n", t1 - t0);

    if (ppm)
        write_ppm(ppm, kf_framebuffer(m));

    if (bench_blocks > 0) {
        float in[KF_AUDIO_FRAMES * 2];
        float out[KF_AUDIO_FRAMES * 2];
        memset(in, 0, sizeof(in));
        int start = kf_audio_callbacks(m);
        double b0 = now_sec();
        if (host_audio) {
            for (int i = 0; i < bench_blocks; i++) {
                if (kf_run_audio_block(m, in, out, KF_AUDIO_FRAMES) != 0) {
                    fprintf(stderr, "audio block failed: %s\n", kf_stop_reason(m));
                    kf_destroy(m);
                    return 1;
                }
            }
        } else {
            while (kf_audio_callbacks(m) < start + bench_blocks) {
                if (kf_run_slice(m, 12000) != 0) {
                    fprintf(stderr, "slice failed: %s\n", kf_stop_reason(m));
                    kf_destroy(m);
                    return 1;
                }
            }
        }
        double b1 = now_sec();
        int got = kf_audio_callbacks(m) - start;
        double audio_sec = (double)got * KF_AUDIO_FRAMES / KF_SAMPLE_RATE;
        double wall = b1 - b0;
        printf("bench_callbacks=%d\n", got);
        printf("bench_wall_sec=%.3f\n", wall);
        printf("bench_audio_sec=%.3f\n", audio_sec);
        printf("realtime_factor=%.3f\n", wall > 0 ? audio_sec / wall : 0);
    }

    kf_destroy(m);
    return 0;
}
