/* VFPv5 interpreter for the Kickflasher Cortex-M7. */

#include "kf_cpu.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* VMLA rounds after the multiplication; only VFMA is fused. */
#pragma STDC FP_CONTRACT OFF

static void vfp_fault(KfCpu *cpu, const char *msg)
{
    cpu->fault = 1;
    snprintf(cpu->fault_msg, sizeof(cpu->fault_msg), "%s pc=0x%08x", msg, cpu->r[15]);
}

static uint32_t sreg(const KfCpu *cpu, int s)
{
    uint64_t d = cpu->d[s >> 1];
    return (s & 1) ? (uint32_t)(d >> 32) : (uint32_t)d;
}

static void set_sreg(KfCpu *cpu, int s, uint32_t value)
{
    uint64_t d = cpu->d[s >> 1];
    if (s & 1)
        d = (d & 0xFFFFFFFFull) | ((uint64_t)value << 32);
    else
        d = (d & 0xFFFFFFFF00000000ull) | value;
    cpu->d[s >> 1] = d;
}

static float sget(const KfCpu *cpu, int s)
{
    float f;
    uint32_t u = sreg(cpu, s);
    memcpy(&f, &u, 4);
    return f;
}

static void sput(KfCpu *cpu, int s, float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    set_sreg(cpu, s, u);
}

static double dget(const KfCpu *cpu, int d)
{
    double v;
    memcpy(&v, &cpu->d[d], 8);
    return v;
}

static void dput(KfCpu *cpu, int d, double v)
{
    memcpy(&cpu->d[d], &v, 8);
}

static int vfp_read(KfCpu *cpu, uint32_t addr, int size, uint32_t *out)
{
    if (cpu->bus.read(cpu->bus.ctx, addr, size, out) != 0) {
        vfp_fault(cpu, "vfp read fault");
        return -1;
    }
    return 0;
}

static int vfp_write(KfCpu *cpu, uint32_t addr, int size, uint32_t value)
{
    if (cpu->bus.write(cpu->bus.ctx, addr, size, value) != 0) {
        vfp_fault(cpu, "vfp write fault");
        return -1;
    }
    return 0;
}

static int load_s(KfCpu *cpu, uint32_t addr, int s)
{
    uint32_t value = 0;
    if (vfp_read(cpu, addr, 4, &value) != 0)
        return -1;
    set_sreg(cpu, s, value);
    return 0;
}

static int store_s(KfCpu *cpu, uint32_t addr, int s)
{
    return vfp_write(cpu, addr, 4, sreg(cpu, s));
}

static int load_d(KfCpu *cpu, uint32_t addr, int d)
{
    uint32_t lo = 0, hi = 0;
    if (vfp_read(cpu, addr, 4, &lo) != 0 || vfp_read(cpu, addr + 4u, 4, &hi) != 0)
        return -1;
    cpu->d[d] = (uint64_t)lo | ((uint64_t)hi << 32);
    return 0;
}

static int store_d(KfCpu *cpu, uint32_t addr, int d)
{
    uint32_t lo = (uint32_t)cpu->d[d];
    uint32_t hi = (uint32_t)(cpu->d[d] >> 32);
    if (vfp_write(cpu, addr, 4, lo) != 0 || vfp_write(cpu, addr + 4u, 4, hi) != 0)
        return -1;
    return 0;
}

static void set_fpscr_nzcv(KfCpu *cpu, int n, int z, int c, int v)
{
    cpu->fpscr &= 0x0FFFFFFFu;
    if (n) cpu->fpscr |= 0x80000000u;
    if (z) cpu->fpscr |= 0x40000000u;
    if (c) cpu->fpscr |= 0x20000000u;
    if (v) cpu->fpscr |= 0x10000000u;
}

static void vcmp_f32(KfCpu *cpu, float a, float b)
{
    if (isnan(a) || isnan(b))
        set_fpscr_nzcv(cpu, 0, 0, 1, 1);
    else if (a == b)
        set_fpscr_nzcv(cpu, 0, 1, 1, 0);
    else if (a < b)
        set_fpscr_nzcv(cpu, 1, 0, 0, 0);
    else
        set_fpscr_nzcv(cpu, 0, 0, 1, 0);
}

