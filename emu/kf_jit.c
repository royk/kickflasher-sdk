/* Wasm block JIT for the Kickflasher Thumb interpreter.
 *
 * Hot straight-line blocks are translated to a small Wasm module. Anything
 * the translator does not cover stays on kf_cpu_step. Guest memory always
 * goes through the interpreter bus, because RAM is mapped in host blocks.
 */

#include "kf_jit.h"
#include "kf_cpu.h"
#include "kf_interp.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#define JIT_SLOTS 65536
#define JIT_HOT 16
#define JIT_MAX_INSNS 32
#define OFF_R 0
#define OFF_XPSR ((int)offsetof(KfCpu, xpsr))
#define OFF_FAULT ((int)offsetof(KfCpu, fault))
#define OFF_PC (15 * 4)
#define OFF_FPSCR ((int)offsetof(KfCpu, fpscr))
#define OFF_D ((int)offsetof(KfCpu, d))

enum {
    OP_MOVS = 1,
    OP_ADDS_IMM,
    OP_SUBS_IMM,
    OP_CMP_IMM,
    OP_ADDS_REG,
    OP_SUBS_REG,
    OP_ADD_REG,
    OP_CMP_REG,
    OP_MOV_REG,
    OP_LDR_LIT,
    OP_LDR_IMM,
    OP_STR_IMM,
    OP_LDRB_IMM,
    OP_STRB_IMM,
    OP_STRB_POST,
    OP_B,
    OP_BCOND,
    OP_BX,
    OP_BL,
    OP_NOP,
    OP_SHIFT_IMM,
    OP_LDRH_IMM,
    OP_STRH_IMM,
    OP_ADD_SP,
    OP_UXTH,
    OP_UXTB,
    OP_ANDS,
    OP_ORRS,
    OP_EORS,
    OP_MEM,
    OP_CBZ,
    OP_AND_IMM,
    OP_PUSH,
    OP_POP,
    OP_VFP,
    OP_DP_IMM,
    OP_DP_REG,
    OP_MEM_REG,
    OP_B_WIDE,
    OP_SHIFT_REG,
    OP_IT,
    OP_MOVW,
    OP_ADDW,
    OP_UBFX,
    OP_BFI,
    OP_TST,
    OP_SHIFT_REGS
};

typedef struct {
    uint8_t op;
    uint8_t rd;
    uint8_t rn;
    uint8_t rm;
    uint8_t len;
    uint8_t cond;
    uint8_t itcond;
    uint32_t imm;
    uint32_t pc;
} JitOp;

typedef struct {
    uint32_t pc;
    uint32_t hits;
    int compiled;
    int slot;
    int nops;
    int insns;
    JitOp ops[JIT_MAX_INSNS + 4];
} JitBlock;

static JitBlock g_blocks[JIT_SLOTS];
static int g_compiled;
static int g_executed;
static int g_chained;
static int g_interp_insns;
static int g_jit_insns;
static uint32_t g_ipc_pc[4096];
static uint32_t g_ipc_hits[4096];

static uint32_t bus_fetch16(KfCpu *cpu, uint32_t addr)
{
    uint32_t value = 0;
    if (cpu->bus.read(cpu->bus.ctx, addr, 2, &value) != 0)
        return 0xFFFFFFFFu;
    return value & 0xFFFFu;
}

static int wide16(uint32_t hw1)
{
    return ((hw1 & 0xF800u) == 0xE800u) || ((hw1 & 0xF800u) == 0xF000u) ||
           ((hw1 & 0xF800u) == 0xF800u);
}

