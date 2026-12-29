#include "kf_emu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    int sample_rate;
    int channels;
    int frames;
    float *samples; /* interleaved stereo */
} WavBuffer;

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

static unsigned read_u16(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static unsigned read_u32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16)
           | ((unsigned)p[3] << 24);
}

static int load_wav(const char *path, WavBuffer *out)
{
    FILE *fp = fopen(path, "rb");
    unsigned char hdr[12];
    int got_fmt = 0, got_data = 0;
    int audio_format = 0, channels = 0, sample_rate = 0, bits = 0;
    unsigned data_bytes = 0;
    long data_pos = 0;

    memset(out, 0, sizeof(*out));
    if (!fp)
        return -1;
    if (fread(hdr, 1, 12, fp) != 12 || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVE", 4)) {
        fclose(fp);
        return -1;
    }
    while (!got_data) {
        unsigned char ch[8];
        unsigned size;
        if (fread(ch, 1, 8, fp) != 8)
            break;
        size = read_u32(ch + 4);
        if (!memcmp(ch, "fmt ", 4)) {
            unsigned char fmt[16];
            if (size < 16 || fread(fmt, 1, 16, fp) != 16) {
                fclose(fp);
                return -1;
            }
            audio_format = (int)read_u16(fmt);
            channels = (int)read_u16(fmt + 2);
            sample_rate = (int)read_u32(fmt + 4);
            bits = (int)read_u16(fmt + 14);
            if (size > 16)
                fseek(fp, (long)(size - 16), SEEK_CUR);
            got_fmt = 1;
        } else if (!memcmp(ch, "data", 4)) {
            data_pos = ftell(fp);
            data_bytes = size;
            got_data = 1;
            break;
        } else {
            fseek(fp, (long)size, SEEK_CUR);
        }
        if (size & 1)
            fseek(fp, 1, SEEK_CUR);
    }
    if (!got_fmt || !got_data || audio_format != 1 || bits != 16 || channels < 1
        || channels > 2 || sample_rate <= 0) {
        fclose(fp);
        return -1;
    }

    int src_frames = (int)(data_bytes / (unsigned)(channels * 2));
    short *src = malloc((size_t)src_frames * (size_t)channels * sizeof(short));
    if (!src) {
        fclose(fp);
        return -1;
    }
    fseek(fp, data_pos, SEEK_SET);
    if (fread(src, sizeof(short), (size_t)src_frames * (size_t)channels, fp)
        != (size_t)src_frames * (size_t)channels) {
        free(src);
        fclose(fp);
        return -1;
    }
    fclose(fp);

    int dst_frames = (int)((long long)src_frames * KF_SAMPLE_RATE / sample_rate);
    if (dst_frames < 1)
        dst_frames = 1;
    out->samples = calloc((size_t)dst_frames * 2u, sizeof(float));
    if (!out->samples) {
        free(src);
        return -1;
    }
    for (int i = 0; i < dst_frames; i++) {
        double src_pos = (double)i * sample_rate / KF_SAMPLE_RATE;
        int i0 = (int)src_pos;
        int i1 = i0 + 1 < src_frames ? i0 + 1 : src_frames - 1;
        double frac = src_pos - i0;
        float l0, r0, l1, r1;
        if (channels == 1) {
            l0 = r0 = src[i0] / 32768.f;
            l1 = r1 = src[i1] / 32768.f;
        } else {
            l0 = src[i0 * 2] / 32768.f;
            r0 = src[i0 * 2 + 1] / 32768.f;
            l1 = src[i1 * 2] / 32768.f;
            r1 = src[i1 * 2 + 1] / 32768.f;
        }
        out->samples[i * 2] = (float)(l0 + (l1 - l0) * frac);
        out->samples[i * 2 + 1] = (float)(r0 + (r1 - r0) * frac);
    }
    free(src);
    out->sample_rate = KF_SAMPLE_RATE;
    out->channels = 2;
    out->frames = dst_frames;
    return 0;
}

