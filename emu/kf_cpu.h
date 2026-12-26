#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void *ctx;
    int (*read)(void *ctx, uint32_t addr, int size, uint32_t *out);
    int (*write)(void *ctx, uint32_t addr, int size, uint32_t value);
} KfBus;

typedef struct {
    uint32_t r[16];
    uint32_t xpsr;
    uint32_t primask;
    uint32_t control;
    uint32_t fpscr;
    uint64_t d[16];
    uint32_t exclusive_addr;
    int exclusive_valid;
    uint32_t ge;
    int fault;
    char fault_msg[96];
    KfBus bus;
} KfCpu;

void kf_cpu_reset(KfCpu *cpu, uint32_t sp, uint32_t reset);
int kf_cpu_step(KfCpu *cpu);
uint32_t kf_cpu_pc(const KfCpu *cpu);
int kf_vfp_exec(KfCpu *cpu, uint32_t insn, uint32_t pc);

#ifdef __cplusplus
}
#endif