static int decode_one(KfCpu *cpu, uint32_t pc, JitOp *op)
{
    uint32_t hw1 = bus_fetch16(cpu, pc);
    if (hw1 == 0xFFFFFFFFu)
        return -1;
    memset(op, 0, sizeof(*op));
    op->pc = pc;
    op->itcond = 0xFF;
    if (wide16(hw1)) {
        uint32_t hw2 = bus_fetch16(cpu, pc + 2u);
        if (hw2 == 0xFFFFFFFFu)
            return -1;
        op->len = 4;
        /* BL: 11110 S imm10 | 11 J1 1 J2 imm11 */
        if ((hw1 & 0xF800u) == 0xF000u && (hw2 & 0xD000u) == 0xD000u) {
            uint32_t s = (hw1 >> 10) & 1u;
            uint32_t j1 = (hw2 >> 13) & 1u;
            uint32_t j2 = (hw2 >> 11) & 1u;
            uint32_t i1 = !(j1 ^ s);
            uint32_t i2 = !(j2 ^ s);
            int32_t imm = (int32_t)((s << 24) | (i1 << 23) | (i2 << 22) |
                                    ((hw1 & 0x3FFu) << 12) | ((hw2 & 0x7FFu) << 1));
            if (s)
                imm |= (int32_t)0xFE000000;
            op->op = OP_BL;
            op->imm = (uint32_t)((int32_t)pc + 4 + imm);
            return 0;
        }
        /* AND/ANDS immediate, including the SPI status poll: ands r8, r3, #2. */
        if ((hw1 & 0xFBE0u) == 0xF000u && (hw2 & 0x8000u) == 0) {
            uint32_t imm12 = ((hw1 & 0x0400u) << 1) | ((hw2 & 0x7000u) >> 4) | (hw2 & 0xFFu);
            uint32_t unrot = imm12 & 0xFFu;
            uint32_t value;
            int carry = 0;
            if ((imm12 >> 10) == 0) {
                switch ((imm12 >> 8) & 3u) {
                case 0: value = unrot; break;
                case 1: value = unrot | (unrot << 16); break;
                case 2: value = (unrot << 8) | (unrot << 24); break;
                default: value = unrot | (unrot << 8) | (unrot << 16) | (unrot << 24); break;
                }
            } else {
                uint32_t rot = imm12 >> 7;
                uint32_t base = 0x80u | (imm12 & 0x7Fu);
                value = (base >> rot) | (base << (32 - rot));
                carry = (int)((value >> 31) & 1u);
            }
            op->op = OP_AND_IMM;
            op->rn = hw1 & 0xF;
            op->rd = (hw2 >> 8) & 0xF;
            op->imm = value;
            op->cond = (uint8_t)(((hw1 >> 4) & 1u) | (carry << 1) | (((imm12 >> 10) != 0) << 2));
            op->len = 4;
            if (op->rn == 15 || (op->rd == 15 && !(op->cond & 1)))
                return 1;
            return 0;
        }
        /* MOVW, MOVT, ADDW, SUBW, UBFX, BFI/BFC. */
        if (((hw1 & 0xFBF0u) == 0xF240u || (hw1 & 0xFBF0u) == 0xF2C0u) && (hw2 & 0x8000u) == 0) {
            int rd = (hw2 >> 8) & 0xF;
            if (rd == 15)
                return 1;
            op->op = OP_MOVW;
            op->rd = (uint8_t)rd;
            op->imm = ((hw1 & 0xFu) << 12) | ((hw1 & 0x0400u) << 1) |
                      ((hw2 & 0x7000u) >> 4) | (hw2 & 0xFFu);
            op->cond = (hw1 & 0x0080u) ? 1 : 0; /* 1 = MOVT */
            op->len = 4;
            return 0;
        }
        if (((hw1 & 0xFBE0u) == 0xF200u || (hw1 & 0xFBE0u) == 0xF2A0u) && (hw2 & 0x8000u) == 0) {
            int rn = hw1 & 0xF;
            int rd = (hw2 >> 8) & 0xF;
            if (rn == 15 || rd == 15)
                return 1;
            op->op = OP_ADDW;
            op->rn = (uint8_t)rn;
            op->rd = (uint8_t)rd;
            op->imm = ((hw1 & 0x0400u) << 1) | ((hw2 & 0x7000u) >> 4) | (hw2 & 0xFFu);
            op->cond = (hw1 & 0x00A0u) ? 1 : 0; /* 1 = SUBW */
            op->len = 4;
            return 0;
        }
        if ((hw1 & 0xFBE0u) == 0xF3C0u && (hw2 & 0x8000u) == 0) {
            int rn = hw1 & 0xF;
            int rd = (hw2 >> 8) & 0xF;
            int lsb = (int)(((hw2 >> 12) & 7u) << 2 | ((hw2 >> 6) & 3u));
            int width = (int)(hw2 & 0x1Fu) + 1;
            if (rn == 15 || rd == 15 || lsb + width > 32)
                return 1;
            op->op = OP_UBFX;
            op->rn = (uint8_t)rn;
            op->rd = (uint8_t)rd;
            op->imm = (uint32_t)lsb;
            op->cond = (uint8_t)width;
            op->len = 4;
            return 0;
        }
        if ((hw1 & 0xFBE0u) == 0xF360u && (hw2 & 0x8000u) == 0) {
            int rn = hw1 & 0xF;
            int rd = (hw2 >> 8) & 0xF;
            int lsb = (int)(((hw2 >> 12) & 7u) << 2 | ((hw2 >> 6) & 3u));
            int msb = (int)(hw2 & 0x1Fu);
            if (rd == 15 || msb < lsb)
                return 1;
            op->op = OP_BFI;
            op->rn = (uint8_t)rn; /* 15 = BFC */
            op->rd = (uint8_t)rd;
            op->imm = (uint32_t)lsb;
            op->cond = (uint8_t)(msb - lsb + 1);
            op->len = 4;
            return 0;
        }
        /* Other Thumb-2 modified immediates used by the audio callback. */
        if ((hw1 & 0xF800u) == 0xF000u && (hw2 & 0x8000u) == 0) {
            int opc = (hw1 >> 5) & 0xF;
            int s = (hw1 >> 4) & 1;
            int rn = hw1 & 0xF;
            int rd = (hw2 >> 8) & 0xF;
            if (opc != 1 && opc != 2 && opc != 3 && opc != 4 && opc != 8 && opc != 13 && opc != 14)
                return 1;
            if (rn == 15 && opc != 2 && opc != 3)
                return 1;
            if (rd == 15 && !(s && (opc == 0 || opc == 8 || opc == 13 || opc == 4 || opc == 2)))
                return 1;
            uint32_t imm12 = ((hw1 & 0x0400u) << 1) | ((hw2 & 0x7000u) >> 4) | (hw2 & 0xFFu);
            uint32_t unrot = imm12 & 0xFFu;
            uint32_t value;
            int carry = 0;
            if ((imm12 >> 10) == 0) {
                switch ((imm12 >> 8) & 3u) {
                case 0: value = unrot; break;
                case 1: value = unrot | (unrot << 16); break;
                case 2: value = (unrot << 8) | (unrot << 24); break;
                default: value = unrot | (unrot << 8) | (unrot << 16) | (unrot << 24); break;
                }
            } else {
                uint32_t rot = imm12 >> 7;
                uint32_t base = 0x80u | (imm12 & 0x7Fu);
                value = (base >> rot) | (base << (32 - rot));
                carry = (int)((value >> 31) & 1u);
            }
            op->op = OP_DP_IMM;
            op->rn = (uint8_t)rn;
            op->rd = (uint8_t)rd;
            op->imm = value;
            op->cond = (uint8_t)(opc | (s << 4) | (carry << 5) | (((imm12 >> 10) != 0) << 6));
            op->len = 4;
            return 0;
        }
        /* Thumb-2 data processing, shifted register. */
        if ((hw1 & 0xFE00u) == 0xEA00u) {
            int opc = (hw1 >> 5) & 0xF;
            int s = (hw1 >> 4) & 1;
            int rn = hw1 & 0xF;
            int rd = (hw2 >> 8) & 0xF;
            int rm = hw2 & 0xF;
            int type = (hw2 >> 4) & 3;
            int amount = (int)((((hw2 >> 12) & 7u) << 2) | ((hw2 >> 6) & 3u));
            if (type != 0 && amount == 0)
                amount = 32;
            if (type == 3 || rm == 15 || rn == 15 && opc != 2)
                return 1;
            if (s && !(rd == 15 && opc == 13))
                return 1;
            if (!s && rd == 15)
                return 1;
            if (opc != 0 && opc != 2 && opc != 4 && opc != 8 && opc != 13)
                return 1;
            op->op = OP_DP_REG;
            op->rn = (uint8_t)rn;
            op->rd = (uint8_t)rd;
            op->rm = (uint8_t)rm;
            op->imm = (uint32_t)amount;
            op->cond = (uint8_t)(opc | (type << 4) | (s << 6));
            op->len = 4;
            return 0;
        }
        /* Wide conditional and unconditional branches. */
        if ((hw1 & 0xF800u) == 0xF000u && (hw2 & 0x8000u) && (hw2 & 0x4000u) == 0) {
            int s = (hw1 >> 10) & 1;
            int j1 = (hw2 >> 13) & 1;
            int j2 = (hw2 >> 11) & 1;
            if ((hw2 & 0x1000u) == 0) {
                int cond = (hw1 >> 6) & 0xF;
                if (cond >= 0xE)
                    return 1;
                int32_t imm = (int32_t)(((s << 20) | (j2 << 19) | (j1 << 18) |
                                         ((hw1 & 0x3Fu) << 12) | ((hw2 & 0x7FFu) << 1)));
                if (s)
                    imm |= (int32_t)0xFFE00000;
                op->op = OP_BCOND;
                op->cond = (uint8_t)cond;
                op->imm = (uint32_t)((int32_t)pc + 4 + imm);
                op->len = 4;
                return 0;
            }
            int i1 = !(j1 ^ s);
            int i2 = !(j2 ^ s);
            int32_t imm = (int32_t)((s << 24) | (i1 << 23) | (i2 << 22) |
                                    ((hw1 & 0x3FFu) << 12) | ((hw2 & 0x7FFu) << 1));
            if (s)
                imm |= (int32_t)0xFE000000;
            op->op = OP_B;
            op->imm = (uint32_t)((int32_t)pc + 4 + imm);
            op->len = 4;
            return 0;
        }
        /* Unsigned Thumb-2 load/store: imm12, or imm8 with pre/post index. */
        if ((hw1 & 0xFE00u) == 0xF800u) {
            int sizebits = (hw1 >> 5) & 3;
            int sign = (hw1 >> 8) & 1;
            int load = (hw1 >> 4) & 1;
            int rn = hw1 & 0xF;
            int rt = (hw2 >> 12) & 0xF;
            if (sign || sizebits == 3 || rn == 15 || rt == 15)
                return 1;
            op->op = OP_MEM;
            op->rn = (uint8_t)rn;
            op->rd = (uint8_t)rt;
            op->len = 4;
            /* cond: load, writeback, preindex, add, size in bits 4-5 */
            op->cond = (uint8_t)((load ? 1 : 0) | (sizebits << 4));
            if (hw1 & 0x0080u) {
                op->imm = hw2 & 0xFFFu;
                op->cond |= 0x0C; /* preindex, add, no writeback */
                return 0;
            }
            if ((hw2 & 0x0800u) == 0) {
                if ((hw2 & 0x0FC0u) != 0 || (hw2 & 0xF) == 15)
                    return 1;
                op->op = OP_MEM_REG;
                op->rm = (uint8_t)(hw2 & 0xF);
                op->imm = (hw2 >> 4) & 3u; /* LSL amount */
                return 0;
            }
            op->imm = hw2 & 0xFFu;
            if (hw2 & 0x0400u)
                op->cond |= 4; /* preindex */
            if (hw2 & 0x0100u)
                op->cond |= 2; /* writeback */
            if (hw2 & 0x0200u)
                op->cond |= 8; /* add */
            if ((op->cond & 4) == 0 && (op->cond & 2) == 0)
                return 1;
            return 0;
        }
        /* Shift by register: lsl.w rd, rn, rm. */
        if ((hw1 & 0xFF90u) == 0xFA00u && (hw2 & 0xF0F0u) == 0xF000u) {
            int s = (hw1 >> 4) & 1;
            int type = (hw1 >> 5) & 3;
            int rn = hw1 & 0xF;
            int rd = (hw2 >> 8) & 0xF;
            int rm = hw2 & 0xF;
            if (s || type == 3 || rn == 15 || rd == 15 || rm == 15)
                return 1;
            op->op = OP_SHIFT_REG;
            op->rn = (uint8_t)rn;
            op->rd = (uint8_t)rd;
            op->rm = (uint8_t)rm;
            op->cond = (uint8_t)type;
            op->len = 4;
            return 0;
        }
        if ((hw1 & 0xEF00u) == 0xEC00u || (hw1 & 0xEF00u) == 0xED00u ||
            (hw1 & 0xEF00u) == 0xEE00u || (hw1 & 0xFF00u) == 0xFE00u) {
            op->op = OP_VFP;
            op->imm = (hw1 << 16) | hw2;
            op->len = 4;
            return 0;
        }
        return 1;
    }

    if ((hw1 & 0xF800u) == 0x0000u || (hw1 & 0xF800u) == 0x0800u ||
        (hw1 & 0xF800u) == 0x1000u) {
        op->op = OP_SHIFT_IMM;
        op->rd = hw1 & 7u;
        op->rm = (hw1 >> 3) & 7u;
        op->imm = (hw1 >> 6) & 0x1Fu;
        op->cond = (hw1 >> 11) & 3u; /* 0 LSL, 1 LSR, 2 ASR */
        op->len = 2;
        if (op->cond == 3)
            return 1;
        return 0;
    }

    op->len = 2;
    if (hw1 == 0xBF00u) {
        op->op = OP_NOP;
        return 0;
    }
    if ((hw1 & 0xFF00u) == 0xBF00u && (hw1 & 0xFu)) {
        int mask = hw1 & 0xF;
        int firstcond = (hw1 >> 4) & 0xF;
        if (firstcond == 0xF)
            return 1;
        op->op = OP_IT;
        op->imm = (uint32_t)((firstcond << 4) | mask);
        op->rd = (uint8_t)((mask & 1) ? 4 : (mask & 2) ? 3 : (mask & 4) ? 2 : 1);
        return 0;
    }
    if ((hw1 & 0xF800u) == 0x2000u) {
        op->op = OP_MOVS;
        op->rd = (hw1 >> 8) & 7u;
        op->imm = hw1 & 0xFF;
        return 0;
    }
    if ((hw1 & 0xF800u) == 0x3000u) {
        op->op = OP_ADDS_IMM;
        op->rd = (hw1 >> 8) & 7u;
        op->imm = hw1 & 0xFF;
        return 0;
    }
    if ((hw1 & 0xF800u) == 0x3800u) {
        op->op = OP_SUBS_IMM;
        op->rd = (hw1 >> 8) & 7u;
        op->imm = hw1 & 0xFF;
        return 0;
    }
    if ((hw1 & 0xF800u) == 0x2800u) {
        op->op = OP_CMP_IMM;
        op->rd = (hw1 >> 8) & 7u;
        op->imm = hw1 & 0xFF;
        return 0;
    }
    if ((hw1 & 0xFE00u) == 0x1800u) {
        op->op = OP_ADDS_REG;
        op->rd = hw1 & 7u;
        op->rn = (hw1 >> 3) & 7u;
        op->rm = (hw1 >> 6) & 7u;
        return 0;
    }
    if ((hw1 & 0xFE00u) == 0x1A00u) {
        op->op = OP_SUBS_REG;
        op->rd = hw1 & 7u;
        op->rn = (hw1 >> 3) & 7u;
        op->rm = (hw1 >> 6) & 7u;
        return 0;
    }
    if ((hw1 & 0xFF00u) == 0x4400u) {
        op->op = OP_ADD_REG;
        op->rd = (hw1 & 7u) | ((hw1 >> 4) & 8u);
        op->rm = (hw1 >> 3) & 0xF;
        return 0;
    }
    if ((hw1 & 0xFF00u) == 0x4500u) {
        op->op = OP_CMP_REG;
        op->rd = (hw1 & 7u) | ((hw1 >> 4) & 8u);
        op->rm = (hw1 >> 3) & 0xF;
        return 0;
    }
    if ((hw1 & 0xFFC0u) == 0x4280u) {
        op->op = OP_CMP_REG;
        op->rd = hw1 & 7u;
        op->rm = (hw1 >> 3) & 7u;
        return 0;
    }
    if ((hw1 & 0xFF00u) == 0x4600u) {
        op->op = OP_MOV_REG;
        op->rd = (hw1 & 7u) | ((hw1 >> 4) & 8u);
        op->rm = (hw1 >> 3) & 0xF;
        return 0;
    }
    if ((hw1 & 0xF800u) == 0x4800u) {
        op->op = OP_LDR_LIT;
        op->rd = (hw1 >> 8) & 7u;
        op->imm = (hw1 & 0xFF) << 2;
        return 0;
    }
    if ((hw1 & 0xF800u) == 0x6800u) {
        op->op = OP_LDR_IMM;
        op->rd = hw1 & 7u;
        op->rn = (hw1 >> 3) & 7u;
        op->imm = ((hw1 >> 6) & 0x1F) << 2;
        return 0;
    }
    if ((hw1 & 0xF800u) == 0x6000u) {
        op->op = OP_STR_IMM;
        op->rd = hw1 & 7u;
        op->rn = (hw1 >> 3) & 7u;
        op->imm = ((hw1 >> 6) & 0x1F) << 2;
        return 0;
    }
    if ((hw1 & 0xF800u) == 0x7800u) {
        op->op = OP_LDRB_IMM;
        op->rd = hw1 & 7u;
        op->rn = (hw1 >> 3) & 7u;
        op->imm = (hw1 >> 6) & 0x1F;
        return 0;
    }
    if ((hw1 & 0xF800u) == 0x7000u) {
        op->op = OP_STRB_IMM;
        op->rd = hw1 & 7u;
        op->rn = (hw1 >> 3) & 7u;
        op->imm = (hw1 >> 6) & 0x1F;
        return 0;
    }
    if ((hw1 & 0xF800u) == 0x8800u) {
        op->op = OP_LDRH_IMM;
        op->rd = hw1 & 7u;
        op->rn = (hw1 >> 3) & 7u;
        op->imm = ((hw1 >> 6) & 0x1F) << 1;
        return 0;
    }
    if ((hw1 & 0xF800u) == 0x8000u) {
        op->op = OP_STRH_IMM;
        op->rd = hw1 & 7u;
        op->rn = (hw1 >> 3) & 7u;
        op->imm = ((hw1 >> 6) & 0x1F) << 1;
        return 0;
    }
    if ((hw1 & 0xF000u) == 0x9000u) {
        op->op = (hw1 & 0x0800u) ? OP_LDR_IMM : OP_STR_IMM;
        op->rd = (hw1 >> 8) & 7u;
        op->rn = 13;
        op->imm = (hw1 & 0xFFu) << 2;
        return 0;
    }
    if ((hw1 & 0xF800u) == 0xA800u) {
        op->op = OP_ADD_SP;
        op->rd = (hw1 >> 8) & 7u;
        op->imm = (hw1 & 0xFF) << 2;
        return 0;
    }
    if ((hw1 & 0xFF00u) == 0xB000u) {
        op->op = OP_ADD_SP;
        op->rd = 13;
        op->imm = (hw1 & 0x7Fu) << 2;
        if (hw1 & 0x80u)
            op->imm = (uint32_t)(-(int32_t)op->imm);
        return 0;
    }
    if ((hw1 & 0xFFC0u) == 0xB280u) {
        op->op = OP_UXTH;
        op->rd = hw1 & 7u;
        op->rm = (hw1 >> 3) & 7u;
        return 0;
    }
    if ((hw1 & 0xFFC0u) == 0xB2C0u) {
        op->op = OP_UXTB;
        op->rd = hw1 & 7u;
        op->rm = (hw1 >> 3) & 7u;
        return 0;
    }
    if ((hw1 & 0xFFC0u) == 0x4000u) {
        op->op = OP_ANDS;
        op->rd = hw1 & 7u;
        op->rm = (hw1 >> 3) & 7u;
        return 0;
    }
    if ((hw1 & 0xFFC0u) == 0x4080u || (hw1 & 0xFFC0u) == 0x40C0u ||
        (hw1 & 0xFFC0u) == 0x4100u) {
        op->op = OP_SHIFT_REGS;
        op->rd = hw1 & 7u;
        op->rm = (hw1 >> 3) & 7u;
        op->cond = (hw1 & 0xFFC0u) == 0x4080u ? 0 : (hw1 & 0xFFC0u) == 0x40C0u ? 1 : 2;
        return 0;
    }
    if ((hw1 & 0xFFC0u) == 0x4200u) {
        op->op = OP_TST;
        op->rd = hw1 & 7u;
        op->rm = (hw1 >> 3) & 7u;
        return 0;
    }
    if ((hw1 & 0xFFC0u) == 0x4040u) {
        op->op = OP_EORS;
        op->rd = hw1 & 7u;
        op->rm = (hw1 >> 3) & 7u;
        return 0;
    }
    if ((hw1 & 0xFFC0u) == 0x4300u) {
        op->op = OP_ORRS;
        op->rd = hw1 & 7u;
        op->rm = (hw1 >> 3) & 7u;
        return 0;
    }
    if ((hw1 & 0xFE00u) == 0xB400u) {
        op->op = OP_PUSH;
        op->imm = hw1 & 0x1FFu; /* r0-r7 plus LR in bit 8 */
        return 0;
    }
    if ((hw1 & 0xFE00u) == 0xBC00u) {
        op->op = OP_POP;
        op->imm = hw1 & 0x1FFu; /* r0-r7 plus PC in bit 8 */
        return 0;
    }
    if ((hw1 & 0xF500u) == 0xB100u) {
        op->op = OP_CBZ;
        op->rn = hw1 & 7u;
        op->cond = (hw1 & 0x0800u) ? 1 : 0; /* 1 = CBNZ */
        op->imm = (uint32_t)(pc + 4u + ((((hw1 & 0xF8u) >> 2) | ((hw1 & 0x0200u) >> 3))));
        return 0;
    }
    if ((hw1 & 0xF000u) == 0xD000u && ((hw1 >> 8) & 0xF) < 0xE) {
        op->op = OP_BCOND;
        op->cond = (hw1 >> 8) & 0xF;
        int32_t imm = (int32_t)(hw1 & 0xFF);
        if (imm & 0x80)
            imm |= ~0xFF;
        op->imm = (uint32_t)((int32_t)pc + 4 + (imm << 1));
        return 0;
    }
    if ((hw1 & 0xF800u) == 0xE000u) {
        op->op = OP_B;
        int32_t imm = (int32_t)(hw1 & 0x7FF);
        if (imm & 0x400)
            imm |= ~0x7FF;
        op->imm = (uint32_t)((int32_t)pc + 4 + (imm << 1));
        return 0;
    }
    if ((hw1 & 0xFF87u) == 0x4700u) {
        op->op = OP_BX;
        op->rm = (hw1 >> 3) & 0xF;
        return 0;
    }
    return 1;
}