static void vcmp_f64(KfCpu *cpu, double a, double b)
{
    if (isnan(a) || isnan(b))
        set_fpscr_nzcv(cpu, 0, 0, 1, 1);
    else if (a == b)
        set_fpscr_nzcv(cpu, 0, 1, 1, 0);
    else if (a < b)
        set_fpscr_nzcv(cpu, 1, 0, 0, 0);
    else
        set_fpscr_nzcv(cpu, 0, 0, 1, 0);
}

/* Float to integer the way the FPU does it: towards zero, NaN is 0, and
 * values outside the range stop at its ends. */
static uint32_t to_int(double v, int bits, int unsign)
{
    double top = unsign ? ldexp(1.0, bits) - 1.0 : ldexp(1.0, bits - 1) - 1.0;
    double bottom = unsign ? 0.0 : -ldexp(1.0, bits - 1);
    if (v != v)
        return 0;
    if (v >= top)
        v = top;
    if (v <= bottom)
        v = bottom;
    return unsign ? (uint32_t)v : (uint32_t)(int32_t)v;
}

static int vsel_passed(const KfCpu *cpu, int cc)
{
    int z = (cpu->xpsr & 0x40000000u) != 0;
    int v = (cpu->xpsr & 0x10000000u) != 0;
    int n = (cpu->xpsr & 0x80000000u) != 0;
    if (cc == 0)
        return z;
    if (cc == 1)
        return v;
    if (cc == 2)
        return n == v;
    return !z && n == v;
}

/* A quiet NaN loses to a number in VMAXNM and VMINNM. A signalling one does not. */
static int signals_f32(float v)
{
    uint32_t bits;
    memcpy(&bits, &v, 4);
    return v != v && !(bits & 0x00400000u);
}

static int signals_f64(double v)
{
    uint64_t bits;
    memcpy(&bits, &v, 8);
    return v != v && !(bits & 0x0008000000000000ull);
}

static float vmaxnm_f32(float a, float b)
{
    if (signals_f32(a) || signals_f32(b))
        return (float)NAN;
    if (isnan(a) && isnan(b))
        return a;
    if (isnan(a))
        return b;
    if (isnan(b))
        return a;
    if (a > b)
        return a;
    if (b > a)
        return b;
    return signbit(a) ? b : a;
}

static float vminnm_f32(float a, float b)
{
    if (signals_f32(a) || signals_f32(b))
        return (float)NAN;
    if (isnan(a) && isnan(b))
        return a;
    if (isnan(a))
        return b;
    if (isnan(b))
        return a;
    if (a < b)
        return a;
    if (b < a)
        return b;
    return signbit(a) ? a : b;
}

static double vmaxnm_f64(double a, double b)
{
    if (signals_f64(a) || signals_f64(b))
        return (double)NAN;
    if (isnan(a) && isnan(b))
        return a;
    if (isnan(a))
        return b;
    if (isnan(b))
        return a;
    if (a > b)
        return a;
    if (b > a)
        return b;
    return signbit(a) ? b : a;
}

static double vminnm_f64(double a, double b)
{
    if (signals_f64(a) || signals_f64(b))
        return (double)NAN;
    if (isnan(a) && isnan(b))
        return a;
    if (isnan(a))
        return b;
    if (isnan(b))
        return a;
    if (a < b)
        return a;
    if (b < a)
        return b;
    return signbit(a) ? a : b;
}

static float vrint_f32(float value, int mode)
{
    if (mode == 0)
        return roundf(value);
    if (mode == 1)
        return nearbyintf(value);
    if (mode == 2)
        return ceilf(value);
    return floorf(value);
}

static double vrint_f64(double value, int mode)
{
    if (mode == 0)
        return round(value);
    if (mode == 1)
        return nearbyint(value);
    if (mode == 2)
        return ceil(value);
    return floor(value);
}

static float vfp_imm_f32(uint32_t imm8)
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

