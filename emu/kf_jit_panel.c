/* Browser ABI for the interpreter plus the Wasm block JIT.
 * Names match the Unicorn panel core so emu/web can load either module.
 */

#include "kf_image.h"
#include "kf_interp.h"

#include <stdint.h>

KfInterp *kf_create(void) { return kfi_create(); }
void kf_destroy(KfInterp *m) { kfi_destroy(m); }
int kf_load(KfInterp *m, const uint8_t *data, int len)
{
    return kfi_load(m, data, (size_t)len);
}
void kf_turn_knob(KfInterp *m, int index, int counts) { kfi_turn_knob(m, index, counts); }
/* Whether the firmware has restarted into the bootloader, to wait for new firmware. */
int kf_update_mode(KfInterp *m)
{
    uint32_t status = 0;
    kfi_mem_read(m, KF_BOOT_STATUS_ADDR, &status, sizeof(status));
    return status == KF_BOOT_WAIT;
}
int kf_move_pot(KfInterp *m, int index, float from, float to) { return kfi_move_pot(m, index, from, to); }
void kf_press_knob(KfInterp *m, int index, int pressed) { kfi_press_knob(m, index, pressed); }
void kf_set_button(KfInterp *m, int index, int pressed) { kfi_set_button(m, index, pressed); }
void kf_set_footswitch(KfInterp *m, int index, int pressed) { kfi_set_footswitch(m, index, pressed); }
void kf_set_sidechain(KfInterp *m, const float *samples, int frames)
{
    kfi_set_sidechain(m, samples, frames);
}
void kf_midi_in(KfInterp *m, const uint8_t *bytes, int count) { kfi_midi_in(m, bytes, count); }
int kf_boot(KfInterp *m) { return kfi_boot(m); }
int kf_run_audio_block(KfInterp *m, const float *in_lr, float *out_lr, int frames)
{
    return kfi_run_audio_block(m, in_lr, out_lr, frames);
}
int kf_run_idle(KfInterp *m, int usec) { return kfi_run_idle(m, usec); }
const uint16_t *kf_framebuffer(KfInterp *m) { return kfi_framebuffer(m); }
void kf_leds(KfInterp *m, uint8_t *rgb, int nbytes) { kfi_leds(m, rgb, nbytes); }
int kf_effect_index(KfInterp *m) { return kfi_effect_index(m); }
int kf_audio_callbacks(KfInterp *m) { return kfi_audio_callbacks(m); }
int kf_spi1_bytes(KfInterp *m) { return kfi_spi1_bytes(m); }
int kf_fb_nonzero(KfInterp *m) { return kfi_fb_nonzero(m); }
uint32_t kf_pc(KfInterp *m) { return kfi_pc(m); }
const char *kf_stop_reason(KfInterp *m) { return kfi_stop_reason(m); }