static int ends_block(const JitOp *op)
{
    return op->op == OP_B || op->op == OP_BCOND || op->op == OP_BX || op->op == OP_BL ||
           op->op == OP_CBZ || (op->op == OP_POP && (op->imm & 0x100u));
}

static int build_block(KfCpu *cpu, JitBlock *block)
{
    uint32_t pc = block->pc;
    uint32_t itstate = 0;
    int it_left = 0;
    block->nops = 0;
    block->insns = 0;
    for (int i = 0; i < JIT_MAX_INSNS || it_left; i++) {
        if (i >= JIT_MAX_INSNS + 4)
            return -1;
        int rc = decode_one(cpu, pc, &block->ops[i]);
        if (rc != 0)
            return -1;
        if (it_left) {
            if (ends_block(&block->ops[i]) || block->ops[i].op == OP_IT)
                return -1;
            block->ops[i].itcond = (uint8_t)(itstate >> 4);
            if ((itstate & 7u) == 0)
                it_left = 0;
            else {
                itstate = (itstate & 0xE0u) | ((itstate << 1) & 0x1Fu);
                it_left--;
            }
        }
        block->nops++;
        block->insns++;
        pc += block->ops[i].len;
        if (block->ops[i].op == OP_IT) {
            itstate = block->ops[i].imm;
            it_left = block->ops[i].rd;
        }
        if (!it_left && ends_block(&block->ops[i]))
            return 0;
        if (i + 1 >= JIT_MAX_INSNS && !it_left)
            return 0;
    }
    return it_left ? -1 : 0;
}

#ifdef __EMSCRIPTEN__

typedef struct {
    uint32_t base;
    uint32_t size;
    uint32_t ptr;
    int writable;
} PlainRam;

static PlainRam g_plain[16];
static int g_plain_count;
static uint32_t g_spi1_txdr;
static uint32_t g_spi1_bytes;

static void bind_plain(KfInterp *m)
{
    if (g_plain_count)
        return;
    for (int i = 0; i < 16; i++) {
        uint32_t base = 0, size = 0;
        uint8_t *ptr = NULL;
        if (!kfi_plain_ram(m, i, &base, &size, &ptr))
            break;
        g_plain[g_plain_count++] = (PlainRam){base, size, (uint32_t)(uintptr_t)ptr, base != 0x08000000u};
    }
    uint8_t *reg = NULL;
    int *bytes = NULL;
    if (kfi_spi1_txdr(m, &reg, &bytes)) {
        g_spi1_txdr = (uint32_t)(uintptr_t)reg;
        g_spi1_bytes = (uint32_t)(uintptr_t)bytes;
    }
}

typedef struct {
    uint8_t *data;
    int len;
    int cap;
} Buf;

static void bput(Buf *b, uint8_t v)
{
    if (b->len + 1 > b->cap) {
        b->cap = b->cap ? b->cap * 2 : 256;
        b->data = realloc(b->data, (size_t)b->cap);
    }
    b->data[b->len++] = v;
}

static void buleb(Buf *b, uint32_t v)
{
    do {
        uint8_t byte = v & 0x7F;
        v >>= 7;
        if (v)
            byte |= 0x80;
        bput(b, byte);
    } while (v);
}

static void bsleb(Buf *b, int32_t v)
{
    for (;;) {
        uint8_t byte = v & 0x7F;
        v >>= 7;
        int done = (v == 0 && !(byte & 0x40)) || (v == -1 && (byte & 0x40));
        if (!done)
            byte |= 0x80;
        bput(b, byte);
        if (done)
            break;
    }
}

#define LOC_R(reg) (8 + (reg))
#define LOC_XPSR 24

static void emit_get_r(Buf *c, int reg)
{
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)(reg * 4));
}

static void emit_set_r(Buf *c, int reg)
{
    bput(c, 0x21); buleb(c, 2);
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x20); buleb(c, 2);
    bput(c, 0x36); buleb(c, 2); buleb(c, (uint32_t)(reg * 4));
}

static void emit_set_pc(Buf *c, uint32_t pc)
{
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x41); bsleb(c, (int32_t)pc);
    bput(c, 0x36); buleb(c, 2); buleb(c, 15 * 4);
}

static void emit_load_regs(Buf *c)
{
    for (int reg = 0; reg < 16; reg++) {
        bput(c, 0x20); buleb(c, 0);
        bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)(reg * 4));
        bput(c, 0x21); buleb(c, (uint32_t)LOC_R(reg));
    }
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
    bput(c, 0x21); buleb(c, LOC_XPSR);
}

static void emit_store_regs(Buf *c)
{
    for (int reg = 0; reg < 16; reg++) {
        bput(c, 0x20); buleb(c, 0);
        bput(c, 0x20); buleb(c, (uint32_t)LOC_R(reg));
        bput(c, 0x36); buleb(c, 2); buleb(c, (uint32_t)(reg * 4));
    }
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x20); buleb(c, LOC_XPSR);
    bput(c, 0x36); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
}

static void emit_helper_load(Buf *c, int size)
{
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x20); buleb(c, 3);
    bput(c, 0x41); bsleb(c, size);
    bput(c, 0x10); buleb(c, 0);
}

static void emit_helper_store(Buf *c, int size)
{
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x20); buleb(c, 3);
    bput(c, 0x41); bsleb(c, size);
    bput(c, 0x20); buleb(c, 4);
    bput(c, 0x10); buleb(c, 1);
    bput(c, 0x1A);
}

static void emit_plain_addr(Buf *c, const PlainRam *ram, int size)
{
    /* Leave 1 when local addr is wholly inside this plain region. */
    bput(c, 0x20); buleb(c, 3);
    bput(c, 0x41); bsleb(c, (int32_t)ram->base);
    bput(c, 0x6B); /* sub */
    bput(c, 0x22); buleb(c, 7);
    bput(c, 0x41); bsleb(c, (int32_t)(ram->size - (uint32_t)size));
    bput(c, 0x4D); /* le_u */
}

static void emit_plain_ptr(Buf *c, const PlainRam *ram)
{
    bput(c, 0x41); bsleb(c, (int32_t)ram->ptr);
    bput(c, 0x20); buleb(c, 7);
    bput(c, 0x6A);
}

static const PlainRam *plain_for_high(uint32_t high, int writable)
{
    for (int i = 0; i < g_plain_count; i++) {
        if ((g_plain[i].base >> 24) != high)
            continue;
        if (writable && !g_plain[i].writable)
            continue;
        return &g_plain[i];
    }
    return NULL;
}

static void emit_direct_load(Buf *c, const PlainRam *ram, int size)
{
    emit_plain_addr(c, ram, size);
    bput(c, 0x04); bput(c, 0x7F);
    emit_plain_ptr(c, ram);
    if (size == 1)
        bput(c, 0x2D);
    else if (size == 2)
        bput(c, 0x2F);
    else
        bput(c, 0x28);
    buleb(c, 0); buleb(c, 0);
    bput(c, 0x05);
    emit_helper_load(c, size);
    bput(c, 0x0B);
}

static void emit_direct_store(Buf *c, const PlainRam *ram, int size)
{
    emit_plain_addr(c, ram, size);
    bput(c, 0x04); bput(c, 0x40);
    emit_plain_ptr(c, ram);
    bput(c, 0x20); buleb(c, 4);
    if (size == 1)
        bput(c, 0x3A);
    else if (size == 2)
        bput(c, 0x3B);
    else
        bput(c, 0x36);
    buleb(c, 0); buleb(c, 0);
    bput(c, 0x05);
    emit_helper_store(c, size);
    bput(c, 0x0B);
}

static void emit_load_mem(Buf *c, int size)
{
    /* stack: addr. Pick the plain region from the address high byte. */
    static const uint32_t highs[] = {0x00, 0x08, 0x20, 0x24, 0x30, 0x38, 0x90, 0xC0};
    if (size == 4) {
        /* SPI status is polled once per display byte and is always ready. */
        bput(c, 0x21); buleb(c, 3);
        bput(c, 0x20); buleb(c, 3);
        bput(c, 0x41); bsleb(c, (int32_t)0x40013014);
        bput(c, 0x46);
        bput(c, 0x20); buleb(c, 3);
        bput(c, 0x41); bsleb(c, (int32_t)0x40003014);
        bput(c, 0x46);
        bput(c, 0x72); /* or */
        bput(c, 0x04); bput(c, 0x7F);
        bput(c, 0x41); bsleb(c, 0x1A); /* TXP | EOT | TXTF */
        bput(c, 0x05);
        bput(c, 0x20); buleb(c, 3);
    }
    bput(c, 0x21); buleb(c, 3);
    int opened = 0;
    for (size_t i = 0; i < sizeof(highs) / sizeof(highs[0]); i++) {
        const PlainRam *ram = plain_for_high(highs[i], 0);
        if (!ram)
            continue;
        bput(c, 0x20); buleb(c, 3);
        bput(c, 0x41); bsleb(c, 24);
        bput(c, 0x76);
        bput(c, 0x41); bsleb(c, (int32_t)highs[i]);
        bput(c, 0x46); /* eq */
        bput(c, 0x04); bput(c, 0x7F);
        if (highs[i] == 0x38) {
            const PlainRam *bkp = NULL;
            for (int j = 0; j < g_plain_count; j++) {
                if (g_plain[j].base == 0x38800000u)
                    bkp = &g_plain[j];
            }
            emit_direct_load(c, ram, size);
            if (bkp) {
                /* The first 0x38 check used D3. Retry backup SRAM on a miss. */
            }
        } else {
            emit_direct_load(c, ram, size);
        }
        bput(c, 0x05);
        opened++;
    }
    emit_helper_load(c, size);
    for (int i = 0; i < opened; i++)
        bput(c, 0x0B);
    if (size == 4)
        bput(c, 0x0B);
}

static void emit_store_after_spi(Buf *c, int size);

static void emit_store_mem(Buf *c, int size)
{
    /* stack: addr, value */
    static const uint32_t highs[] = {0x00, 0x20, 0x24, 0x30, 0x38, 0x90, 0xC0};
    bput(c, 0x21); buleb(c, 4);
    bput(c, 0x21); buleb(c, 3);
    if (g_spi1_txdr && g_spi1_bytes) {
        bput(c, 0x20); buleb(c, 3);
        bput(c, 0x41); bsleb(c, (int32_t)0x40013020);
        bput(c, 0x6B);
        bput(c, 0x41); bsleb(c, 4 - size);
        bput(c, 0x4D); /* le_u: address is inside SPI1 TXDR */
        bput(c, 0x04); bput(c, 0x40);
        bput(c, 0x41); bsleb(c, (int32_t)g_spi1_txdr);
        bput(c, 0x20); buleb(c, 3);
        bput(c, 0x41); bsleb(c, (int32_t)0x40013020);
        bput(c, 0x6B);
        bput(c, 0x6A);
        bput(c, 0x20); buleb(c, 4);
        if (size == 1)
            bput(c, 0x3A);
        else if (size == 2)
            bput(c, 0x3B);
        else
            bput(c, 0x36);
        buleb(c, 0); buleb(c, 0);
        bput(c, 0x41); bsleb(c, (int32_t)g_spi1_bytes);
        bput(c, 0x41); bsleb(c, (int32_t)g_spi1_bytes);
        bput(c, 0x28); buleb(c, 2); buleb(c, 0);
        bput(c, 0x41); bsleb(c, 1);
        bput(c, 0x6A);
        bput(c, 0x36); buleb(c, 2); buleb(c, 0);
        bput(c, 0x05);
        emit_store_after_spi(c, size);
        bput(c, 0x0B);
        return;
    }
    emit_store_after_spi(c, size);
}

