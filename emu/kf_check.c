/* Fast stock-firmware checks for the native Kickflasher emulator.
 *
 * Reuses kf_boot and the same settled-framebuffer hash as kf_jit_boot.
 * One process: boot, Drive hash, 220 Hz tone, Next FX, knob sweep.
 */

#include "kf_emu.h"
#include "kf_image.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DRIVE_HASH KF_DRIVE_HASH
#define TONE_HZ 220.f
#define TONE_BLOCKS 300
#define TONE_SKIP_FRAMES 960
#define NEXT_FX_IDLE_STEPS 250

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static uint32_t fb_hash(KfMachine *m)
{
    const uint16_t *fb = kf_framebuffer(m);
    uint32_t hash = 2166136261u;
    if (!fb)
        return 0;
    for (int i = 0; i < KF_FB_PIXELS; i++) {
        hash ^= fb[i];
        hash *= 16777619u;
    }
    return hash;
}

static int settle_drive(KfMachine *m)
{
    for (int i = 0; i < 400; i++) {
        if (kf_fb_nonzero(m) == KF_FB_PIXELS && fb_hash(m) == DRIVE_HASH)
            return 0;
        if (kf_run_slice(m, 80000) != 0)
            return -1;
    }
    return kf_fb_nonzero(m) == KF_FB_PIXELS ? 0 : -1;
}

static int fail(const char *name, const char *detail)
{
    printf("FAIL %s: %s\n", name, detail);
    return 1;
}

