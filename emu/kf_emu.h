#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KF_TFT_W 320
#define KF_TFT_H 240
#define KF_FB_PIXELS (KF_TFT_W * KF_TFT_H)
#define KF_RING_COUNT 2
#define KF_AUDIO_FRAMES 48
#define KF_SAMPLE_RATE 48000
#define KF_SIDECHAIN_MAGIC_ADDR 0x30007F00u
#define KF_SIDECHAIN_BUF_ADDR 0x30007F04u
#define KF_SIDECHAIN_MAGIC 0x4B463353u

typedef struct KfMachine KfMachine;

KfMachine *kf_create(void);
void kf_destroy(KfMachine *m);

/* Load a 32-bit ELF or a raw Kickflasher .bin linked at 0x08000000. */
int kf_load(KfMachine *m, const uint8_t *data, size_t len);
int kf_load_file(KfMachine *m, const char *path);

/* Knobs are endless. 96 counts are one turn, clockwise > 0. */
void kf_turn_knob(KfMachine *m, int index, int counts);
void kf_press_knob(KfMachine *m, int index, int pressed);
void kf_set_button(KfMachine *m, int index, int pressed);
void kf_set_footswitch(KfMachine *m, int index, int pressed);
void kf_set_sidechain(KfMachine *m, const float *samples, int frames);
/* Bytes for the MIDI IN jack. They arrive before the next audio block. */
void kf_midi_in(KfMachine *m, const uint8_t *bytes, int count);

/* Run boot firmware until audio+TFT are live, or hw.Init() SPI traffic appears. */
int kf_boot(KfMachine *m);

/*
 * Feed one stereo block of KF_AUDIO_FRAMES frames, run the firmware audio
 * callback, and write the processed block. in_lr / out_lr are interleaved
 * float samples in [-1, 1]. frames must be KF_AUDIO_FRAMES.
 */
int kf_run_audio_block(KfMachine *m, const float *in_lr, float *out_lr, int frames);

/* Keep the main loop, SysTick, and UI moving for roughly usec microseconds. */
int kf_run_idle(KfMachine *m, int usec);

const uint16_t *kf_framebuffer(KfMachine *m);
/* One RGB color per footswitch, left first. */
void kf_leds(KfMachine *m, uint8_t *rgb, int nbytes);

int kf_effect_index(KfMachine *m);
int kf_audio_callbacks(KfMachine *m);
int kf_spi1_bytes(KfMachine *m);
int kf_fb_nonzero(KfMachine *m);
uint32_t kf_pc(KfMachine *m);
const char *kf_stop_reason(KfMachine *m);

/* Slice runner kept so the native core can be compared with kf_emu.py. */
int kf_run_slice(KfMachine *m, int slice_insns);

/* Instruction stepper used to check a replacement CPU against Unicorn. */
int kf_step(KfMachine *m, int count);
void kf_regs(KfMachine *m, uint32_t r[16], uint32_t *xpsr, uint32_t *fpscr);
void kf_vfp_regs(KfMachine *m, uint64_t d[16], uint32_t *fpscr);
int kf_mem_read(KfMachine *m, uint32_t addr, void *dst, int size);

#ifdef __cplusplus
}
#endif