static void emit_store_after_spi(Buf *c, int size)
{
    static const uint32_t highs[] = {0x00, 0x20, 0x24, 0x30, 0x38, 0x90, 0xC0};
    int opened = 0;
    for (size_t i = 0; i < sizeof(highs) / sizeof(highs[0]); i++) {
        const PlainRam *ram = plain_for_high(highs[i], 1);
        if (!ram)
            continue;
        bput(c, 0x20); buleb(c, 3);
        bput(c, 0x41); bsleb(c, 24);
        bput(c, 0x76);
        bput(c, 0x41); bsleb(c, (int32_t)highs[i]);
        bput(c, 0x46);
        bput(c, 0x04); bput(c, 0x40);
        emit_direct_store(c, ram, size);
        bput(c, 0x05);
        opened++;
    }
    emit_helper_store(c, size);
    for (int i = 0; i < opened; i++)
        bput(c, 0x0B);
}

static void emit_flags_nz(Buf *c)
{
    /* stack: result. Set N/Z, preserve C/V and low bits. */
    bput(c, 0x21); buleb(c, 2);
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
    bput(c, 0x41); bsleb(c, 0x3FFFFFFF);
    bput(c, 0x71); /* and */
    bput(c, 0x20); buleb(c, 2);
    bput(c, 0x41); bsleb(c, (int32_t)0x80000000);
    bput(c, 0x71);
    bput(c, 0x72); /* or N */
    bput(c, 0x20); buleb(c, 2);
    bput(c, 0x45); /* eqz */
    bput(c, 0x41); bsleb(c, 30);
    bput(c, 0x74); /* shl */
    bput(c, 0x72);
    bput(c, 0x21); buleb(c, 2);
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x20); buleb(c, 2);
    bput(c, 0x36); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
}

static void emit_flags_add(Buf *c)
{
    /* stack: a, b, result. Updates NZCV. */
    bput(c, 0x21); buleb(c, 5); /* result */
    bput(c, 0x21); buleb(c, 4); /* b */
    bput(c, 0x21); buleb(c, 3); /* a */
    /* xpsr = (xpsr & 0x0fffffff) | nzcv */
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
    bput(c, 0x41); bsleb(c, 0x0FFFFFFF);
    bput(c, 0x71);
    /* N */
    bput(c, 0x20); buleb(c, 5);
    bput(c, 0x41); bsleb(c, (int32_t)0x80000000);
    bput(c, 0x71);
    bput(c, 0x72);
    /* Z */
    bput(c, 0x20); buleb(c, 5);
    bput(c, 0x45);
    bput(c, 0x41); bsleb(c, 30);
    bput(c, 0x74);
    bput(c, 0x72);
    /* C = result < a */
    bput(c, 0x20); buleb(c, 5);
    bput(c, 0x20); buleb(c, 3);
    bput(c, 0x49); /* i32.lt_u */
    bput(c, 0x41); bsleb(c, 29);
    bput(c, 0x74);
    bput(c, 0x72);
    /* V = ((a^result) & (b^result)) >> 31 << 28 */
    bput(c, 0x20); buleb(c, 3);
    bput(c, 0x20); buleb(c, 5);
    bput(c, 0x73);
    bput(c, 0x20); buleb(c, 4);
    bput(c, 0x20); buleb(c, 5);
    bput(c, 0x73);
    bput(c, 0x71);
    bput(c, 0x41); bsleb(c, 31);
    bput(c, 0x76); /* shr_u */
    bput(c, 0x41); bsleb(c, 28);
    bput(c, 0x74);
    bput(c, 0x72);
    bput(c, 0x36); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
}

static void emit_flags_sub(Buf *c)
{
    /* stack: a, b, result. C = a >= b. V = ((a^b) & (a^result)) sign. */
    bput(c, 0x21); buleb(c, 5);
    bput(c, 0x21); buleb(c, 4);
    bput(c, 0x21); buleb(c, 3);
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
    bput(c, 0x41); bsleb(c, 0x0FFFFFFF);
    bput(c, 0x71);
    bput(c, 0x20); buleb(c, 5);
    bput(c, 0x41); bsleb(c, (int32_t)0x80000000);
    bput(c, 0x71);
    bput(c, 0x72);
    bput(c, 0x20); buleb(c, 5);
    bput(c, 0x45);
    bput(c, 0x41); bsleb(c, 30);
    bput(c, 0x74);
    bput(c, 0x72);
    bput(c, 0x20); buleb(c, 3);
    bput(c, 0x20); buleb(c, 4);
    bput(c, 0x4F); /* i32.ge_u */
    bput(c, 0x41); bsleb(c, 29);
    bput(c, 0x74);
    bput(c, 0x72);
    bput(c, 0x20); buleb(c, 3);
    bput(c, 0x20); buleb(c, 4);
    bput(c, 0x73);
    bput(c, 0x20); buleb(c, 3);
    bput(c, 0x20); buleb(c, 5);
    bput(c, 0x73);
    bput(c, 0x71);
    bput(c, 0x41); bsleb(c, 31);
    bput(c, 0x76);
    bput(c, 0x41); bsleb(c, 28);
    bput(c, 0x74);
    bput(c, 0x72);
    bput(c, 0x36); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
}

static void emit_cond(Buf *c, int cond)
{
    /* leaves i32 0/1 */
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
    bput(c, 0x21); buleb(c, 2);
    switch (cond) {
    case 0: /* EQ Z */
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 30); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71);
        break;
    case 1: /* NE */
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 30); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71); bput(c, 0x45);
        break;
    case 2: /* CS */
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 29); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71);
        break;
    case 3: /* CC */
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 29); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71); bput(c, 0x45);
        break;
    case 4: /* MI */
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 31); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71);
        break;
    case 5: /* PL */
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 31); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71); bput(c, 0x45);
        break;
    case 6: /* VS */
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 28); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71);
        break;
    case 7: /* VC */
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 28); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71); bput(c, 0x45);
        break;
    case 8: /* HI: C && !Z */
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 29); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71);
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 30); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71); bput(c, 0x45);
        bput(c, 0x71);
        break;
    case 9: /* LS: !C || Z */
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 29); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71); bput(c, 0x45);
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 30); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71);
        bput(c, 0x72);
        break;
    case 10: /* GE: N == V */
    case 11: /* LT: N != V */
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 31); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71);
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 28); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71);
        bput(c, 0x46); /* eq */
        if (cond == 11)
            bput(c, 0x45);
        break;
    case 12: /* GT: !Z && N == V */
    case 13: /* LE: Z || N != V */
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 31); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71);
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 28); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71);
        bput(c, 0x46);
        if (cond == 13)
            bput(c, 0x45);
        bput(c, 0x20); buleb(c, 2); bput(c, 0x41); bsleb(c, 30); bput(c, 0x76);
        bput(c, 0x41); bsleb(c, 1); bput(c, 0x71);
        if (cond == 12) {
            bput(c, 0x45);
            bput(c, 0x71);
        } else {
            bput(c, 0x72);
        }
        break;
    default:
        bput(c, 0x41); bsleb(c, 0);
        break;
    }
}

static void emit_set_c(Buf *c)
{
    /* stack: 0/1 carry. Preserve N/Z/V and low bits. */
    bput(c, 0x21); buleb(c, 4);
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
    bput(c, 0x41); bsleb(c, (int32_t)0xDFFFFFFF);
    bput(c, 0x71);
    bput(c, 0x20); buleb(c, 4);
    bput(c, 0x41); bsleb(c, 29);
    bput(c, 0x74);
    bput(c, 0x72);
    bput(c, 0x36); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
}

static void emit_get_s(Buf *c, int s)
{
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x28); buleb(c, 2);
    buleb(c, (uint32_t)(OFF_D + (s >> 1) * 8 + (s & 1) * 4));
}

static void emit_set_s(Buf *c, int s)
{
    bput(c, 0x21); buleb(c, 2);
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x20); buleb(c, 2);
    bput(c, 0x36); buleb(c, 2);
    buleb(c, (uint32_t)(OFF_D + (s >> 1) * 8 + (s & 1) * 4));
}

static float jit_vfp_imm_f32(uint32_t imm8)
{
    uint32_t sign = (imm8 >> 7) & 1u;
    uint32_t exp = ((imm8 >> 6) & 1u) ? 0x7Cu : 0x80u;
    exp |= (imm8 >> 4) & 3u;
    uint32_t frac = (imm8 & 0xFu) << 19;
    uint32_t bits = (sign << 31) | (exp << 23) | frac;
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

static void emit_vfp_helper(Buf *c, uint32_t insn, uint32_t pc)
{
    emit_set_pc(c, pc);
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x41); bsleb(c, (int32_t)insn);
    bput(c, 0x41); bsleb(c, (int32_t)pc);
    bput(c, 0x10); buleb(c, 2);
    bput(c, 0x1A); /* drop */
}

static void emit_set_fpscr_nzcv(Buf *c, uint32_t nzcv)
{
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x20); buleb(c, 0);
    bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)OFF_FPSCR);
    bput(c, 0x41); bsleb(c, 0x0FFFFFFF);
    bput(c, 0x71);
    bput(c, 0x41); bsleb(c, (int32_t)nzcv);
    bput(c, 0x72);
    bput(c, 0x36); buleb(c, 2); buleb(c, (uint32_t)OFF_FPSCR);
}

static void emit_vcmp_f32(Buf *c, int sd, int sm, int zero)
{
    emit_get_s(c, sd);
    bput(c, 0x21); buleb(c, 2);
    if (zero) {
        bput(c, 0x41); bsleb(c, 0);
        bput(c, 0x21); buleb(c, 4);
    } else {
        emit_get_s(c, sm);
        bput(c, 0x21); buleb(c, 4);
    }
    bput(c, 0x20); buleb(c, 2); bput(c, 0xBE);
    bput(c, 0x20); buleb(c, 2); bput(c, 0xBE);
    bput(c, 0x5C); /* ne, true for NaN */
    bput(c, 0x20); buleb(c, 4); bput(c, 0xBE);
    bput(c, 0x20); buleb(c, 4); bput(c, 0xBE);
    bput(c, 0x5C);
    bput(c, 0x72);
    bput(c, 0x04); bput(c, 0x40);
    emit_set_fpscr_nzcv(c, 0x30000000u);
    bput(c, 0x05);
    bput(c, 0x20); buleb(c, 2); bput(c, 0xBE);
    bput(c, 0x20); buleb(c, 4); bput(c, 0xBE);
    bput(c, 0x5B); /* eq */
    bput(c, 0x04); bput(c, 0x40);
    emit_set_fpscr_nzcv(c, 0x60000000u);
    bput(c, 0x05);
    bput(c, 0x20); buleb(c, 2); bput(c, 0xBE);
    bput(c, 0x20); buleb(c, 4); bput(c, 0xBE);
    bput(c, 0x5D); /* lt */
    bput(c, 0x04); bput(c, 0x40);
    emit_set_fpscr_nzcv(c, 0x80000000u);
    bput(c, 0x05);
    emit_set_fpscr_nzcv(c, 0x20000000u);
    bput(c, 0x0B);
    bput(c, 0x0B);
    bput(c, 0x0B);
}

static void emit_vfp_addr(Buf *c, int rn, int u, uint32_t offset, uint32_t pc)
{
    if (rn == 15) {
        bput(c, 0x41); bsleb(c, (int32_t)((pc + 4u) & ~3u));
    } else {
        emit_get_r(c, rn);
    }
    if (offset) {
        bput(c, 0x41); bsleb(c, (int32_t)offset);
        bput(c, u ? 0x6A : 0x6B);
    }
}