static int write_wav(const char *path, const float *stereo, int frames)
{
    FILE *fp = fopen(path, "wb");
    unsigned data_bytes = (unsigned)frames * 4u;
    unsigned riff_size = 36u + data_bytes;
    unsigned char hdr[44];
    if (!fp)
        return -1;
    memcpy(hdr, "RIFF", 4);
    hdr[4] = (unsigned char)(riff_size);
    hdr[5] = (unsigned char)(riff_size >> 8);
    hdr[6] = (unsigned char)(riff_size >> 16);
    hdr[7] = (unsigned char)(riff_size >> 24);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    hdr[16] = 16;
    hdr[17] = hdr[18] = hdr[19] = 0;
    hdr[20] = 1;
    hdr[21] = 0;
    hdr[22] = 2;
    hdr[23] = 0;
    hdr[24] = (unsigned char)(KF_SAMPLE_RATE);
    hdr[25] = (unsigned char)(KF_SAMPLE_RATE >> 8);
    hdr[26] = (unsigned char)(KF_SAMPLE_RATE >> 16);
    hdr[27] = (unsigned char)(KF_SAMPLE_RATE >> 24);
    unsigned byte_rate = KF_SAMPLE_RATE * 4;
    hdr[28] = (unsigned char)(byte_rate);
    hdr[29] = (unsigned char)(byte_rate >> 8);
    hdr[30] = (unsigned char)(byte_rate >> 16);
    hdr[31] = (unsigned char)(byte_rate >> 24);
    hdr[32] = 4;
    hdr[33] = 0;
    hdr[34] = 16;
    hdr[35] = 0;
    memcpy(hdr + 36, "data", 4);
    hdr[40] = (unsigned char)(data_bytes);
    hdr[41] = (unsigned char)(data_bytes >> 8);
    hdr[42] = (unsigned char)(data_bytes >> 16);
    hdr[43] = (unsigned char)(data_bytes >> 24);
    fwrite(hdr, 1, 44, fp);
    for (int i = 0; i < frames * 2; i++) {
        float x = stereo[i];
        int s;
        if (x > 1.f)
            x = 1.f;
        if (x < -1.f)
            x = -1.f;
        s = (int)lrintf(x * 32767.f);
        unsigned char b[2] = {(unsigned char)(s & 0xff), (unsigned char)((s >> 8) & 0xff)};
        fwrite(b, 1, 2, fp);
    }
    fclose(fp);
    return 0;
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--elf file] [--bin file] [--ppm file] [--bench blocks]\n"
            "          [--host-audio] [--tone hz] [--wav-in file] [--wav-out file]\n"
            "          [--knob n counts] [--press-knob n] [--button n] [--footswitch n]\n"
            "          [--sidechain hz]\n",
            argv0);
}