static double goertzel(const float *sig, int n, float freq)
{
    double w = 2.0 * 3.141592653589793 * (double)freq / (double)KF_SAMPLE_RATE;
    double coeff = 2.0 * cos(w);
    double s1 = 0.0, s2 = 0.0;
    for (int i = 0; i < n; i++) {
        double s0 = (double)sig[i] + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return s1 * s1 + s2 * s2 - coeff * s1 * s2;
}

/* Both rings show the color of the effect. */
static int check_rings(KfMachine *m, const char *effect, int r, int g, int b)
{
    uint8_t rgb[KF_RING_COUNT * 3] = {0};
    const uint8_t want[KF_RING_COUNT * 3] = {
        (uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)r, (uint8_t)g, (uint8_t)b};
    for (int i = 0; i < 100; i++) {
        kf_leds(m, rgb, sizeof(rgb));
        if (memcmp(rgb, want, sizeof(rgb)) == 0) {
            printf("PASS rings %s=%d,%d,%d\n", effect, r, g, b);
            return 0;
        }
        if (kf_run_slice(m, 80000) != 0)
            break;
    }
    char buf[120];
    snprintf(buf, sizeof(buf), "%s shows %d,%d,%d and %d,%d,%d, expected %d,%d,%d", effect,
             rgb[0], rgb[1], rgb[2], rgb[3], rgb[4], rgb[5], r, g, b);
    return fail("rings", buf);
}

static int check_boot_and_drive(KfMachine *m)
{
    double t0 = now_sec();
    if (kf_boot(m) != 0) {
        char buf[160];
        snprintf(buf, sizeof(buf), "%s pc=0x%08x audio=%d spi1=%d fb=%d",
                 kf_stop_reason(m) ? kf_stop_reason(m) : "unknown",
                 kf_pc(m), kf_audio_callbacks(m), kf_spi1_bytes(m), kf_fb_nonzero(m));
        return fail("boot", buf);
    }
    if (kf_audio_callbacks(m) < 8 || kf_fb_nonzero(m) < 1000 || kf_spi1_bytes(m) < 153600)
        return fail("boot", "stock firmware did not reach audio and a drawn screen");
    if (kf_effect_index(m) != 0)
        return fail("boot", "stock firmware did not start on Drive");
    if (settle_drive(m) != 0)
        return fail("drive", kf_stop_reason(m) ? kf_stop_reason(m) : "screen did not settle");

    uint32_t hash = fb_hash(m);
    printf("PASS boot audio=%d fb=%d spi1=%d effect=%d sec=%.3f\n",
           kf_audio_callbacks(m), kf_fb_nonzero(m), kf_spi1_bytes(m),
           kf_effect_index(m), now_sec() - t0);
    if (hash != DRIVE_HASH) {
        char buf[80];
        snprintf(buf, sizeof(buf), "settled hash %08x, expected %08x", hash, DRIVE_HASH);
        return fail("drive", buf);
    }
    printf("PASS drive hash=%08x\n", hash);
    return check_rings(m, "drive", 180, 70, 10);
}

static int check_tone(KfMachine *m)
{
    float in[KF_AUDIO_FRAMES * 2];
    float out[KF_AUDIO_FRAMES * 2];
    int frames = TONE_BLOCKS * KF_AUDIO_FRAMES;
    float *left = calloc((size_t)frames, sizeof(float));
    double phase = 0.0;
    double t0 = now_sec();
    int start = kf_audio_callbacks(m);

    if (!left)
        return fail("tone", "out of memory");
    if (kf_effect_index(m) != 0) {
        free(left);
        return fail("tone", "expected Drive before the 220 Hz check");
    }

    for (int i = 0; i < TONE_BLOCKS; i++) {
        for (int f = 0; f < KF_AUDIO_FRAMES; f++) {
            float s = 0.2f * sinf((float)phase);
            in[f * 2] = s;
            in[f * 2 + 1] = s;
            phase += 2.0 * 3.141592653589793 * TONE_HZ / KF_SAMPLE_RATE;
        }
        if (kf_run_audio_block(m, in, out, KF_AUDIO_FRAMES) != 0) {
            free(left);
            return fail("tone", kf_stop_reason(m) ? kf_stop_reason(m) : "audio block failed");
        }
        for (int f = 0; f < KF_AUDIO_FRAMES; f++)
            left[i * KF_AUDIO_FRAMES + f] = out[f * 2];
    }

    if (kf_audio_callbacks(m) <= start) {
        free(left);
        return fail("tone", "emulator stopped producing audio callbacks");
    }

    int n = frames - TONE_SKIP_FRAMES;
    const float *x = left + TONE_SKIP_FRAMES;
    double sumsq = 0.0;
    float peak = 0.f;
    for (int i = 0; i < n; i++) {
        float v = x[i];
        if (!isfinite(v)) {
            free(left);
            return fail("tone", "output contained NaN or Inf");
        }
        sumsq += (double)v * (double)v;
        if (fabsf(v) > peak)
            peak = fabsf(v);
    }
    double rms = sqrt(sumsq / (double)n);
    if (rms < 0.02 || peak < 0.04) {
        char buf[80];
        snprintf(buf, sizeof(buf), "near silence rms=%.4f peak=%.4f", rms, peak);
        free(left);
        return fail("tone", buf);
    }

    int best_hz = 0;
    double best = -1.0;
    for (int hz = 180; hz <= 260; hz++) {
        double p = goertzel(x, n, (float)hz);
        if (p > best) {
            best = p;
            best_hz = hz;
        }
    }
    double p220 = goertzel(x, n, 220.f);
    double p110 = goertzel(x, n, 110.f);
    free(left);

    if (best_hz < 210 || best_hz > 230 || p220 < p110 * 8.0) {
        char buf[120];
        snprintf(buf, sizeof(buf), "peak %d Hz rms=%.4f, expected near 220 Hz", best_hz, rms);
        return fail("tone", buf);
    }
    printf("PASS tone hz=%d rms=%.4f peak=%.4f sec=%.3f\n", best_hz, rms, peak, now_sec() - t0);
    return 0;
}

static int check_next_fx(KfMachine *m)
{
    double t0 = now_sec();
    kf_set_button(m, 1, 1);
    for (int i = 0; i < NEXT_FX_IDLE_STEPS; i++) {
        if (kf_run_idle(m, 20000) != 0) {
            kf_set_button(m, 1, 0);
            return fail("next-fx", kf_stop_reason(m) ? kf_stop_reason(m) : "emulator stopped");
        }
        if (kf_effect_index(m) == 1)
            break;
    }
    kf_set_button(m, 1, 0);
    if (kf_run_idle(m, 40000) != 0)
        return fail("next-fx", kf_stop_reason(m) ? kf_stop_reason(m) : "emulator stopped after release");
    if (kf_effect_index(m) != 1) {
        char buf[80];
        snprintf(buf, sizeof(buf), "effect_index=%d, expected Tremolo", kf_effect_index(m));
        return fail("next-fx", buf);
    }
    printf("PASS next-fx effect=%d hash=%08x sec=%.3f\n",
           kf_effect_index(m), fb_hash(m), now_sec() - t0);
    return check_rings(m, "tremolo", 10, 140, 160);
}

static int pump_audio(KfMachine *m, int blocks)
{
    float in[KF_AUDIO_FRAMES * 2] = {0};
    float out[KF_AUDIO_FRAMES * 2];
    for (int i = 0; i < blocks; i++) {
        if (kf_run_audio_block(m, in, out, KF_AUDIO_FRAMES) != 0)
            return -1;
    }
    return 0;
}

/* The screen after turning all knobs, or 0 if the emulator stopped. */
static uint32_t turn_knobs(KfMachine *m, int counts)
{
    for (int k = 0; k < 4; k++)
        kf_turn_knob(m, k, counts);
    return pump_audio(m, abs(counts) + 150) == 0 ? fb_hash(m) : 0;
}

/* Press all knobs, turn them while they are down, and let go. */
static uint32_t press_knobs(KfMachine *m, int counts)
{
    for (int k = 0; k < 4; k++)
        kf_press_knob(m, k, 1);
    int rc = pump_audio(m, 20);
    for (int k = 0; k < 4; k++)
        kf_turn_knob(m, k, counts);
    rc |= pump_audio(m, abs(counts) + 30);
    for (int k = 0; k < 4; k++)
        kf_press_knob(m, k, 0);
    rc |= pump_audio(m, 350); /* the values glide back, and the screen follows */
    return rc == 0 ? fb_hash(m) : 0;
}

/* From wherever a value is, one small turn moves it. It stops at the ends, and
 * turning back from there works at once. A click returns it to its default, even if
 * the knob moved a little, but not if it was turned. */
static int check_knobs(KfMachine *m)
{
    double t0 = now_sec();
    uint32_t start = fb_hash(m);
    uint32_t nudged = turn_knobs(m, 6);
    uint32_t top = turn_knobs(m, 150);
    uint32_t beyond = turn_knobs(m, 50);
    uint32_t back = turn_knobs(m, -6);
    uint32_t bottom = turn_knobs(m, -150);
    uint32_t clicked = press_knobs(m, 2);
    uint32_t turned = press_knobs(m, -40);
    if (!start || !nudged || !top || !beyond || !back || !bottom || !clicked || !turned)
        return fail("knobs", kf_stop_reason(m) ? kf_stop_reason(m) : "emulator froze");
    if (nudged == start)
        return fail("knobs", "a small turn changed nothing");
    if (top == nudged || bottom == back)
        return fail("knobs", "a long turn changed nothing");
    if (beyond != top)
        return fail("knobs", "values went past their end");
    if (back == top)
        return fail("knobs", "turning back from the end changed nothing");
    if (clicked != start)
        return fail("knobs", "a click did not return the values to their defaults");
    if (turned == start)
        return fail("knobs", "turning a pressed knob changed nothing, or counted as a click");
    printf("PASS knobs hash=%08x->%08x clicked=%08x sec=%.3f\n", start, bottom, clicked, now_sec() - t0);
    return 0;
}

static double ducked_rms(KfMachine *m, float key_level, int blocks)
{
    float in[KF_AUDIO_FRAMES * 2], out[KF_AUDIO_FRAMES * 2], key[KF_AUDIO_FRAMES];
    double phase = 0.0, sumsq = 0.0;
    int counted = 0;
    for (int i = 0; i < blocks; i++) {
        for (int f = 0; f < KF_AUDIO_FRAMES; f++) {
            float s = sinf((float)phase);
            in[f * 2] = in[f * 2 + 1] = 0.2f * s;
            key[f] = key_level * s;
            phase += 2.0 * 3.141592653589793 * TONE_HZ / KF_SAMPLE_RATE;
        }
        kf_set_sidechain(m, key, KF_AUDIO_FRAMES);
        if (kf_run_audio_block(m, in, out, KF_AUDIO_FRAMES) != 0)
            return -1.0;
        for (int f = 0; f < KF_AUDIO_FRAMES && i >= blocks / 2; f++, counted++)
            sumsq += (double)out[f * 2] * out[f * 2];
    }
    kf_set_sidechain(m, NULL, 0);
    return sqrt(sumsq / counted);
}

/* Also checks that a short tap of a button is enough. */
static int check_ducker(KfMachine *m)
{
    double t0 = now_sec();
    for (int effect = 2; effect <= 4; effect++) { /* past Delay and Reverb */
        kf_set_button(m, 1, 1);
        int rc = pump_audio(m, 30);
        kf_set_button(m, 1, 0);
        if (rc != 0 || pump_audio(m, 30) != 0)
            return fail("ducker", "emulator froze");
        if (kf_effect_index(m) != effect)
            return fail("ducker", "a 30 ms tap on Next FX did not reach the next effect");
    }
    double open = ducked_rms(m, 0.f, 200), ducked = ducked_rms(m, 0.5f, 200);
    if (open < 0.12 || open > 0.16 || ducked < 0.0 || ducked > open * 0.5) {
        char buf[80];
        snprintf(buf, sizeof(buf), "rms open=%.4f ducked=%.4f", open, ducked);
        return fail("ducker", buf);
    }
    printf("PASS ducker open=%.4f ducked=%.4f sec=%.3f\n", open, ducked, now_sec() - t0);
    return 0;
}

/* Last check: it resets the pedal into the bootloader. */
static int check_update_mode(KfMachine *m)
{
    double t0 = now_sec();
    uint32_t status = 0;
    kf_set_footswitch(m, 0, 1);
    kf_set_footswitch(m, 1, 1);
    for (int i = 0; i < 1000 && status != KF_BOOT_WAIT; i++) {
        if (kf_run_idle(m, 20000) != 0)
            break;
        kf_mem_read(m, KF_BOOT_STATUS_ADDR, &status, sizeof(status));
    }
    kf_set_footswitch(m, 0, 0);
    kf_set_footswitch(m, 1, 0);
    if (status != KF_BOOT_WAIT)
        return fail("update-mode", "holding both footswitches did not ask for the bootloader");
    printf("PASS update-mode hash=%08x sec=%.3f\n", fb_hash(m), now_sec() - t0);
    return 0;
}

int main(int argc, char **argv)
{
    const char *elf = "firmware/build/Kickflasher.elf";
    int wasm_note = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--elf") && i + 1 < argc)
            elf = argv[++i];
        else if (!strcmp(argv[i], "--wasm-skipped"))
            wasm_note = 1;
        else {
            fprintf(stderr, "usage: %s [--elf file]\n", argv[0]);
            return 2;
        }
    }

    setvbuf(stdout, NULL, _IONBF, 0);
    double t0 = now_sec();
    KfMachine *m = kf_create();
    if (!m) {
        fprintf(stderr, "failed to create machine\n");
        return 1;
    }
    if (kf_load_file(m, elf) != 0) {
        fprintf(stderr, "load failed: %s\n", elf);
        kf_destroy(m);
        return 1;
    }

    int rc = 0;
    rc |= check_boot_and_drive(m);
    if (rc == 0)
        rc |= check_tone(m);
    if (rc == 0)
        rc |= check_next_fx(m);
    if (rc == 0)
        rc |= check_knobs(m);
    if (rc == 0)
        rc |= check_ducker(m);
    if (rc == 0)
        rc |= check_update_mode(m);

    kf_destroy(m);
    if (wasm_note)
        printf("SKIP wasm: browser/Wasm artifacts missing or Node unavailable\n");
    printf("%s total_sec=%.3f\n", rc == 0 ? "PASS" : "FAIL", now_sec() - t0);
    return rc == 0 ? 0 : 1;
}