static void emit_vfp(Buf *c, uint32_t insn, uint32_t pc)
{
    uint32_t hw1 = insn >> 16;
    uint32_t hw2 = insn & 0xFFFFu;
    int dbit = (hw1 >> 6) & 1;
    int vn = hw1 & 0xF;
    int vd = (hw2 >> 12) & 0xF;
    int sz = (hw2 >> 8) & 1;
    int n = (hw2 >> 7) & 1;
    int op = (hw2 >> 6) & 1;
    int m = (hw2 >> 5) & 1;
    int vm = hw2 & 0xF;
    int sd = (vd << 1) | dbit;
    int sn = (vn << 1) | n;
    int sm = (vm << 1) | m;
    uint32_t opc1 = ((hw1 >> 4) & 0xFu) & ~4u;

    if ((hw1 & 0x0F00u) == 0x0C00u || (hw1 & 0x0F00u) == 0x0D00u) {
        int p = (hw1 >> 8) & 1;
        int u = (hw1 >> 7) & 1;
        int w = (hw1 >> 5) & 1;
        int l = (hw1 >> 4) & 1;
        int rn = hw1 & 0xF;
        int imm8 = hw2 & 0xFF;
        int single = (vd << 1) | dbit;
        if (sz) {
            emit_vfp_helper(c, insn, pc);
            return;
        }
        if ((hw1 & 0x0F00u) == 0x0C00u || (hw1 & 0x0F20u) == 0x0D20u) {
            int count = imm8;
            if (rn == 15) {
                emit_vfp_helper(c, insn, pc);
                return;
            }
            if (p && !u && w) {
                emit_get_r(c, rn);
                bput(c, 0x41); bsleb(c, count * 4);
                bput(c, 0x6B);
            } else {
                emit_get_r(c, rn);
            }
            bput(c, 0x21); buleb(c, 5);
            for (int i = 0; i < count; i++) {
                bput(c, 0x20); buleb(c, 5);
                if (i) {
                    bput(c, 0x41); bsleb(c, i * 4);
                    bput(c, 0x6A);
                }
                if (l) {
                    emit_load_mem(c, 4);
                    emit_set_s(c, single + i);
                } else {
                    emit_get_s(c, single + i);
                    emit_store_mem(c, 4);
                }
            }
            if ((p && u && w) || (!p && u && w) || (rn == 13 && p && u && !w && l)) {
                bput(c, 0x20); buleb(c, 5);
                bput(c, 0x41); bsleb(c, count * 4);
                bput(c, 0x6A);
                emit_set_r(c, rn);
            } else if (p && !u && w) {
                emit_get_r(c, rn);
                bput(c, 0x41); bsleb(c, count * 4);
                bput(c, 0x6B);
                emit_set_r(c, rn);
            }
            return;
        }
        emit_vfp_addr(c, rn, u, (uint32_t)imm8 << 2, pc);
        if (l) {
            emit_load_mem(c, 4);
            emit_set_s(c, single);
        } else {
            emit_get_s(c, single);
            emit_store_mem(c, 4);
        }
        return;
    }

    if ((hw1 & 0x0FE0u) == 0x0E00u && (hw2 & 0x0F7Fu) == 0x0A10u) {
        int rt = (hw2 >> 12) & 0xF;
        int s = ((hw1 & 0xF) << 1) | ((hw2 >> 7) & 1);
        if (rt == 15) {
            emit_vfp_helper(c, insn, pc);
            return;
        }
        if (hw1 & 0x0010u) {
            emit_get_s(c, s);
            emit_set_r(c, rt);
        } else {
            emit_get_r(c, rt);
            emit_set_s(c, s);
        }
        return;
    }
    if ((hw1 & 0x0FFFu) == 0x0EF1u && (hw2 & 0x0FFFu) == 0x0A10u) {
        int rt = (hw2 >> 12) & 0xF;
        if (rt == 15) {
            bput(c, 0x20); buleb(c, 0);
            bput(c, 0x20); buleb(c, 0);
            bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
            bput(c, 0x41); bsleb(c, 0x0FFFFFFF);
            bput(c, 0x71);
            bput(c, 0x20); buleb(c, 0);
            bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)OFF_FPSCR);
            bput(c, 0x41); bsleb(c, (int32_t)0xF0000000);
            bput(c, 0x71);
            bput(c, 0x72);
            bput(c, 0x36); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
        } else {
            bput(c, 0x20); buleb(c, 0);
            bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)OFF_FPSCR);
            emit_set_r(c, rt);
        }
        return;
    }
    if ((hw1 & 0x0FFFu) == 0x0EE1u && (hw2 & 0x0FFFu) == 0x0A10u) {
        int rt = (hw2 >> 12) & 0xF;
        emit_get_r(c, rt);
        bput(c, 0x21); buleb(c, 2);
        bput(c, 0x20); buleb(c, 0);
        bput(c, 0x20); buleb(c, 2);
        bput(c, 0x36); buleb(c, 2); buleb(c, (uint32_t)OFF_FPSCR);
        return;
    }
    if (sz || (hw1 & 0xFF00u) == 0xFE00u) {
        emit_vfp_helper(c, insn, pc);
        return;
    }
    if ((hw1 & 0x0FB0u) == 0x0EB0u && (hw2 & 0x0EF0u) == 0x0A00u) {
        uint32_t imm8 = ((hw1 & 0xFu) << 4) | (hw2 & 0xFu);
        float imm = jit_vfp_imm_f32(imm8);
        uint32_t bits;
        memcpy(&bits, &imm, 4);
        bput(c, 0x41); bsleb(c, (int32_t)bits);
        emit_set_s(c, sd);
        return;
    }
    if ((hw1 & 0x0FB0u) == 0x0EB0u && (hw2 & 0x0040u) == 0x0040u) {
        uint32_t opc2 = hw1 & 0xFu;
        uint32_t opc3 = (hw2 >> 6) & 3u;
        if (opc2 == 0x0 && opc3 == 1) {
            emit_get_s(c, sm);
            emit_set_s(c, sd);
        } else if (opc2 == 0x0 && opc3 == 3) {
            emit_get_s(c, sm);
            bput(c, 0x41); bsleb(c, 0x7FFFFFFF);
            bput(c, 0x71);
            emit_set_s(c, sd);
        } else if (opc2 == 0x1 && opc3 == 1) {
            emit_get_s(c, sm);
            bput(c, 0x41); bsleb(c, (int32_t)0x80000000);
            bput(c, 0x73);
            emit_set_s(c, sd);
        } else if (opc2 == 0x1 && opc3 == 3) {
            emit_get_s(c, sm);
            bput(c, 0xBE);
            bput(c, 0x91);
            bput(c, 0xBC);
            emit_set_s(c, sd);
        } else if (opc2 == 0x4 && (opc3 & 1)) {
            emit_vcmp_f32(c, sd, sm, 0);
        } else if (opc2 == 0x5 && (opc3 & 1)) {
            emit_vcmp_f32(c, sd, sm, 1);
        } else {
            emit_vfp_helper(c, insn, pc);
        }
        return;
    }
    if ((hw2 & 0x0F00u) == 0x0A00u || (hw2 & 0x0F00u) == 0x0B00u) {
        if (opc1 == 0x0 || opc1 == 0x1 || opc1 == 0x2 || opc1 == 0x3 ||
            opc1 == 0x8 || opc1 == 0xC) {
            if (opc1 == 0x0 || opc1 == 0x1) {
                emit_get_s(c, sd); bput(c, 0xBE);
                if (opc1 == 0x1) /* VNMLA, VNMLS negate the accumulator */
                    bput(c, 0x8C);
                emit_get_s(c, sn); bput(c, 0xBE);
                emit_get_s(c, sm); bput(c, 0xBE);
                bput(c, 0x94);
                bput(c, op ? 0x93 : 0x92);
            } else if (opc1 == 0x2) {
                emit_get_s(c, sn); bput(c, 0xBE);
                emit_get_s(c, sm); bput(c, 0xBE);
                bput(c, 0x94);
                if (op)
                    bput(c, 0x8C);
            } else if (opc1 == 0x3) {
                emit_get_s(c, sn); bput(c, 0xBE);
                emit_get_s(c, sm); bput(c, 0xBE);
                bput(c, op ? 0x93 : 0x92);
            } else {
                emit_get_s(c, sn); bput(c, 0xBE);
                emit_get_s(c, sm); bput(c, 0xBE);
                bput(c, 0x95);
            }
            bput(c, 0xBC);
            emit_set_s(c, sd);
            return;
        }
        if (opc1 == 0xA || opc1 == 0x9) {
            emit_get_s(c, sn); bput(c, 0xBE);
            if (op)
                bput(c, 0x8C);
            emit_get_s(c, sm); bput(c, 0xBE);
            emit_get_s(c, sd); bput(c, 0xBE);
            if (opc1 == 0x9)
                bput(c, 0x8C);
            bput(c, 0x10); buleb(c, 3);
            bput(c, 0xBC);
            emit_set_s(c, sd);
            return;
        }
    }
    emit_vfp_helper(c, insn, pc);
}