int main(int argc, char **argv)
{
    const char *image = "firmware/build/Kickflasher.elf";
    const char *ppm = NULL;
    const char *wav_in = NULL;
    const char *wav_out = NULL;
    int bench_blocks = 0;
    int host_audio = 0;
    float tone_hz = 0.f;
    float sidechain_hz = 0.f;
    int knobs[4] = {0, 0, 0, 0};
    int buttons[4] = {0, 0, 0, 0};
    int knobs_down[4] = {0, 0, 0, 0};
    int feet[2] = {0, 0};
    WavBuffer wav = {0};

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
        else if (!strcmp(argv[i], "--tone") && i + 1 < argc) {
            tone_hz = (float)atof(argv[++i]);
            host_audio = 1;
        } else if (!strcmp(argv[i], "--sidechain") && i + 1 < argc) {
            sidechain_hz = (float)atof(argv[++i]);
            host_audio = 1;
        } else if (!strcmp(argv[i], "--wav-in") && i + 1 < argc) {
            wav_in = argv[++i];
            host_audio = 1;
        } else if (!strcmp(argv[i], "--wav-out") && i + 1 < argc) {
            wav_out = argv[++i];
            host_audio = 1;
        } else if (!strcmp(argv[i], "--knob") && i + 2 < argc) {
            int index = atoi(argv[++i]);
            int counts = atoi(argv[++i]);
            if (index < 1 || index > 4) {
                usage(argv[0]);
                return 2;
            }
            knobs[index - 1] = counts;
        } else if (!strcmp(argv[i], "--press-knob") && i + 1 < argc) {
            int index = atoi(argv[++i]);
            if (index < 1 || index > 4) {
                usage(argv[0]);
                return 2;
            }
            knobs_down[index - 1] = 1;
        } else if (!strcmp(argv[i], "--button") && i + 1 < argc) {
            int index = atoi(argv[++i]);
            if (index < 1 || index > 4) {
                usage(argv[0]);
                return 2;
            }
            buttons[index - 1] = 1;
        } else if (!strcmp(argv[i], "--footswitch") && i + 1 < argc) {
            int index = atoi(argv[++i]);
            if (index < 1 || index > 2) {
                usage(argv[0]);
                return 2;
            }
            feet[index - 1] = 1;
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    if (wav_in && load_wav(wav_in, &wav) != 0) {
        fprintf(stderr, "failed to read 16-bit PCM WAV: %s\n", wav_in);
        return 1;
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
    for (int i = 0; i < 4; i++) {
        if (buttons[i])
            kf_set_button(m, i, 1);
        if (knobs_down[i])
            kf_press_knob(m, i, 1);
    }
    for (int i = 0; i < 2; i++) {
        if (feet[i])
            kf_set_footswitch(m, i, 1);
    }

    double t0 = now_sec();
    if (kf_boot(m) != 0) {
        fprintf(stderr, "boot failed: %s pc=0x%08x audio=%d spi1=%d fb=%d\n",
                kf_stop_reason(m) ? kf_stop_reason(m) : "unknown",
                kf_pc(m), kf_audio_callbacks(m), kf_spi1_bytes(m), kf_fb_nonzero(m));
        kf_destroy(m);
        free(wav.samples);
        return 1;
    }
    double t1 = now_sec();

    int most = 0;
    for (int i = 0; i < 4; i++) {
        kf_turn_knob(m, i, knobs[i]);
        if (abs(knobs[i]) > most)
            most = abs(knobs[i]);
    }
    if (most > 0)
        kf_run_idle(m, (most + 400) * 250); /* turn, and draw */

    printf("pc=0x%08x\n", kf_pc(m));
    printf("spi1_bytes=%d\n", kf_spi1_bytes(m));
    printf("framebuffer_nonzero=%d\n", kf_fb_nonzero(m));
    printf("audio_callbacks=%d\n", kf_audio_callbacks(m));
    printf("effect_index=%d\n", kf_effect_index(m));
    printf("boot_sec=%.3f\n", t1 - t0);

    if (ppm)
        write_ppm(ppm, kf_framebuffer(m));

    if (wav_in && bench_blocks <= 0)
        bench_blocks = (wav.frames + KF_AUDIO_FRAMES - 1) / KF_AUDIO_FRAMES;
    if (wav_out && bench_blocks <= 0)
        bench_blocks = 200;
    if (tone_hz > 0.f && bench_blocks <= 0)
        bench_blocks = 200;
    if (sidechain_hz > 0.f && bench_blocks <= 0)
        bench_blocks = 200;

    if (bench_blocks > 0) {
        float in[KF_AUDIO_FRAMES * 2];
        float in3[KF_AUDIO_FRAMES];
        float out[KF_AUDIO_FRAMES * 2];
        float *recorded = NULL;
        int recorded_frames = 0;
        int start = kf_audio_callbacks(m);
        double b0 = now_sec();
        double phase = 0.0;
        double side_phase = 0.0;
        if (wav_out)
            recorded = calloc((size_t)bench_blocks * KF_AUDIO_FRAMES * 2u, sizeof(float));
        if (host_audio) {
            if (kf_audio_callbacks(m) == 0) {
                fprintf(stderr, "firmware did not start audio\n");
                kf_destroy(m);
                free(wav.samples);
                free(recorded);
                return 1;
            }
            for (int i = 0; i < bench_blocks; i++) {
                memset(in, 0, sizeof(in));
                memset(in3, 0, sizeof(in3));
                for (int f = 0; f < KF_AUDIO_FRAMES; f++) {
                    int frame = i * KF_AUDIO_FRAMES + f;
                    if (wav.samples && frame < wav.frames) {
                        in[f * 2] = wav.samples[frame * 2];
                        in[f * 2 + 1] = wav.samples[frame * 2 + 1];
                    } else if (tone_hz > 0.f) {
                        float s = 0.2f * sinf((float)phase);
                        in[f * 2] = s;
                        in[f * 2 + 1] = s;
                        phase += 2.0 * 3.141592653589793 * tone_hz / KF_SAMPLE_RATE;
                    }
                    if (sidechain_hz > 0.f) {
                        in3[f] = 0.2f * sinf((float)side_phase);
                        side_phase += 2.0 * 3.141592653589793 * sidechain_hz / KF_SAMPLE_RATE;
                    }
                }
                kf_set_sidechain(m, in3, KF_AUDIO_FRAMES);
                if (kf_run_audio_block(m, in, out, KF_AUDIO_FRAMES) != 0) {
                    fprintf(stderr, "audio block failed: %s\n", kf_stop_reason(m));
                    kf_destroy(m);
                    free(wav.samples);
                    free(recorded);
                    return 1;
                }
                if (recorded) {
                    memcpy(recorded + recorded_frames * 2, out,
                           sizeof(float) * KF_AUDIO_FRAMES * 2u);
                    recorded_frames += KF_AUDIO_FRAMES;
                }
            }
        } else {
            while (kf_audio_callbacks(m) < start + bench_blocks) {
                if (kf_run_slice(m, 12000) != 0) {
                    fprintf(stderr, "slice failed: %s\n", kf_stop_reason(m));
                    kf_destroy(m);
                    free(wav.samples);
                    free(recorded);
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
        if (wav_out && recorded)
            write_wav(wav_out, recorded, recorded_frames);
        free(recorded);
    } else if (kf_audio_callbacks(m) == 0) {
        /* Keep the UI moving so a post-boot --ppm sees the latest frame. */
        kf_run_idle(m, 20000);
        if (ppm)
            write_ppm(ppm, kf_framebuffer(m));
    }

    kf_destroy(m);
    free(wav.samples);
    return 0;
}