static int exec_vfp_ldst(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t hw1 = insn >> 16;
    uint32_t hw2 = insn & 0xFFFFu;
    int p = (hw1 >> 8) & 1;
    int u = (hw1 >> 7) & 1;
    int dbit = (hw1 >> 6) & 1;
    int w = (hw1 >> 5) & 1;
    int l = (hw1 >> 4) & 1;
    int rn = hw1 & 0xF;
    int vd = (hw2 >> 12) & 0xF;
    int dbl = (hw2 >> 8) & 1;
    int imm8 = hw2 & 0xFF;
    int single = dbl ? (dbit << 4) | vd : (vd << 1) | dbit;
    int dreg = (dbit << 4) | vd;

    /* VLDM / VSTM / VPUSH / VPOP. VLDR/VSTR keep hw1 bit 5 clear. */
    if ((hw1 & 0x0F00u) == 0x0C00u || ((hw1 & 0x0F20u) == 0x0D20u)) {
        int count = imm8;
        uint32_t addr;
        if (p && !u && w) {
            /* VPUSH / VSTMDB: decrement before the transfer. */
            addr = cpu->r[rn] - (uint32_t)count * 4u;
        } else if (p && u && !w && rn == 13 && l) {
            addr = cpu->r[13];
        } else {
            addr = cpu->r[rn];
        }
        if (rn == 15)
            addr = (pc + 4u) & ~3u;
        if (dbl) {
            int regs = count / 2;
            for (int i = 0; i < regs; i++) {
                if (l) {
                    if (load_d(cpu, addr, dreg + i) != 0) return -1;
                } else {
                    if (store_d(cpu, addr, dreg + i) != 0) return -1;
                }
                addr += 8;
            }
        } else {
            for (int i = 0; i < count; i++) {
                if (l) {
                    if (load_s(cpu, addr, single + i) != 0) return -1;
                } else {
                    if (store_s(cpu, addr, single + i) != 0) return -1;
                }
                addr += 4;
            }
        }
        if (p && u && w)
            cpu->r[rn] = addr; /* VPOP / VLDMIA writeback */
        else if (!p && u && w)
            cpu->r[rn] = addr;
        else if (p && !u && w)
            cpu->r[rn] = cpu->r[rn] - (uint32_t)count * 4u;
        if (rn == 13 && p && u && !w && l)
            cpu->r[13] = addr;
        cpu->r[15] = pc + 4u;
        return 0;
    }

    uint32_t base = (rn == 15) ? ((pc + 4u) & ~3u) : cpu->r[rn];
    uint32_t offset = (uint32_t)imm8 << 2;
    uint32_t addr = u ? base + offset : base - offset;
    if (dbl) {
        if (l) {
            if (load_d(cpu, addr, dreg) != 0) return -1;
        } else {
            if (store_d(cpu, addr, dreg) != 0) return -1;
        }
    } else {
        if (l) {
            if (load_s(cpu, addr, single) != 0) return -1;
        } else {
            if (store_s(cpu, addr, single) != 0) return -1;
        }
    }
    cpu->r[15] = pc + 4u;
    return 0;
}