static int emit_op(Buf *c, const JitOp *op, uint32_t next_pc)
{
    switch (op->op) {
    case OP_NOP:
        break;
    case OP_IT: {
        uint32_t it = op->imm;
        bput(c, 0x20); buleb(c, 0);
        bput(c, 0x20); buleb(c, 0);
        bput(c, 0x28); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
        bput(c, 0x41); bsleb(c, (int32_t)~0x0600FC00);
        bput(c, 0x71);
        bput(c, 0x41); bsleb(c, (int32_t)(((it & 0x3u) << 25) | ((it & 0xFCu) << 8)));
        bput(c, 0x72);
        bput(c, 0x36); buleb(c, 2); buleb(c, (uint32_t)OFF_XPSR);
        break;
    }
    case OP_MOVW:
        if (op->cond) {
            emit_get_r(c, op->rd);
            bput(c, 0x41); bsleb(c, 0xFFFF);
            bput(c, 0x71);
            bput(c, 0x41); bsleb(c, (int32_t)(op->imm << 16));
            bput(c, 0x72);
        } else {
            bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        }
        emit_set_r(c, op->rd);
        break;
    case OP_ADDW:
        emit_get_r(c, op->rn);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, op->cond ? 0x6B : 0x6A);
        emit_set_r(c, op->rd);
        break;
    case OP_UBFX:
        emit_get_r(c, op->rn);
        if (op->imm) {
            bput(c, 0x41); bsleb(c, (int32_t)op->imm);
            bput(c, 0x76);
        }
        if (op->cond < 32) {
            bput(c, 0x41); bsleb(c, (int32_t)((1u << op->cond) - 1u));
            bput(c, 0x71);
        }
        emit_set_r(c, op->rd);
        break;
    case OP_BFI: {
        uint32_t mask = op->cond >= 32 ? 0xFFFFFFFFu : (((1u << op->cond) - 1u) << op->imm);
        emit_get_r(c, op->rd);
        bput(c, 0x41); bsleb(c, (int32_t)~mask);
        bput(c, 0x71);
        if (op->rn != 15) {
            emit_get_r(c, op->rn);
            if (op->imm) {
                bput(c, 0x41); bsleb(c, (int32_t)op->imm);
                bput(c, 0x74);
            }
            bput(c, 0x41); bsleb(c, (int32_t)mask);
            bput(c, 0x71);
            bput(c, 0x72);
        }
        emit_set_r(c, op->rd);
        break;
    }
    case OP_MOVS:
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        emit_set_r(c, op->rd);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        emit_flags_nz(c);
        break;
    case OP_ADDS_IMM:
        emit_get_r(c, op->rd);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        emit_get_r(c, op->rd);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, 0x6A);
        bput(c, 0x22); buleb(c, 5);
        emit_set_r(c, op->rd);
        bput(c, 0x20); buleb(c, 5);
        emit_flags_add(c);
        break;
    case OP_SUBS_IMM:
        emit_get_r(c, op->rd);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        emit_get_r(c, op->rd);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, 0x6B);
        bput(c, 0x22); buleb(c, 5);
        emit_set_r(c, op->rd);
        bput(c, 0x20); buleb(c, 5);
        emit_flags_sub(c);
        break;
    case OP_CMP_IMM:
        emit_get_r(c, op->rd);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        emit_get_r(c, op->rd);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, 0x6B);
        emit_flags_sub(c);
        break;
    case OP_ADDS_REG:
        emit_get_r(c, op->rn);
        emit_get_r(c, op->rm);
        emit_get_r(c, op->rn);
        emit_get_r(c, op->rm);
        bput(c, 0x6A);
        bput(c, 0x22); buleb(c, 5);
        emit_set_r(c, op->rd);
        bput(c, 0x20); buleb(c, 5);
        emit_flags_add(c);
        break;
    case OP_SUBS_REG:
        emit_get_r(c, op->rn);
        emit_get_r(c, op->rm);
        emit_get_r(c, op->rn);
        emit_get_r(c, op->rm);
        bput(c, 0x6B);
        bput(c, 0x22); buleb(c, 5);
        emit_set_r(c, op->rd);
        bput(c, 0x20); buleb(c, 5);
        emit_flags_sub(c);
        break;
    case OP_ADD_REG: {
        int src = op->rd == 15 ? 15 : op->rd;
        if (op->rd == 15 || op->rm == 15)
            return -1;
        emit_get_r(c, src);
        emit_get_r(c, op->rm);
        bput(c, 0x6A);
        emit_set_r(c, op->rd);
        break;
    }
    case OP_CMP_REG:
        if (op->rd == 15 || op->rm == 15)
            return -1;
        emit_get_r(c, op->rd);
        emit_get_r(c, op->rm);
        emit_get_r(c, op->rd);
        emit_get_r(c, op->rm);
        bput(c, 0x6B);
        emit_flags_sub(c);
        break;
    case OP_MOV_REG:
        if (op->rm == 15)
            return -1;
        emit_get_r(c, op->rm);
        if (op->rd == 15) {
            bput(c, 0x41); bsleb(c, ~1);
            bput(c, 0x71);
        }
        emit_set_r(c, op->rd == 15 ? 15 : op->rd);
        break;
    case OP_LDR_LIT: {
        uint32_t addr = ((op->pc + 4u) & ~3u) + op->imm;
        bput(c, 0x41); bsleb(c, (int32_t)addr);
        emit_load_mem(c, 4);
        emit_set_r(c, op->rd);
        break;
    }
    case OP_LDR_IMM:
        emit_get_r(c, op->rn);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, 0x6A);
        emit_load_mem(c, 4);
        emit_set_r(c, op->rd);
        break;
    case OP_STR_IMM:
        emit_get_r(c, op->rn);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, 0x6A);
        emit_get_r(c, op->rd);
        emit_store_mem(c, 4);
        break;
    case OP_LDRB_IMM:
        emit_get_r(c, op->rn);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, 0x6A);
        emit_load_mem(c, 1);
        emit_set_r(c, op->rd);
        break;
    case OP_STRB_IMM:
        emit_get_r(c, op->rn);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, 0x6A);
        emit_get_r(c, op->rd);
        emit_store_mem(c, 1);
        break;
    case OP_STRB_POST:
        emit_get_r(c, op->rn);
        emit_get_r(c, op->rd);
        emit_store_mem(c, 1);
        emit_get_r(c, op->rn);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, 0x6A);
        emit_set_r(c, op->rn);
        break;
    case OP_B:
        emit_set_pc(c, op->imm);
        return 1;
    case OP_SHIFT_IMM: {
        int type = op->cond;
        int amount = (int)op->imm;
        if (type != 0 && amount == 0)
            amount = 32;
        emit_get_r(c, op->rm);
        bput(c, 0x21); buleb(c, 3); /* save source */
        if (type == 1 && amount == 32) {
            bput(c, 0x20); buleb(c, 3);
            bput(c, 0x41); bsleb(c, 31);
            bput(c, 0x76);
            emit_set_c(c);
            bput(c, 0x41); bsleb(c, 0);
        } else if (type == 2 && amount >= 32) {
            bput(c, 0x20); buleb(c, 3);
            bput(c, 0x41); bsleb(c, 31);
            bput(c, 0x76);
            emit_set_c(c);
            bput(c, 0x20); buleb(c, 3);
            bput(c, 0x41); bsleb(c, 31);
            bput(c, 0x75); /* shr_s */
        } else if (amount == 0) {
            bput(c, 0x20); buleb(c, 3);
        } else {
            bput(c, 0x20); buleb(c, 3);
            bput(c, 0x41); bsleb(c, type == 0 ? 32 - amount : amount - 1);
            bput(c, 0x76);
            bput(c, 0x41); bsleb(c, 1);
            bput(c, 0x71);
            emit_set_c(c);
            bput(c, 0x20); buleb(c, 3);
            bput(c, 0x41); bsleb(c, amount);
            if (type == 0)
                bput(c, 0x74); /* shl */
            else if (type == 2)
                bput(c, 0x75); /* shr_s */
            else
                bput(c, 0x76); /* shr_u */
        }
        bput(c, 0x22); buleb(c, 5);
        emit_set_r(c, op->rd);
        bput(c, 0x20); buleb(c, 5);
        emit_flags_nz(c);
        break;
    }
    case OP_LDRH_IMM:
        emit_get_r(c, op->rn);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, 0x6A);
        emit_load_mem(c, 2);
        emit_set_r(c, op->rd);
        break;
    case OP_STRH_IMM:
        emit_get_r(c, op->rn);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, 0x6A);
        emit_get_r(c, op->rd);
        emit_store_mem(c, 2);
        break;
    case OP_ADD_SP:
        emit_get_r(c, 13);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, 0x6A);
        emit_set_r(c, op->rd);
        break;
    case OP_UXTH:
    case OP_UXTB:
        emit_get_r(c, op->rm);
        bput(c, 0x41); bsleb(c, op->op == OP_UXTH ? 0xFFFF : 0xFF);
        bput(c, 0x71);
        emit_set_r(c, op->rd);
        break;
    case OP_AND_IMM:
        emit_get_r(c, op->rn);
        bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        bput(c, 0x71);
        if (op->cond & 1) {
            bput(c, 0x22); buleb(c, 5);
            if (op->rd != 15)
                emit_set_r(c, op->rd);
            else
                bput(c, 0x1A);
            bput(c, 0x20); buleb(c, 5);
            emit_flags_nz(c);
            if (op->cond & 4) {
                bput(c, 0x41); bsleb(c, (op->cond >> 1) & 1);
                emit_set_c(c);
            }
        } else {
            emit_set_r(c, op->rd);
        }
        break;
    case OP_TST:
        emit_get_r(c, op->rd);
        emit_get_r(c, op->rm);
        bput(c, 0x71);
        emit_flags_nz(c);
        break;
    case OP_SHIFT_REGS: {
        emit_get_r(c, op->rm);
        bput(c, 0x41); bsleb(c, 0xFF);
        bput(c, 0x71);
        bput(c, 0x21); buleb(c, 2); /* amount */
        emit_get_r(c, op->rd);
        bput(c, 0x21); buleb(c, 3); /* source */
        bput(c, 0x20); buleb(c, 2);
        bput(c, 0x45); /* amount == 0 */
        bput(c, 0x04); bput(c, 0x7F);
        bput(c, 0x20); buleb(c, 3);
        bput(c, 0x05);
        bput(c, 0x20); buleb(c, 2);
        bput(c, 0x41); bsleb(c, 32);
        bput(c, 0x4F); /* amount >= 32 */
        bput(c, 0x04); bput(c, 0x7F);
        if (op->cond == 2) {
            bput(c, 0x20); buleb(c, 3);
            bput(c, 0x41); bsleb(c, 31);
            bput(c, 0x75);
        } else {
            bput(c, 0x41); bsleb(c, 0);
        }
        bput(c, 0x05);
        bput(c, 0x20); buleb(c, 3);
        bput(c, 0x20); buleb(c, 2);
        if (op->cond == 0)
            bput(c, 0x74);
        else if (op->cond == 1)
            bput(c, 0x76);
        else
            bput(c, 0x75);
        bput(c, 0x0B);
        bput(c, 0x0B);
        bput(c, 0x21); buleb(c, 5);
        bput(c, 0x20); buleb(c, 2);
        bput(c, 0x45);
        bput(c, 0x04); bput(c, 0x40);
        bput(c, 0x05);
        /* Carry from the last bit shifted out, unless the amount is zero. */
        if (op->cond == 0) {
            bput(c, 0x20); buleb(c, 2);
            bput(c, 0x41); bsleb(c, 32);
            bput(c, 0x4D); /* le_u: amount <= 32 */
            bput(c, 0x04); bput(c, 0x7F);
            bput(c, 0x20); buleb(c, 3);
            bput(c, 0x41); bsleb(c, 32);
            bput(c, 0x20); buleb(c, 2);
            bput(c, 0x6B);
            bput(c, 0x76);
            bput(c, 0x41); bsleb(c, 1);
            bput(c, 0x71);
            bput(c, 0x05);
            bput(c, 0x41); bsleb(c, 0);
            bput(c, 0x0B);
        } else {
            bput(c, 0x20); buleb(c, 2);
            bput(c, 0x41); bsleb(c, 32);
            bput(c, 0x4D); /* amount <= 32 */
            bput(c, 0x04); bput(c, 0x7F);
            bput(c, 0x20); buleb(c, 3);
            bput(c, 0x20); buleb(c, 2);
            bput(c, 0x41); bsleb(c, 1);
            bput(c, 0x6B);
            bput(c, 0x76);
            bput(c, 0x41); bsleb(c, 1);
            bput(c, 0x71);
            bput(c, 0x05);
            if (op->cond == 2) {
                bput(c, 0x20); buleb(c, 3);
                bput(c, 0x41); bsleb(c, 31);
                bput(c, 0x76);
            } else {
                bput(c, 0x41); bsleb(c, 0);
            }
            bput(c, 0x0B);
        }
        emit_set_c(c);
        bput(c, 0x0B);
        /* Writing a register reuses local 2, the amount. */
        bput(c, 0x20); buleb(c, 5);
        emit_set_r(c, op->rd);
        bput(c, 0x20); buleb(c, 5);
        emit_flags_nz(c);
        break;
    }
    case OP_ANDS:
    case OP_ORRS:
    case OP_EORS:
        emit_get_r(c, op->rd);
        emit_get_r(c, op->rm);
        bput(c, op->op == OP_ANDS ? 0x71 : op->op == OP_ORRS ? 0x72 : 0x73);
        bput(c, 0x22); buleb(c, 5);
        emit_set_r(c, op->rd);
        bput(c, 0x20); buleb(c, 5);
        emit_flags_nz(c);
        break;
    case OP_MEM: {
        int load = op->cond & 1;
        int writeback = op->cond & 2;
        int pre = op->cond & 4;
        int add = op->cond & 8;
        int size = 1 << ((op->cond >> 4) & 3);
        emit_get_r(c, op->rn);
        bput(c, 0x21); buleb(c, 5); /* base */
        bput(c, 0x20); buleb(c, 5);
        if (pre) {
            bput(c, 0x41); bsleb(c, (int32_t)op->imm);
            bput(c, add ? 0x6A : 0x6B);
        }
        if (load) {
            emit_load_mem(c, size);
            emit_set_r(c, op->rd);
        } else {
            emit_get_r(c, op->rd);
            emit_store_mem(c, size);
        }
        if (writeback) {
            bput(c, 0x20); buleb(c, 5);
            bput(c, 0x41); bsleb(c, (int32_t)op->imm);
            bput(c, add ? 0x6A : 0x6B);
            emit_set_r(c, op->rn);
        }
        break;
    }
    case OP_CBZ:
        emit_get_r(c, op->rn);
        if (!op->cond)
            bput(c, 0x45); /* CBZ takes the branch when the register is zero */
        bput(c, 0x04); bput(c, 0x40);
        emit_set_pc(c, op->imm);
        bput(c, 0x05);
        emit_set_pc(c, next_pc);
        bput(c, 0x0B);
        return 1;
    case OP_BCOND:
        emit_cond(c, op->cond);
        bput(c, 0x04); bput(c, 0x40); /* if */
        emit_set_pc(c, op->imm);
        bput(c, 0x05);
        emit_set_pc(c, next_pc);
        bput(c, 0x0B);
        return 1;
    case OP_BX:
        emit_get_r(c, op->rm);
        bput(c, 0x41); bsleb(c, ~1);
        bput(c, 0x71);
        emit_set_r(c, 15);
        return 1;
    case OP_BL:
        bput(c, 0x41); bsleb(c, (int32_t)(next_pc | 1u));
        emit_set_r(c, 14);
        emit_set_pc(c, op->imm);
        return 1;
    case OP_PUSH: {
        int count = (op->imm & 0x100u) ? 1 : 0;
        for (int i = 0; i < 8; i++)
            count += (op->imm >> i) & 1;
        emit_get_r(c, 13);
        bput(c, 0x41); bsleb(c, count * 4);
        bput(c, 0x6B);
        bput(c, 0x21); buleb(c, 5);
        int slot = 0;
        for (int i = 0; i < 8; i++) {
            if ((op->imm & (1u << i)) == 0)
                continue;
            bput(c, 0x20); buleb(c, 5);
            if (slot) {
                bput(c, 0x41); bsleb(c, slot * 4);
                bput(c, 0x6A);
            }
            emit_get_r(c, i);
            emit_store_mem(c, 4);
            slot++;
        }
        if (op->imm & 0x100u) {
            bput(c, 0x20); buleb(c, 5);
            if (slot) {
                bput(c, 0x41); bsleb(c, slot * 4);
                bput(c, 0x6A);
            }
            emit_get_r(c, 14);
            emit_store_mem(c, 4);
        }
        bput(c, 0x20); buleb(c, 5);
        emit_set_r(c, 13);
        break;
    }
    case OP_POP: {
        emit_get_r(c, 13);
        bput(c, 0x21); buleb(c, 5);
        int slot = 0;
        for (int i = 0; i < 8; i++) {
            if ((op->imm & (1u << i)) == 0)
                continue;
            bput(c, 0x20); buleb(c, 5);
            if (slot) {
                bput(c, 0x41); bsleb(c, slot * 4);
                bput(c, 0x6A);
            }
            emit_load_mem(c, 4);
            emit_set_r(c, i);
            slot++;
        }
        if (op->imm & 0x100u) {
            bput(c, 0x20); buleb(c, 5);
            if (slot) {
                bput(c, 0x41); bsleb(c, slot * 4);
                bput(c, 0x6A);
            }
            emit_load_mem(c, 4);
            bput(c, 0x41); bsleb(c, ~1);
            bput(c, 0x71);
            emit_set_r(c, 15);
            slot++;
            bput(c, 0x20); buleb(c, 5);
            bput(c, 0x41); bsleb(c, slot * 4);
            bput(c, 0x6A);
            emit_set_r(c, 13);
            return 1;
        }
        bput(c, 0x20); buleb(c, 5);
        bput(c, 0x41); bsleb(c, slot * 4);
        bput(c, 0x6A);
        emit_set_r(c, 13);
        break;
    }
    case OP_VFP:
        emit_vfp(c, op->imm, op->pc);
        break;
    case OP_DP_IMM: {
        int opc = op->cond & 0xF;
        int s = (op->cond >> 4) & 1;
        if (opc == 2 && op->rn == 15) { /* MOV; with a register it is ORR */
            bput(c, 0x41); bsleb(c, (int32_t)op->imm);
        } else if (opc == 3 && op->rn == 15) {
            bput(c, 0x41); bsleb(c, (int32_t)~op->imm);
        } else if (opc == 14) {
            bput(c, 0x41); bsleb(c, (int32_t)op->imm);
            emit_get_r(c, op->rn);
            bput(c, 0x6B);
        } else {
            emit_get_r(c, op->rn);
            bput(c, 0x41); bsleb(c, (int32_t)op->imm);
            if (opc == 0)
                bput(c, 0x71);
            else if (opc == 1) {
                bput(c, 0x41); bsleb(c, -1);
                bput(c, 0x73);
                bput(c, 0x71);
            } else if (opc == 2) {
                bput(c, 0x72);
            } else if (opc == 3) {
                bput(c, 0x41); bsleb(c, -1);
                bput(c, 0x73);
                bput(c, 0x72);
            } else if (opc == 4)
                bput(c, 0x73);
            else if (opc == 8)
                bput(c, 0x6A);
            else if (opc == 13)
                bput(c, 0x6B);
            else
                return -1;
        }
        if (s && (opc == 8 || opc == 13 || opc == 14)) {
            /* Flags first: rd may be rn. They leave the result in local 5. */
            bput(c, 0x21); buleb(c, 5);
            if (opc == 14) {
                bput(c, 0x41); bsleb(c, (int32_t)op->imm);
                emit_get_r(c, op->rn);
            } else {
                emit_get_r(c, op->rn);
                bput(c, 0x41); bsleb(c, (int32_t)op->imm);
            }
            bput(c, 0x20); buleb(c, 5);
            if (opc == 8)
                emit_flags_add(c);
            else
                emit_flags_sub(c);
            if (op->rd != 15) {
                bput(c, 0x20); buleb(c, 5);
                emit_set_r(c, op->rd);
            }
        } else if (s) {
            bput(c, 0x21); buleb(c, 5);
            if (op->rd != 15) {
                bput(c, 0x20); buleb(c, 5);
                emit_set_r(c, op->rd);
            }
            bput(c, 0x20); buleb(c, 5);
            emit_flags_nz(c);
            if (op->cond & 0x40) {
                bput(c, 0x41); bsleb(c, (op->cond >> 5) & 1);
                emit_set_c(c);
            }
        } else {
            emit_set_r(c, op->rd);
        }
        break;
    }
    case OP_DP_REG: {
        int opc = op->cond & 0xF;
        int type = (op->cond >> 4) & 3;
        int amount = (int)op->imm;
        emit_get_r(c, op->rm);
        if (type == 0 && amount)
            { bput(c, 0x41); bsleb(c, amount); bput(c, 0x74); }
        /* Wasm shifts by the amount modulo 32. */
        else if (type == 1 && amount == 32)
            { bput(c, 0x41); bsleb(c, 0); bput(c, 0x71); }
        else if (type == 1)
            { bput(c, 0x41); bsleb(c, amount); bput(c, 0x76); }
        else if (type == 2)
            { bput(c, 0x41); bsleb(c, amount == 32 ? 31 : amount); bput(c, 0x75); }
        if (opc != 2 || op->rn != 15) {
            bput(c, 0x21); buleb(c, 2);
            emit_get_r(c, op->rn);
            bput(c, 0x20); buleb(c, 2);
            if (opc == 0)
                bput(c, 0x71);
            else if (opc == 2)
                bput(c, 0x72);
            else if (opc == 4)
                bput(c, 0x73);
            else if (opc == 8)
                bput(c, 0x6A);
            else if (opc == 13)
                bput(c, 0x6B);
            else
                return -1;
        }
        if (op->cond & 0x40) {
            bput(c, 0x21); buleb(c, 5);
            emit_get_r(c, op->rn);
            bput(c, 0x20); buleb(c, 2);
            bput(c, 0x20); buleb(c, 5);
            emit_flags_sub(c);
        } else {
            emit_set_r(c, op->rd);
        }
        break;
    }
    case OP_SHIFT_REG: {
        emit_get_r(c, op->rm);
        bput(c, 0x41); bsleb(c, 0xFF);
        bput(c, 0x71);
        bput(c, 0x21); buleb(c, 2);
        bput(c, 0x20); buleb(c, 2);
        bput(c, 0x41); bsleb(c, 32);
        bput(c, 0x4F); /* ge_u */
        bput(c, 0x04); bput(c, 0x7F);
        if (op->cond == 2) {
            emit_get_r(c, op->rn);
            bput(c, 0x41); bsleb(c, 31);
            bput(c, 0x75);
        } else {
            bput(c, 0x41); bsleb(c, 0);
        }
        bput(c, 0x05);
        emit_get_r(c, op->rn);
        bput(c, 0x20); buleb(c, 2);
        if (op->cond == 0)
            bput(c, 0x74);
        else if (op->cond == 1)
            bput(c, 0x76);
        else
            bput(c, 0x75);
        bput(c, 0x0B);
        emit_set_r(c, op->rd);
        break;
    }
    case OP_MEM_REG: {
        int load = op->cond & 1;
        int size = 1 << ((op->cond >> 4) & 3);
        emit_get_r(c, op->rn);
        emit_get_r(c, op->rm);
        if (op->imm) {
            bput(c, 0x41); bsleb(c, (int32_t)op->imm);
            bput(c, 0x74);
        }
        bput(c, 0x6A);
        if (load) {
            emit_load_mem(c, size);
            emit_set_r(c, op->rd);
        } else {
            emit_get_r(c, op->rd);
            emit_store_mem(c, size);
        }
        break;
    }
    default:
        return -1;
    }
    return 0;
}

