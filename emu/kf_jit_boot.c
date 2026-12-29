/* Boot stock firmware on the interpreter, with the Wasm JIT when built in.
 *
 * --insn-check [cases per instruction form] [seed] compares the JIT with the
 * interpreter on random instructions instead. --freeze-check image plays the
 * stock Freeze effect, which takes too long on the native emulator, and
 * --sync-check image makes it follow a MIDI clock. --effects-check image plays
 * the Delay and Reverb, individually and in series. --freeze-view-check image
 * compares what the Freeze screen shows with what a freeze plays. --pots-check image
 * turns a knob that has ends.
 */

#include "kf_cpu.h"
#include "kf_image.h"
#include "kf_insn_cases.h"
#include "kf_interp.h"
#include "kf_jit.h"

#include <math.h>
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

static uint32_t fb_hash(KfInterp *m)
{
    const uint16_t *fb = kfi_framebuffer(m);
    uint32_t hash = 2166136261u;
    for (int i = 0; i < 76800; i++) {
        hash ^= fb[i];
        hash *= 16777619u;
    }
    return hash;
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

/* RMS of the output while playing a 220 Hz tone. */
static int played_ms;

static double play(KfInterp *m, float level, int blocks)
{
    played_ms += blocks;
    static double phase;
    float in[96], out[96];
    double sum = 0.0;
    for (int i = 0; i < blocks; i++) {
        for (int f = 0; f < 48; f++) {
            in[f * 2] = in[f * 2 + 1] = level * (float)sin(phase);
            phase = fmod(phase + 2.0 * 3.141592653589793 * 220.0 / 48000.0, 2.0 * 3.141592653589793);
        }
        if (kfi_run_audio_block(m, in, out, 48) != 0)
            return NAN;
        for (int f = 0; f < 48; f++)
            sum += (double)out[f * 2] * out[f * 2];
    }
    return sqrt(sum / (blocks * 48));
}

static float tap_level = 0.2f; /* what is played while pressing */

static void tap(KfInterp *m, void (*set)(KfInterp *, int, int), int index)
{
    set(m, index, 1);
    play(m, tap_level, 40);
    set(m, index, 0);
    play(m, tap_level, 40);
}

/* Press Freeze and stop playing. Returns when the frozen tone starts. */
static int freeze_starts(KfInterp *m)
{
    tap(m, kfi_set_footswitch, 1);
    for (int i = 0; i < 2500; i++)
        if (play(m, 0.f, 1) > 0.05)
            return played_ms;
    return -1;
}

/* At 120 BPM a bar is 2 s: freeze one bar of a tone, stop playing, and it must
 * go on alone. Then let go, and it must end. Freezing waits for the bar line. */
static int freeze_check(const char *image)
{
    clock_t started = clock();
    KfInterp *m = kfi_create();
    if (!m || kfi_load_file(m, image) != 0 || kfi_boot(m) != 0) {
        printf("FAIL freeze: boot failed\n");
        return 1;
    }
    tap(m, kfi_set_button, 0); /* back from Drive to the options */
    tap(m, kfi_set_button, 0); /* and to the last effect */
    int effect = kfi_effect_index(m);
    tap(m, kfi_set_button, 3);
    kfi_turn_knob(m, 0, -200); /* one bar */
    play(m, 0.2f, 300);
    double played = play(m, 0.2f, 2000);
    tap(m, kfi_set_footswitch, 1);
    play(m, 0.2f, 2000);
    double frozen = play(m, 0.f, 500);
    tap(m, kfi_set_footswitch, 1);
    int fading = 0; /* ms between loud and silent: the fade out is one bar */
    for (int i = 0; i < 4500; i++) {
        double rms = play(m, 0.f, 1);
        fading += rms > 0.01 * frozen && rms < 0.8 * frozen;
    }
    double after = play(m, 0.f, 200);
    play(m, 0.2f, 2000);
    int line = freeze_starts(m);
    tap(m, kfi_set_footswitch, 1);
    play(m, 0.f, 4500);
    while ((played_ms - line) % 2000 != 300)
        play(m, 0.2f, 1);
    int pressed = played_ms;
    int next = freeze_starts(m);
    int waited = next - pressed;
    int ok = line > 0 && abs(waited - 1700) < 5 && effect == 5 && played > 0.1 && fabs(frozen / played - 1.0) < 0.05 && after < 0.001 && fading > 1100 && fading < 2000;
    printf("%s freeze effect=%d played=%.4f frozen=%.4f fading=%d after=%.4f waited=%d/1700 sec=%.3f\n", ok ? "PASS" : "FAIL",
           effect, played, frozen, fading, after, waited, (double)(clock() - started) / CLOCKS_PER_SEC);
    kfi_destroy(m);
    return ok ? 0 : 1;
}

static int go_to(KfInterp *m, int screen)
{
    for (int i = 0; i < 7 && kfi_effect_index(m) != screen; i++)
        tap(m, kfi_set_button, 1);
    return kfi_effect_index(m) == screen;
}

/* Play a short tone and stop. Returns what is left 0.2 s later. */
static double tail(KfInterp *m)
{
    play(m, 0.f, 4000);
    play(m, 0.2f, 100);
    play(m, 0.f, 200);
    return play(m, 0.f, 300);
}

/* Stock firmware: 0 Drive, 2 Delay, 3 Reverb, 4 Ducker, 6 Options. Drive is on from
 * the start. Neither it nor the Ducker makes a sound of its own. */
static int effects_check(const char *image)
{
    clock_t started = clock();
    KfInterp *m = kfi_create();
    if (!m || kfi_load_file(m, image) != 0 || kfi_boot(m) != 0) {
        printf("FAIL effects: boot failed\n");
        return 1;
    }
    int moved = go_to(m, 2);
    double delay = tail(m);
    moved &= go_to(m, 3);
    double reverb = tail(m);
    play(m, 0.2f, 300);
    moved &= go_to(m, 0); /* leaving an effect ends it */
    play(m, 0.f, 50);
    double left = play(m, 0.f, 500);

    moved &= go_to(m, 6);
    tap(m, kfi_set_button, 3); /* series */
    moved &= go_to(m, 0);
    double off = tail(m);
    moved &= go_to(m, 2);
    tap(m, kfi_set_footswitch, 0);
    moved &= go_to(m, 0);
    double kept = tail(m);
    moved &= go_to(m, 2);
    tap(m, kfi_set_footswitch, 0);
    moved &= go_to(m, 0);
    double undone = tail(m);
    moved &= go_to(m, 3);
    tap(m, kfi_set_footswitch, 0);
    moved &= go_to(m, 6);
    double series = tail(m);
    tap(m, kfi_set_button, 2); /* individual */
    moved &= go_to(m, 0);
    double single = tail(m);

    int ok = moved && delay > 0.02 && reverb > 0.005 && left < 0.0001 && off < 0.0001 && kept > 0.02 &&
             undone < 0.0001 && series > 0.005 && single < 0.0001;
    printf("%s effects moved=%d delay=%.4f reverb=%.4f left=%.4f | series off=%.4f delay=%.4f undone=%.4f "
           "reverb=%.4f | individual=%.4f sec=%.3f\n",
           ok ? "PASS" : "FAIL", moved, delay, reverb, left, off, kept, undone, series, single,
           (double)(clock() - started) / CLOCKS_PER_SEC);
    kfi_destroy(m);
    return ok ? 0 : 1;
}

/* Pixels of live audio in the moulds of the Freeze screen, which show what a
 * freeze would capture. */
static int in_moulds(KfInterp *m)
{
    const uint16_t *fb = kfi_framebuffer(m);
    const uint16_t cyan = (48 >> 3) << 11 | (196 >> 2) << 5 | 196 >> 3;
    const uint16_t swapped = (uint16_t)(cyan << 8 | cyan >> 8);
    int count = 0;
    for (int y = 50; y < 90; y++)
        for (int x = 104; x < 310; x++)
            count += fb[y * 320 + x] == cyan || fb[y * 320 + x] == swapped;
    return count;
}

/* Freeze four bars, then listen to all of them. */
static double freeze_now(KfInterp *m)
{
    tap(m, kfi_set_footswitch, 1);
    play(m, 0.f, 2200);
    return play(m, 0.f, 8000);
}

/* The picture must show what a freeze would play. Individually, leaving the
 * Freeze screen resets both. In series both go on behind the other screens. */
/* A knob with ends reaches both ends of a value from anywhere, slowly or at once,
 * without jumps, also when another screen has other values. */
static int pots_check(const char *image)
{
    clock_t started = clock();
    KfInterp *m = kfi_create();
    if (!m || kfi_load_file(m, image) != 0 || kfi_boot(m) != 0) {
        printf("FAIL pots: boot failed\n");
        return 1;
    }
    play(m, 0.f, 300);
    float start = kfi_knob_value(m, 0), last = start, step = 0.f;
    int found = 1;
    for (int i = 0; i < 100; i++) { /* from 0.9 to 1 */
        found &= kfi_move_pot(m, 0, 0.9f + i * 0.001f, i == 99 ? 1.f : 0.901f + i * 0.001f);
        play(m, 0.f, 3);
        float value = kfi_knob_value(m, 0);
        if (value < last - 1e-4f)
            found = 0; /* the wrong way */
        step = fmaxf(step, value - last);
        last = value;
    }
    play(m, 0.f, 100);
    float top = kfi_knob_value(m, 0);
    int moved = go_to(m, 1);
    float other = kfi_knob_value(m, 0);
    kfi_move_pot(m, 0, 1.f, 0.5f);
    play(m, 0.f, 100);
    float half = kfi_knob_value(m, 0);
    kfi_move_pot(m, 0, 0.5f, 0.f);
    play(m, 0.f, 100);
    float bottom = kfi_knob_value(m, 0);
    kfi_move_pot(m, 0, 0.f, 0.4f);
    kfi_move_pot(m, 0, 0.4f, 1.f);
    play(m, 0.f, 100);
    float again = kfi_knob_value(m, 0);
    int ok = found && moved && start > 0.f && start < 0.9f && step < 0.05f && top == 1.f && other > 0.f &&
             other < 1.f && fabsf(half - other / 2) < 0.005f && bottom == 0.f && again == 1.f;
    printf("%s pots moved=%d %.3f->%.3f step=%.3f | other screen %.3f->%.3f->%.3f->%.3f sec=%.3f\n",
           ok ? "PASS" : "FAIL", moved, start, top, step, other, half, bottom, again,
           (double)(clock() - started) / CLOCKS_PER_SEC);
    kfi_destroy(m);
    return ok ? 0 : 1;
}

static int freeze_view_check(const char *image)
{
    clock_t started = clock();
    int shown[4];
    double heard[2];
    int moved = 1;
    tap_level = 0.f;
    for (int series = 0; series < 2; series++) {
        KfInterp *m = kfi_create();
        if (!m || kfi_load_file(m, image) != 0 || kfi_boot(m) != 0) {
            printf("FAIL freeze-view: boot failed\n");
            return 1;
        }
        if (series) {
            tap(m, kfi_set_button, 0);
            tap(m, kfi_set_button, 3);
            tap(m, kfi_set_button, 1);
            moved &= kfi_effect_index(m) == 0;
            play(m, 0.2f, 6000); /* on the Drive screen */
        }
        tap(m, kfi_set_button, 0);
        tap(m, kfi_set_button, 0);
        moved &= kfi_effect_index(m) == 5;
        if (!series)
            play(m, 0.2f, 4000);
        play(m, 0.f, 200);
        shown[series * 2] = in_moulds(m);
        tap(m, kfi_set_button, 0);
        play(m, 0.f, 100);
        tap(m, kfi_set_button, 1);
        play(m, 0.f, 300);
        moved &= kfi_effect_index(m) == 5;
        shown[series * 2 + 1] = in_moulds(m);
        heard[series] = freeze_now(m);
        kfi_destroy(m);
    }
    int ok = moved && shown[0] > 500 && shown[1] == 0 && heard[0] < 0.0001 && shown[2] > 500 && shown[3] > 500 &&
             heard[1] > 0.05;
    printf("%s freeze-view moved=%d individual shown=%d back=%d frozen=%.4f | series shown=%d back=%d frozen=%.4f "
           "sec=%.3f\n",
           ok ? "PASS" : "FAIL", moved, shown[0], shown[1], heard[0], shown[2], shown[3], heard[1],
           (double)(clock() - started) / CLOCKS_PER_SEC);
    return ok ? 0 : 1;
}

/* A sender at 100 BPM: a tick every 25 ms, so a bar is 2400 ms. */
static int midi_ms = -1; /* since the start, or -1 for silence */

static double play_with_clock(KfInterp *m, float level, int blocks)
{
    double sum = 0.0;
    for (int i = 0; i < blocks; i++) {
        static const uint8_t tick = 0xF8;
        if (midi_ms >= 0 && midi_ms++ % 25 == 0)
            kfi_midi_in(m, &tick, 1);
        double rms = play(m, level, 1);
        if (isnan(rms)) {
            printf("FAIL midi-sync: no audio %d ms after the start, pc=0x%08x %s\n", midi_ms, kfi_pc(m),
                   kfi_stop_reason(m));
            exit(1);
        }
        sum += rms * rms;
    }
    return sqrt(sum / blocks);
}

static void send(KfInterp *m, uint8_t byte)
{
    kfi_midi_in(m, &byte, 1);
}

static int sync_check(const char *image)
{
    clock_t started = clock();
    KfInterp *m = kfi_create();
    if (!m || kfi_load_file(m, image) != 0 || kfi_boot(m) != 0) {
        printf("FAIL midi-sync: boot failed\n");
        return 1;
    }
    tap(m, kfi_set_button, 0);
    tap(m, kfi_set_button, 0);
    tap(m, kfi_set_button, 3);
    kfi_turn_knob(m, 0, -200); /* one bar */
    play(m, 0.2f, 300);
    play(m, 0.2f, 700);

    send(m, 0xFA); /* start: the next tick is bar 1 */
    midi_ms = 0;
    play_with_clock(m, 0.2f, 2400 * 3 + 500);
    kfi_set_footswitch(m, 1, 1);
    play_with_clock(m, 0.2f, 60);
    kfi_set_footswitch(m, 1, 0);
    while (midi_ms < 2400 * 5 && play_with_clock(m, 0.f, 1) < 0.05) {}
    int frozen_at = midi_ms;
    double frozen = play_with_clock(m, 0.f, 200);
    send(m, 0xFC); /* stop: the loop ends */
    play_with_clock(m, 0.f, 100);
    double stopped = play_with_clock(m, 0.f, 1000);
    send(m, 0xFA); /* and starts again at bar 1 */
    midi_ms = 0;
    play_with_clock(m, 0.f, 50);
    double again = play_with_clock(m, 0.f, 200);
    midi_ms = -1; /* the cable is pulled: it goes on */
    play_with_clock(m, 0.f, 2300);
    double alone = play_with_clock(m, 0.f, 200);

    int ok = abs(frozen_at - 2400 * 4) <= 4 && frozen > 0.1 && stopped < 0.001 && again > 0.1 && alone > 0.1;
    printf("%s midi-sync frozen_at=%d/9600 frozen=%.4f stopped=%.4f again=%.4f alone=%.4f sec=%.3f\n",
           ok ? "PASS" : "FAIL", frozen_at, frozen, stopped, again, alone,
           (double)(clock() - started) / CLOCKS_PER_SEC);
    kfi_destroy(m);
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    const char *image = "firmware/build/Kickflasher.elf";
    if (argc > 1 && strcmp(argv[1], "--insn-check") == 0)
        return insn_check(argc > 2 ? atoi(argv[2]) : 60, argc > 3 ? (uint32_t)strtoul(argv[3], NULL, 0) : 1u);
    if (argc > 1 && strcmp(argv[1], "--freeze-check") == 0)
        return freeze_check(argc > 2 ? argv[2] : image);
    if (argc > 1 && strcmp(argv[1], "--freeze-view-check") == 0)
        return freeze_view_check(argc > 2 ? argv[2] : image);
    if (argc > 1 && strcmp(argv[1], "--pots-check") == 0)
        return pots_check(argc > 2 ? argv[2] : image);
    if (argc > 1 && strcmp(argv[1], "--sync-check") == 0)
        return sync_check(argc > 2 ? argv[2] : image);
    if (argc > 1 && strcmp(argv[1], "--effects-check") == 0)
        return effects_check(argc > 2 ? argv[2] : image);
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
        if (kfi_audio_callbacks(m) >= 8 && kfi_spi1_bytes(m) > 153600 && kfi_fb_nonzero(m) > 1000)
            break;
    }
    if (kfi_fb_nonzero(m) < 1000) {
        fprintf(stderr, "boot failed: no frame pc=0x%08x\n", kfi_pc(m));
        return 1;
    }
    for (int i = 0; i < 400; i++) {
        if (kfi_fb_nonzero(m) == 76800 && fb_hash(m) == KF_DRIVE_HASH)
            break;
        if (kfi_run_slice(m, 80000) != 0) {
            fprintf(stderr, "settle failed: %s\n", kfi_stop_reason(m));
            return 1;
        }
    }
    uint32_t hash = fb_hash(m);
    printf("audio=%d fb=%d effect=%d spi1=%d pc=0x%08x hash=%08x compiled=%d executed=%d ms=%d\n",
           kfi_audio_callbacks(m), kfi_fb_nonzero(m), kfi_effect_index(m),
           kfi_spi1_bytes(m), kfi_pc(m), hash, kf_jit_blocks_compiled(), kf_jit_blocks_executed(),
           (int)((clock() - started) * 1000 / CLOCKS_PER_SEC));
    printf("chained=%d\n", kf_jit_blocks_chained());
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