static int exec_vfp_dp(KfCpu *cpu, uint32_t insn, uint32_t pc)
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
    int sd = sz ? ((dbit << 4) | vd) : ((vd << 1) | dbit);
    int sn = sz ? ((n << 4) | vn) : ((vn << 1) | n);
    int sm = sz ? ((m << 4) | vm) : ((vm << 1) | m);
    int dd = (dbit << 4) | vd;
    int dn = (n << 4) | vn;
    int dm = (m << 4) | vm;
    /* Bit 6 of hw1 is the destination D bit, not part of the opcode. */
    uint32_t opc1 = ((hw1 >> 4) & 0xFu) & ~4u;

    /* VSEL, VMAXNM/VMINNM, and VRINT use the FE prefix. Decode them before
     * the EE three-register path, which otherwise treats them as VDIV. */
    if ((hw1 & 0xFF80u) == 0xFE00u && (hw2 & 0x0E50u) == 0x0A00u) {
        int take_n = vsel_passed(cpu, (int)((hw1 >> 4) & 3u));
        if (sz)
            dput(cpu, dd, take_n ? dget(cpu, dn) : dget(cpu, dm));
        else
            sput(cpu, sd, take_n ? sget(cpu, sn) : sget(cpu, sm));
        cpu->r[15] = pc + 4u;
        return 0;
    }
    if ((hw1 & 0xFFB0u) == 0xFE80u && (hw2 & 0x0E10u) == 0x0A00u) {
        int is_min = (hw2 >> 6) & 1;
        if (sz) {
            double a = dget(cpu, dn);
            double b = dget(cpu, dm);
            dput(cpu, dd, is_min ? vminnm_f64(a, b) : vmaxnm_f64(a, b));
        } else {
            float a = sget(cpu, sn);
            float b = sget(cpu, sm);
            sput(cpu, sd, is_min ? vminnm_f32(a, b) : vmaxnm_f32(a, b));
        }
        cpu->r[15] = pc + 4u;
        return 0;
    }
    if ((hw1 & 0xFFB0u) == 0xFEB0u && (hw2 & 0x0E50u) == 0x0A40u) {
        int mode = (int)(hw1 & 3u);
        if (sz)
            dput(cpu, dd, vrint_f64(dget(cpu, dm), mode));
        else
            sput(cpu, sd, vrint_f32(sget(cpu, sm), mode));
        cpu->r[15] = pc + 4u;
        return 0;
    }

    /* VMOV between core and single */
    if ((hw1 & 0x0FE0u) == 0x0E00u && (hw2 & 0x0F7Fu) == 0x0A10u) {
        int rt = (hw2 >> 12) & 0xF;
        int s = ((hw1 & 0xF) << 1) | ((hw2 >> 7) & 1);
        if (hw1 & 0x0010u)
            cpu->r[rt] = sreg(cpu, s);
        else
            set_sreg(cpu, s, cpu->r[rt]);
        cpu->r[15] = pc + 4u;
        return 0;
    }
    if ((hw1 & 0x0FEFu) == 0x0C40u && (hw2 & 0x00F0u) == 0x0B10u) {
        int rt = (hw2 >> 12) & 0xF;
        int rt2 = (hw2 >> 16) & 0xF;
        (void)rt2;
        int rt_hi = hw2 >> 12; /* unused, fields below */
        (void)rt_hi;
        int t = (hw2 >> 12) & 0xF;
        int t2 = (hw1 >> 0) & 0xF; /* wrong placeholder */
        (void)t;
        (void)t2;
    }
    if ((insn & 0xFFE00FD0u) == 0xEC400B10u || (insn & 0xFFE00FD0u) == 0xEC500B10u) {
        int to_core = (insn >> 20) & 1;
        int rt = (insn >> 12) & 0xF;
        int rt2 = (insn >> 16) & 0xF;
        int dm_reg = ((insn >> 5) & 1) << 4 | (insn & 0xF);
        if (to_core) {
            cpu->r[rt] = (uint32_t)cpu->d[dm_reg];
            cpu->r[rt2] = (uint32_t)(cpu->d[dm_reg] >> 32);
        } else {
            cpu->d[dm_reg] = (uint64_t)cpu->r[rt] | ((uint64_t)cpu->r[rt2] << 32);
        }
        cpu->r[15] = pc + 4u;
        return 0;
    }
    if ((hw1 & 0x0FFFu) == 0x0EF1u && (hw2 & 0x0FFFu) == 0x0A10u) {
        int rt = (hw2 >> 12) & 0xF;
        if (rt == 15)
            cpu->xpsr = (cpu->xpsr & 0x0FFFFFFFu) | (cpu->fpscr & 0xF0000000u);
        else
            cpu->r[rt] = cpu->fpscr;
        cpu->r[15] = pc + 4u;
        return 0;
    }
    if ((hw1 & 0x0FFFu) == 0x0EE1u && (hw2 & 0x0FFFu) == 0x0A10u) {
        int rt = (hw2 >> 12) & 0xF;
        cpu->fpscr = cpu->r[rt];
        cpu->r[15] = pc + 4u;
        return 0;
    }

    /* VMOV immediate */
    if ((hw1 & 0x0FB0u) == 0x0EB0u && (hw2 & 0x0EF0u) == 0x0A00u) {
        uint32_t imm8 = ((hw1 & 0xFu) << 4) | (hw2 & 0xFu);
        if (sz)
            dput(cpu, dd, (double)vfp_imm_f32(imm8));
        else
            sput(cpu, sd, vfp_imm_f32(imm8));
        cpu->r[15] = pc + 4u;
        return 0;
    }

    /* two-register ops: VMOV, VABS, VNEG, VSQRT, VCMP, VCVT */
    if ((hw1 & 0x0FB0u) == 0x0EB0u && (hw2 & 0x0040u) == 0x0040u) {
        uint32_t opc2 = hw1 & 0xFu;
        uint32_t opc3 = (hw2 >> 6) & 3u;
        if (opc2 == 0x0 && opc3 == 1) { /* VMOV reg */
            if (sz) dput(cpu, dd, dget(cpu, dm));
            else sput(cpu, sd, sget(cpu, sm));
        } else if (opc2 == 0x0 && opc3 == 3) { /* VABS */
            if (sz) dput(cpu, dd, fabs(dget(cpu, dm)));
            else sput(cpu, sd, fabsf(sget(cpu, sm)));
        } else if (opc2 == 0x1 && opc3 == 1) { /* VNEG */
            if (sz) dput(cpu, dd, -dget(cpu, dm));
            else sput(cpu, sd, -sget(cpu, sm));
        } else if (opc2 == 0x1 && opc3 == 3) { /* VSQRT */
            if (sz) dput(cpu, dd, sqrt(dget(cpu, dm)));
            else sput(cpu, sd, sqrtf(sget(cpu, sm)));
        } else if (opc2 == 0x4 && (opc3 & 1)) { /* VCMP / VCMPE */
            if (sz) vcmp_f64(cpu, dget(cpu, dd), dget(cpu, dm));
            else vcmp_f32(cpu, sget(cpu, sd), sget(cpu, sm));
        } else if (opc2 == 0x5 && (opc3 & 1)) { /* VCMP #0 */
            if (sz) vcmp_f64(cpu, dget(cpu, dd), 0.0);
            else vcmp_f32(cpu, sget(cpu, sd), 0.0f);
        } else if (opc2 == 0x7 && opc3 == 3) { /* VCVT f64<->f32 */
            if (sz)
                sput(cpu, (vd << 1) | dbit, (float)dget(cpu, dm));
            else
                dput(cpu, dd, (double)sget(cpu, sm));
        } else if (opc2 == 0x8 && (opc3 & 1)) { /* VCVT from an integer in a single register */
            uint32_t raw = sreg(cpu, (vm << 1) | m);
            int is_signed = opc3 == 3;
            if (sz) dput(cpu, dd, is_signed ? (double)(int32_t)raw : (double)raw);
            else sput(cpu, sd, is_signed ? (float)(int32_t)raw : (float)raw);
        } else if ((opc2 == 0xC || opc2 == 0xD) && opc3 == 3) { /* VCVT to an integer, towards zero */
            double v = sz ? dget(cpu, dm) : (double)sget(cpu, sm);
            set_sreg(cpu, (vd << 1) | dbit, to_int(v, 32, opc2 == 0xC));
        } else if ((opc2 & 0xAu) == 0xAu && (opc3 & 1u)) {
            /* VCVT between floating-point and fixed-point, in place. */
            int size = (hw2 & 0x80u) ? 32 : 16;
            int fbits = size - (int)(((hw2 & 0xFu) << 1) | ((hw2 >> 5) & 1u));
            int to_fixed = (opc2 & 0x4u) != 0;
            int unsign = (opc2 & 0x1u) != 0;
            uint32_t raw = sz ? (uint32_t)cpu->d[dd] : sreg(cpu, sd);
            if (!to_fixed) {
                double value;
                if (size == 16)
                    value = unsign ? (double)(uint16_t)raw : (double)(int16_t)raw;
                else
                    value = unsign ? (double)raw : (double)(int32_t)raw;
                value = ldexp(value, -fbits);
                if (sz) dput(cpu, dd, value);
                else sput(cpu, sd, (float)value);
            } else {
                double value = sz ? dget(cpu, dd) : (double)sget(cpu, sd);
                raw = to_int(ldexp(value, fbits), size, unsign);
                if (sz) /* sign- or zero-extended to the whole register */
                    cpu->d[dd] = unsign ? (uint64_t)raw : (uint64_t)(int64_t)(int32_t)raw;
                else
                    set_sreg(cpu, sd, raw);
            }
        } else {
            char buf[64];
            snprintf(buf, sizeof(buf), "vfp dp %04x %04x", hw1, hw2);
            vfp_fault(cpu, buf);
            return -1;
        }
        cpu->r[15] = pc + 4u;
        return 0;
    }

    /* three-register arithmetic */
    if ((hw2 & 0x0F00u) == 0x0A00u || (hw2 & 0x0F00u) == 0x0B00u) {
        if (sz) {
            double a = dget(cpu, dn);
            double b = dget(cpu, dm);
            double r = 0;
            if (opc1 == 0x0) r = op ? dget(cpu, dd) - a * b : dget(cpu, dd) + a * b;
            else if (opc1 == 0x1) r = op ? -dget(cpu, dd) - a * b : -dget(cpu, dd) + a * b;
            else if (opc1 == 0x2) r = op ? -(a * b) : (a * b);
            else if (opc1 == 0x3) r = op ? (a - b) : (a + b);
            else if (opc1 == 0x8 || opc1 == 0xC) r = a / b;
            else if (opc1 == 0xA) r = op ? fma(-a, b, dget(cpu, dd)) : fma(a, b, dget(cpu, dd));
            else if (opc1 == 0x9) r = op ? fma(-a, b, -dget(cpu, dd)) : fma(a, b, -dget(cpu, dd));
            else {
                char buf[64];
                snprintf(buf, sizeof(buf), "vfp arith %04x %04x", hw1, hw2);
                vfp_fault(cpu, buf);
                return -1;
            }
            dput(cpu, dd, r);
        } else {
            float a = sget(cpu, sn);
            float b = sget(cpu, sm);
            float r = 0;
            if (opc1 == 0x0) r = op ? sget(cpu, sd) - a * b : sget(cpu, sd) + a * b;
            else if (opc1 == 0x1) r = op ? -sget(cpu, sd) - a * b : -sget(cpu, sd) + a * b;
            else if (opc1 == 0x2) r = op ? -(a * b) : (a * b);
            else if (opc1 == 0x3) r = op ? (a - b) : (a + b);
            else if (opc1 == 0x8 || opc1 == 0xC) r = a / b;
            else if (opc1 == 0xA) r = op ? fmaf(-a, b, sget(cpu, sd)) : fmaf(a, b, sget(cpu, sd));
            else if (opc1 == 0x9) r = op ? fmaf(-a, b, -sget(cpu, sd)) : fmaf(a, b, -sget(cpu, sd));
            else {
                char buf[64];
                snprintf(buf, sizeof(buf), "vfp arith %04x %04x", hw1, hw2);
                vfp_fault(cpu, buf);
                return -1;
            }
            sput(cpu, sd, r);
        }
        cpu->r[15] = pc + 4u;
        return 0;
    }

    /* VFPv4 fused multiply: FE prefix */
    if ((hw1 & 0xFF00u) == 0xFE00u) {
        char buf[64];
        snprintf(buf, sizeof(buf), "vfp fused %04x %04x", hw1, hw2);
        vfp_fault(cpu, buf);
        return -1;
    }

    char buf[64];
    snprintf(buf, sizeof(buf), "vfp %04x %04x", hw1, hw2);
    vfp_fault(cpu, buf);
    return -1;
}

int kf_vfp_exec(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t hw1 = insn >> 16;
    /* VMOV between two core registers and a double uses the 0xEC4/0xEC5
     * encodings, which otherwise look like VSTM/VLDM. */
    if ((insn & 0xFFE00FD0u) == 0xEC400B10u || (insn & 0xFFE00FD0u) == 0xEC500B10u)
        return exec_vfp_dp(cpu, insn, pc);
    if ((hw1 & 0x0F00u) == 0x0C00u || (hw1 & 0x0F00u) == 0x0D00u)
        return exec_vfp_ldst(cpu, insn, pc);
    return exec_vfp_dp(cpu, insn, pc);
}