static int block_loops(const JitBlock *block)
{
    const JitOp *last = &block->ops[block->nops - 1];
    if (last->op == OP_B)
        return last->imm == block->pc;
    if (last->op == OP_BCOND || last->op == OP_CBZ)
        return last->imm == block->pc;
    return 0;
}

static int compile_block(JitBlock *block, Buf *out)
{
    Buf code = {0};
    int loops = block_loops(block);
    /* params: cpu, max. locals: tmp, addr, value, result, executed, ram offset, r0-r15, xpsr. */
    bput(&code, 1);
    buleb(&code, 23);
    bput(&code, 0x7F);
    /* Register locals stay unused in this measurement build. */

    if (loops) {
        bput(&code, 0x41); bsleb(&code, 0);
        bput(&code, 0x21); buleb(&code, 6);
        bput(&code, 0x02); bput(&code, 0x40); /* block */
        bput(&code, 0x03); bput(&code, 0x40); /* loop */
    }

    uint32_t pc = block->pc;
    for (int i = 0; i < block->nops; i++) {
        uint32_t next = pc + block->ops[i].len;
        const JitOp *op = &block->ops[i];
        int predicated = op->itcond != 0xFF;
        int keep_flags = predicated && op->len == 2 &&
                         op->op != OP_CMP_IMM && op->op != OP_CMP_REG && op->op != OP_TST;
        if (predicated) {
            emit_cond(&code, op->itcond);
            bput(&code, 0x04); bput(&code, 0x40);
            if (keep_flags) {
                bput(&code, 0x20); buleb(&code, 0);
                bput(&code, 0x28); buleb(&code, 2); buleb(&code, (uint32_t)OFF_XPSR);
                bput(&code, 0x21); buleb(&code, 8);
            }
        }
        int end = emit_op(&code, op, next);
        if (end < 0) {
            free(code.data);
            return -1;
        }
        if (keep_flags) {
            bput(&code, 0x20); buleb(&code, 0);
            bput(&code, 0x20); buleb(&code, 0);
            bput(&code, 0x28); buleb(&code, 2); buleb(&code, (uint32_t)OFF_XPSR);
            bput(&code, 0x41); bsleb(&code, 0x0FFFFFFF);
            bput(&code, 0x71);
            bput(&code, 0x20); buleb(&code, 8);
            bput(&code, 0x41); bsleb(&code, (int32_t)0xF0000000);
            bput(&code, 0x71);
            bput(&code, 0x72);
            bput(&code, 0x36); buleb(&code, 2); buleb(&code, (uint32_t)OFF_XPSR);
        }
        if (predicated) {
            bput(&code, 0x0B);
            /* Advance ITSTATE the same way the interpreter does. */
            bput(&code, 0x20); buleb(&code, 0);
            bput(&code, 0x28); buleb(&code, 2); buleb(&code, (uint32_t)OFF_XPSR);
            bput(&code, 0x22); buleb(&code, 8);
            bput(&code, 0x41); bsleb(&code, 8);
            bput(&code, 0x76);
            bput(&code, 0x41); bsleb(&code, 0xFC);
            bput(&code, 0x71);
            bput(&code, 0x20); buleb(&code, 8);
            bput(&code, 0x41); bsleb(&code, 25);
            bput(&code, 0x76);
            bput(&code, 0x41); bsleb(&code, 3);
            bput(&code, 0x71);
            bput(&code, 0x72);
            bput(&code, 0x22); buleb(&code, 8); /* itstate, still on stack */
            bput(&code, 0x41); bsleb(&code, 7);
            bput(&code, 0x71);
            bput(&code, 0x45);
            bput(&code, 0x04); bput(&code, 0x7F);
            bput(&code, 0x20); buleb(&code, 0);
            bput(&code, 0x28); buleb(&code, 2); buleb(&code, (uint32_t)OFF_XPSR);
            bput(&code, 0x41); bsleb(&code, (int32_t)~0x0600FC00);
            bput(&code, 0x71);
            bput(&code, 0x05);
            bput(&code, 0x20); buleb(&code, 0);
            bput(&code, 0x28); buleb(&code, 2); buleb(&code, (uint32_t)OFF_XPSR);
            bput(&code, 0x41); bsleb(&code, (int32_t)~0x0600FC00);
            bput(&code, 0x71);
            bput(&code, 0x20); buleb(&code, 8);
            bput(&code, 0x41); bsleb(&code, 0xE0);
            bput(&code, 0x71);
            bput(&code, 0x20); buleb(&code, 8);
            bput(&code, 0x41); bsleb(&code, 1);
            bput(&code, 0x74);
            bput(&code, 0x41); bsleb(&code, 0x1F);
            bput(&code, 0x71);
            bput(&code, 0x72);
            bput(&code, 0x22); buleb(&code, 8);
            bput(&code, 0x41); bsleb(&code, 3);
            bput(&code, 0x71);
            bput(&code, 0x41); bsleb(&code, 25);
            bput(&code, 0x74);
            bput(&code, 0x72);
            bput(&code, 0x20); buleb(&code, 8);
            bput(&code, 0x41); bsleb(&code, 0xFC);
            bput(&code, 0x71);
            bput(&code, 0x41); bsleb(&code, 8);
            bput(&code, 0x74);
            bput(&code, 0x72);
            bput(&code, 0x0B);
            bput(&code, 0x21); buleb(&code, 8);
            bput(&code, 0x20); buleb(&code, 0);
            bput(&code, 0x20); buleb(&code, 8);
            bput(&code, 0x36); buleb(&code, 2); buleb(&code, (uint32_t)OFF_XPSR);
        }
        pc = next;
        if (end)
            break;
        if (i + 1 == block->nops)
            emit_set_pc(&code, next);
    }

    if (loops) {
        bput(&code, 0x20); buleb(&code, 6);
        bput(&code, 0x41); bsleb(&code, block->insns);
        bput(&code, 0x6A);
        bput(&code, 0x22); buleb(&code, 6);
        /* Leave the loop when the branch did not return to this block. */
        bput(&code, 0x20); buleb(&code, 0);
        bput(&code, 0x28); buleb(&code, 2); buleb(&code, OFF_PC);
        bput(&code, 0x41); bsleb(&code, (int32_t)block->pc);
        bput(&code, 0x47); /* ne */
        bput(&code, 0x0D); buleb(&code, 1);
        /* Leave when another iteration would pass the slice budget. */
        bput(&code, 0x20); buleb(&code, 6);
        bput(&code, 0x41); bsleb(&code, block->insns);
        bput(&code, 0x6A);
        bput(&code, 0x20); buleb(&code, 1);
        bput(&code, 0x4B); /* gt_u */
        bput(&code, 0x0D); buleb(&code, 1);
        bput(&code, 0x20); buleb(&code, 0);
        bput(&code, 0x28); buleb(&code, 2); buleb(&code, (uint32_t)OFF_FAULT);
        bput(&code, 0x0D); buleb(&code, 1);
        bput(&code, 0x0C); buleb(&code, 0); /* continue */
        bput(&code, 0x0B);
        bput(&code, 0x0B);
        bput(&code, 0x20); buleb(&code, 6);
    } else {
        bput(&code, 0x41); bsleb(&code, block->insns);
    }
    bput(&code, 0x0B);

    Buf mod = {0};
    const uint8_t header[] = {0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00};
    for (size_t i = 0; i < sizeof(header); i++)
        bput(&mod, header[i]);

    /* type section: read/vfp, write, run, fmaf */
    Buf types = {0};
    buleb(&types, 4);
    bput(&types, 0x60);
    buleb(&types, 3); bput(&types, 0x7F); bput(&types, 0x7F); bput(&types, 0x7F);
    buleb(&types, 1); bput(&types, 0x7F);
    bput(&types, 0x60);
    buleb(&types, 4); bput(&types, 0x7F); bput(&types, 0x7F); bput(&types, 0x7F); bput(&types, 0x7F);
    buleb(&types, 1); bput(&types, 0x7F);
    bput(&types, 0x60);
    buleb(&types, 2); bput(&types, 0x7F); bput(&types, 0x7F);
    buleb(&types, 1); bput(&types, 0x7F);
    bput(&types, 0x60);
    buleb(&types, 3); bput(&types, 0x7D); bput(&types, 0x7D); bput(&types, 0x7D);
    buleb(&types, 1); bput(&types, 0x7D);
    bput(&mod, 1); buleb(&mod, (uint32_t)types.len);
    for (int i = 0; i < types.len; i++) bput(&mod, types.data[i]);

    /* import memory + read, write, vfp, fmaf */
    Buf imports = {0};
    buleb(&imports, 5);
    buleb(&imports, 1); bput(&imports, 'e');
    buleb(&imports, 1); bput(&imports, 'm');
    bput(&imports, 0x02); bput(&imports, 0x00); buleb(&imports, 2048);
    buleb(&imports, 1); bput(&imports, 'e');
    buleb(&imports, 1); bput(&imports, 'r');
    bput(&imports, 0x00); buleb(&imports, 0);
    buleb(&imports, 1); bput(&imports, 'e');
    buleb(&imports, 1); bput(&imports, 'w');
    bput(&imports, 0x00); buleb(&imports, 1);
    buleb(&imports, 1); bput(&imports, 'e');
    buleb(&imports, 1); bput(&imports, 'v');
    bput(&imports, 0x00); buleb(&imports, 0);
    buleb(&imports, 1); bput(&imports, 'e');
    buleb(&imports, 1); bput(&imports, 'f');
    bput(&imports, 0x00); buleb(&imports, 3);
    bput(&mod, 2); buleb(&mod, (uint32_t)imports.len);
    for (int i = 0; i < imports.len; i++) bput(&mod, imports.data[i]);

    bput(&mod, 3); buleb(&mod, 2); buleb(&mod, 1); buleb(&mod, 2);
    bput(&mod, 7); buleb(&mod, 7);
    buleb(&mod, 1); buleb(&mod, 3); bput(&mod, 'r'); bput(&mod, 'u'); bput(&mod, 'n');
    bput(&mod, 0x00); buleb(&mod, 4);

    Buf body = {0};
    buleb(&body, (uint32_t)code.len);
    for (int i = 0; i < code.len; i++) bput(&body, code.data[i]);
    bput(&mod, 10); buleb(&mod, (uint32_t)(body.len + 1));
    buleb(&mod, 1);
    for (int i = 0; i < body.len; i++) bput(&mod, body.data[i]);

    *out = mod;
    free(types.data);
    free(imports.data);
    free(code.data);
    free(body.data);
    return 0;
}

