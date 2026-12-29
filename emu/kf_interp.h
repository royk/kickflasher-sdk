#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct KfInterp KfInterp;

KfInterp *kfi_create(void);
void kfi_destroy(KfInterp *m);
int kfi_load(KfInterp *m, const uint8_t *data, size_t len);
int kfi_load_file(KfInterp *m, const char *path);
int kfi_step(KfInterp *m, int count);
void kfi_regs(KfInterp *m, uint32_t r[16], uint32_t *xpsr);
void kfi_vfp_regs(KfInterp *m, uint64_t d[16], uint32_t *fpscr);
int kfi_mem_read(KfInterp *m, uint32_t addr, void *dst, int size);
int kfi_boot(KfInterp *m);
void kfi_turn_knob(KfInterp *m, int index, int counts); /* 96 are one turn, clockwise > 0 */
/* Moves a knob that has ends, 0..1. It and the value reach the ends
 * together, wherever they start. Returns 0 on
 * firmware built with an SDK that has no Knob::Emulated. */
int kfi_move_pot(KfInterp *m, int index, float from, float to);
float kfi_knob_value(KfInterp *m, int index); /* on the screen, or -1 likewise */
void kfi_press_knob(KfInterp *m, int index, int pressed);
void kfi_set_button(KfInterp *m, int index, int pressed);
void kfi_set_footswitch(KfInterp *m, int index, int pressed);
void kfi_set_sidechain(KfInterp *m, const float *samples, int frames);
void kfi_midi_in(KfInterp *m, const uint8_t *bytes, int count);
int kfi_run_audio_block(KfInterp *m, const float *in_lr, float *out_lr, int frames);
int kfi_run_idle(KfInterp *m, int usec);
void kfi_leds(KfInterp *m, uint8_t *rgb, int nbytes);
int kfi_run_slice(KfInterp *m, int slice_insns);
uint32_t kfi_pc(KfInterp *m);
const char *kfi_stop_reason(KfInterp *m);
int kfi_audio_callbacks(KfInterp *m);
int kfi_spi1_bytes(KfInterp *m);
int kfi_fb_nonzero(KfInterp *m);
int kfi_effect_index(KfInterp *m);
const uint16_t *kfi_framebuffer(KfInterp *m);
int kfi_service_exc_return(KfInterp *m);
void *kfi_cpu(KfInterp *m);
int kfi_plain_ram(KfInterp *m, int index, uint32_t *base, uint32_t *size, uint8_t **ptr);
int kfi_spi1_txdr(KfInterp *m, uint8_t **reg, int **bytes);
int kfi_spi_fast(KfInterp *m);
