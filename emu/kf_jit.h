#pragma once

#include <stdint.h>

typedef struct KfInterp KfInterp;

/* Run up to count guest instructions, compiling hot Thumb blocks to
 * WebAssembly when the host can instantiate a module. */
int kf_jit_run(KfInterp *m, int count);
int kf_jit_blocks_compiled(void);
int kf_jit_blocks_executed(void);
int kf_jit_block_compiled(uint32_t pc);
int kf_jit_blocks_chained(void);
int kf_jit_interp_insns(void);
int kf_jit_compiled_insns(void);
void kf_jit_reset(void);
void kf_jit_reset_interp_profile(void);
void kf_jit_print_interp_profile(void);