EM_JS(int, kf_wasm_install, (const uint8_t *bytes, int len), {
    try {
        const src = HEAPU8.subarray(bytes, bytes + len);
        const module = new WebAssembly.Module(src);
        const instance = new WebAssembly.Instance(module, {
            e: {
                m: wasmMemory,
                r: wasmExports.kf_jit_read,
                w: wasmExports.kf_jit_write,
                v: wasmExports.kf_jit_vfp,
                f: wasmExports.kf_jit_fmaf
            }
        });
        const table = wasmExports.__indirect_function_table;
        const index = table.length;
        table.grow(1);
        table.set(index, instance.exports.run);
        return index;
    } catch (err) {
        console.error('jit install failed', err);
        return -1;
    }
});

EMSCRIPTEN_KEEPALIVE
int kf_jit_read(KfCpu *cpu, uint32_t addr, int size)
{
    uint32_t value = 0;
    if (cpu->bus.read(cpu->bus.ctx, addr, size, &value) != 0) {
        cpu->fault = 1;
        snprintf(cpu->fault_msg, sizeof(cpu->fault_msg), "jit read fault pc=0x%08x", cpu->r[15]);
        return 0;
    }
    return (int)value;
}

EMSCRIPTEN_KEEPALIVE
int kf_jit_vfp(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    cpu->r[15] = pc;
    return kf_vfp_exec(cpu, insn, pc);
}

EMSCRIPTEN_KEEPALIVE
float kf_jit_fmaf(float a, float b, float c)
{
    return fmaf(a, b, c);
}

EMSCRIPTEN_KEEPALIVE
int kf_jit_write(KfCpu *cpu, uint32_t addr, int size, uint32_t value)
{
    if (cpu->bus.write(cpu->bus.ctx, addr, size, value) != 0) {
        cpu->fault = 1;
        snprintf(cpu->fault_msg, sizeof(cpu->fault_msg), "jit write fault pc=0x%08x", cpu->r[15]);
        return -1;
    }
    return 0;
}

static int install_block(JitBlock *block)
{
    Buf mod = {0};
    if (compile_block(block, &mod) != 0)
        return -1;
    int slot = kf_wasm_install(mod.data, mod.len);
    if (slot < 0) {
        fprintf(stderr, "jit compile pc=0x%08x nops=%d\n", block->pc, block->nops);
        for (int i = 0; i < block->nops; i++)
            fprintf(stderr, "  op=%d rd=%d rn=%d rm=%d imm=0x%x cond=%d pc=0x%08x\n",
                    block->ops[i].op, block->ops[i].rd, block->ops[i].rn, block->ops[i].rm,
                    block->ops[i].imm, block->ops[i].cond, block->ops[i].pc);
        free(mod.data);
        return -1;
    }
    free(mod.data);
    block->slot = slot;
    block->compiled = 1;
    g_compiled++;
    return 0;
}

#endif /* __EMSCRIPTEN__ */

static JitBlock *lookup(uint32_t pc)
{
    uint32_t slot = (pc >> 1) % JIT_SLOTS;
    for (int i = 0; i < JIT_SLOTS; i++) {
        JitBlock *block = &g_blocks[(slot + (uint32_t)i) % JIT_SLOTS];
        if (block->hits == 0) {
            block->pc = pc;
            return block;
        }
        if (block->pc == pc)
            return block;
    }
    return NULL;
}

int kf_jit_blocks_compiled(void) { return g_compiled; }
int kf_jit_blocks_executed(void) { return g_executed; }
int kf_jit_blocks_chained(void) { return g_chained; }
int kf_jit_interp_insns(void) { return g_interp_insns; }
int kf_jit_compiled_insns(void) { return g_jit_insns; }

void kf_jit_reset(void)
{
    memset(g_blocks, 0, sizeof(g_blocks));
    g_compiled = 0;
    g_executed = 0;
    g_chained = 0;
    g_interp_insns = 0;
    g_jit_insns = 0;
    kf_jit_reset_interp_profile();
}

void kf_jit_reset_interp_profile(void)
{
    memset(g_ipc_pc, 0, sizeof(g_ipc_pc));
    memset(g_ipc_hits, 0, sizeof(g_ipc_hits));
}

void kf_jit_print_interp_profile(void)
{
    uint32_t total = 0;
    for (int i = 0; i < 4096; i++)
        total += g_ipc_hits[i];
    fprintf(stderr, "interp profile total=%u\n", total);
    for (int n = 0; n < 12; n++) {
        uint32_t best = 0;
        int slot = -1;
        for (int i = 0; i < 4096; i++) {
            if (g_ipc_hits[i] > best) {
                best = g_ipc_hits[i];
                slot = i;
            }
        }
        if (slot < 0 || best == 0)
            break;
        printf("interp_hot pc=0x%08x hits=%u\n", g_ipc_pc[slot], best);
        g_ipc_hits[slot] = 0;
    }
}

int kf_jit_block_compiled(uint32_t pc)
{
    JitBlock *block = lookup(pc);
    return block && block->pc == pc && block->compiled > 0;
}

int kf_jit_run(KfInterp *m, int count)
{
    KfCpu *cpu = kfi_cpu(m);
    int done = 0;
#ifdef __EMSCRIPTEN__
    bind_plain(m);
#endif
    while (done < count) {
        kfi_service_exc_return(m);
        if (kfi_spi_fast(m)) {
            done++;
            continue;
        }
        uint32_t pc = cpu->r[15] & ~1u;
        JitBlock *block = lookup(pc);
#ifdef __EMSCRIPTEN__
        if (block && (cpu->xpsr & 0x0600FC00u) == 0) {
            block->hits++;
            if (!block->compiled && block->hits >= JIT_HOT && g_compiled < 4096) {
                if (build_block(cpu, block) != 0 || install_block(block) != 0)
                    block->compiled = -1;
            }
            if (block->compiled > 0 && done + block->insns <= count) {
                uint32_t before = cpu->r[15];
                int n = ((int (*)(KfCpu *, int))(uintptr_t)block->slot)(cpu, count - done);
                if (cpu->fault)
                    return -1;
                if ((cpu->r[15] & ~1u) == (before & ~1u) && block->ops[block->nops - 1].op != OP_B &&
                    block->ops[block->nops - 1].op != OP_BCOND &&
                    block->ops[block->nops - 1].op != OP_CBZ &&
                    block->ops[block->nops - 1].op != OP_BX &&
                    block->ops[block->nops - 1].op != OP_BL &&
                    !(block->ops[block->nops - 1].op == OP_POP &&
                      (block->ops[block->nops - 1].imm & 0x100u))) {
                    /* A compiled block that does not move PC would spin forever. */
                    block->compiled = -1;
                } else {
                    g_executed++;
                    g_jit_insns += n > 0 ? n : block->insns;
                    done += n > 0 ? n : block->insns;
                    /* Stay in compiled code while the next PC is already translated. */
                    while (done < count) {
                        kfi_service_exc_return(m);
                        if (kfi_spi_fast(m)) {
                            done++;
                            break;
                        }
                        if ((cpu->xpsr & 0x0600FC00u) != 0)
                            break;
                        JitBlock *next = lookup(cpu->r[15] & ~1u);
                        if (!next || next->pc != (cpu->r[15] & ~1u) || next->compiled <= 0)
                            break;
                        if (done + next->insns > count)
                            break;
                        before = cpu->r[15];
                        n = ((int (*)(KfCpu *, int))(uintptr_t)next->slot)(cpu, count - done);
                        if (cpu->fault)
                            return -1;
                        if ((cpu->r[15] & ~1u) == (before & ~1u) && next->ops[next->nops - 1].op != OP_B &&
                            next->ops[next->nops - 1].op != OP_BCOND &&
                            next->ops[next->nops - 1].op != OP_CBZ &&
                            next->ops[next->nops - 1].op != OP_BX &&
                            next->ops[next->nops - 1].op != OP_BL &&
                            !(next->ops[next->nops - 1].op == OP_POP &&
                              (next->ops[next->nops - 1].imm & 0x100u))) {
                            next->compiled = -1;
                            break;
                        }
                        g_executed++;
                        g_chained++;
                        g_jit_insns += n > 0 ? n : next->insns;
                        done += n > 0 ? n : next->insns;
                    }
                    continue;
                }
            }
        }
#else
        (void)block;
#endif
        if (kf_cpu_step(cpu) != 0)
            return -1;
        g_interp_insns++;
        {
            uint32_t ipc = pc;
            uint32_t slot = (ipc >> 1) & 4095u;
            if (g_ipc_pc[slot] == ipc || g_ipc_hits[slot] == 0) {
                g_ipc_pc[slot] = ipc;
                g_ipc_hits[slot]++;
            }
        }
        done++;
    }
    return 0;
}
