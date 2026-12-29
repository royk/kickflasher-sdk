/* Thumb / Thumb-2 interpreter for the Kickflasher Cortex-M7.
 *
 * Integer instructions used by the stock firmware are executed here.
 * VFP encodings stop with a fault until the VFP unit is filled in.
 */

#include "kf_cpu.h"

#include <stdio.h>
#include <string.h>

#define XPSR_N 0x80000000u
#define XPSR_Z 0x40000000u
#define XPSR_C 0x20000000u
#define XPSR_V 0x10000000u
#define XPSR_T 0x01000000u

static void fault(KfCpu *cpu, const char *msg)
{
    cpu->fault = 1;
    snprintf(cpu->fault_msg, sizeof(cpu->fault_msg), "%s pc=0x%08x", msg, cpu->r[15]);
}

static uint32_t align4(uint32_t value)
{
    return value & ~3u;
}

static uint32_t read_reg(const KfCpu *cpu, int reg, uint32_t pc, int wide)
{
    if (reg == 15)
        return align4(pc + 4u);
    (void)wide;
    return cpu->r[reg];
}

static int bus_read(KfCpu *cpu, uint32_t addr, int size, uint32_t *out)
{
    if (cpu->bus.read(cpu->bus.ctx, addr, size, out) != 0) {
        fault(cpu, "read fault");
        return -1;
    }
    return 0;
}

static int bus_write(KfCpu *cpu, uint32_t addr, int size, uint32_t value)
{
    if (cpu->bus.write(cpu->bus.ctx, addr, size, value) != 0) {
        fault(cpu, "write fault");
        return -1;
    }
    return 0;
}

static uint32_t fetch16(KfCpu *cpu, uint32_t addr)
{
    uint32_t value = 0;
    if (bus_read(cpu, addr, 2, &value) != 0)
        return 0;
    return value & 0xFFFFu;
}

static int in_it(const KfCpu *cpu)
{
    return (cpu->xpsr & 0x0600FC00u) != 0;
}

static int it_cond(const KfCpu *cpu)
{
    uint32_t it = ((cpu->xpsr >> 8) & 0xFCu) | ((cpu->xpsr >> 25) & 0x3u);
    return (int)(it >> 4);
}

static int cond_passed(const KfCpu *cpu, int cond)
{
    int n = (cpu->xpsr & XPSR_N) != 0;
    int z = (cpu->xpsr & XPSR_Z) != 0;
    int c = (cpu->xpsr & XPSR_C) != 0;
    int v = (cpu->xpsr & XPSR_V) != 0;
    switch (cond) {
    case 0: return z;
    case 1: return !z;
    case 2: return c;
    case 3: return !c;
    case 4: return n;
    case 5: return !n;
    case 6: return v;
    case 7: return !v;
    case 8: return c && !z;
    case 9: return !c || z;
    case 10: return n == v;
    case 11: return n != v;
    case 12: return !z && n == v;
    case 13: return z || n != v;
    default: return 1;
    }
}

static void it_advance(KfCpu *cpu)
{
    uint32_t it = ((cpu->xpsr >> 8) & 0xFCu) | ((cpu->xpsr >> 25) & 0x3u);
    if ((it & 7u) == 0) {
        cpu->xpsr &= ~0x0600FC00u;
        return;
    }
    it = (it & 0xE0u) | ((it << 1) & 0x1Fu);
    cpu->xpsr &= ~0x0600FC00u;
    cpu->xpsr |= (it & 0x3u) << 25;
    cpu->xpsr |= (it & 0xFCu) << 8;
}

static void set_nz(KfCpu *cpu, uint32_t result)
{
    cpu->xpsr &= ~(XPSR_N | XPSR_Z);
    if (result & 0x80000000u)
        cpu->xpsr |= XPSR_N;
    if (result == 0)
        cpu->xpsr |= XPSR_Z;
}

static void set_nzcv(KfCpu *cpu, uint32_t result, int carry, int overflow)
{
    set_nz(cpu, result);
    cpu->xpsr &= ~(XPSR_C | XPSR_V);
    if (carry)
        cpu->xpsr |= XPSR_C;
    if (overflow)
        cpu->xpsr |= XPSR_V;
}

static uint32_t add_with_carry(KfCpu *cpu, uint32_t a, uint32_t b, uint32_t carry_in, int setflags)
{
    uint64_t usum = (uint64_t)a + (uint64_t)b + (uint64_t)carry_in;
    int64_t ssum = (int64_t)(int32_t)a + (int64_t)(int32_t)b + (int64_t)carry_in;
    uint32_t result = (uint32_t)usum;
    if (setflags)
        set_nzcv(cpu, result, usum > 0xFFFFFFFFull, ssum > 2147483647ll || ssum < -2147483648ll);
    return result;
}

static uint32_t shift_c(uint32_t value, int type, int amount, int carry_in, int *carry_out)
{
    *carry_out = carry_in;
    if (amount == 0)
        return value;
    switch (type) {
    case 0: /* LSL */
        if (amount < 32) {
            *carry_out = (value >> (32 - amount)) & 1u;
            return value << amount;
        }
        if (amount == 32) {
            *carry_out = value & 1u;
            return 0;
        }
        *carry_out = 0;
        return 0;
    case 1: /* LSR */
        if (amount < 32) {
            *carry_out = (value >> (amount - 1)) & 1u;
            return value >> amount;
        }
        if (amount == 32) {
            *carry_out = (value >> 31) & 1u;
            return 0;
        }
        *carry_out = 0;
        return 0;
    case 2: /* ASR */
        if (amount < 32) {
            *carry_out = (value >> (amount - 1)) & 1u;
            return (uint32_t)((int32_t)value >> amount);
        }
        *carry_out = (value >> 31) & 1u;
        return (value & 0x80000000u) ? 0xFFFFFFFFu : 0;
    default: /* ROR */
        amount &= 31;
        if (amount == 0) {
            *carry_out = (value >> 31) & 1u;
            return value;
        }
        *carry_out = (value >> (amount - 1)) & 1u;
        return (value >> amount) | (value << (32 - amount));
    }
}

static uint32_t thumb_expand_imm(uint32_t imm12, int carry_in, int *carry_out)
{
    uint32_t unrot = imm12 & 0xFFu;
    if ((imm12 >> 10) == 0) {
        switch ((imm12 >> 8) & 3u) {
        case 0:
            *carry_out = carry_in;
            return unrot;
        case 1:
            *carry_out = carry_in;
            return unrot | (unrot << 16);
        case 2:
            *carry_out = carry_in;
            return (unrot << 8) | (unrot << 24);
        default:
            *carry_out = carry_in;
            return unrot | (unrot << 8) | (unrot << 16) | (unrot << 24);
        }
    }
    uint32_t value = 0x80u | (imm12 & 0x7Fu);
    int rot = (int)(imm12 >> 7);
    return shift_c(value, 3, rot, carry_in, carry_out);
}

static int decode_imm_shift(uint32_t insn, int *type, int *amount)
{
    uint32_t imm3 = (insn >> 12) & 7u;
    uint32_t imm2 = (insn >> 6) & 3u;
    uint32_t imm5 = (imm3 << 2) | imm2;
    *type = (int)((insn >> 4) & 3u);
    if (*type == 0) {
        *amount = (int)imm5;
        return 0;
    }
    if (*type == 3 && imm5 == 0) {
        *amount = 0; /* RRX encoded as type 3 amount 0 */
        return 0;
    }
    *amount = imm5 == 0 ? 32 : (int)imm5;
    return 0;
}

static void write_rd(KfCpu *cpu, int rd, uint32_t value, uint32_t next_pc)
{
    if (rd == 15) {
        cpu->r[15] = value & ~1u;
        return;
    }
    cpu->r[rd] = value;
    cpu->r[15] = next_pc;
}

static int load_imm(KfCpu *cpu, uint32_t addr, int size, int sign, uint32_t *out)
{
    uint32_t value = 0;
    if (bus_read(cpu, addr, size, &value) != 0)
        return -1;
    if (sign) {
        if (size == 1)
            value = (uint32_t)(int32_t)(int8_t)value;
        else if (size == 2)
            value = (uint32_t)(int32_t)(int16_t)value;
    }
    *out = value;
    return 0;
}

static int exec_thumb16(KfCpu *cpu, uint16_t insn, uint32_t pc)
{
    uint32_t next = pc + 2u;
    uint32_t op = insn >> 10;

    if ((insn & 0xF800u) == 0x0000u || (insn & 0xF800u) == 0x0800u ||
        (insn & 0xF800u) == 0x1000u) {
        int rd = insn & 7;
        int rm = (insn >> 3) & 7;
        int imm5 = (insn >> 6) & 0x1F;
        int type = (insn >> 11) & 3;
        int amount = imm5;
        if (type != 0 && amount == 0)
            amount = 32;
        int carry = (cpu->xpsr & XPSR_C) != 0;
        uint32_t result = shift_c(cpu->r[rm], type, amount, carry, &carry);
        cpu->r[rd] = result;
        set_nz(cpu, result);
        cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0);
        cpu->r[15] = next;
        return 0;
    }

    if ((insn & 0xF800u) == 0x1800u) {
        int rd = insn & 7;
        int rn = (insn >> 3) & 7;
        int rm_or_imm = (insn >> 6) & 7;
        int sub = (insn >> 9) & 1;
        int imm = (insn >> 10) & 1;
        uint32_t rhs = imm ? (uint32_t)rm_or_imm : cpu->r[rm_or_imm];
        cpu->r[rd] = sub ? add_with_carry(cpu, cpu->r[rn], ~rhs, 1, 1)
                         : add_with_carry(cpu, cpu->r[rn], rhs, 0, 1);
        cpu->r[15] = next;
        return 0;
    }

    if ((insn & 0xE000u) == 0x2000u) {
        int rd = (insn >> 8) & 7;
        uint32_t imm = insn & 0xFFu;
        int kind = (insn >> 11) & 3;
        if (kind == 0) {
            cpu->r[rd] = imm;
            set_nz(cpu, imm);
        } else if (kind == 1) {
            add_with_carry(cpu, cpu->r[rd], ~imm, 1, 1);
        } else if (kind == 2) {
            cpu->r[rd] = add_with_carry(cpu, cpu->r[rd], imm, 0, 1);
        } else {
            cpu->r[rd] = add_with_carry(cpu, cpu->r[rd], ~imm, 1, 1);
        }
        cpu->r[15] = next;
        return 0;
    }

    if ((insn & 0xFC00u) == 0x4000u) {
        int rd = insn & 7;
        int rm = (insn >> 3) & 7;
        int op4 = (insn >> 6) & 0xF;
        uint32_t a = cpu->r[rd];
        uint32_t b = cpu->r[rm];
        uint32_t result = 0;
        int carry = (cpu->xpsr & XPSR_C) != 0;
        switch (op4) {
        case 0: result = a & b; set_nz(cpu, result); cpu->r[rd] = result; break;
        case 1: result = a ^ b; set_nz(cpu, result); cpu->r[rd] = result; break;
        case 2:
            result = shift_c(a, 0, (int)(b & 0xFFu), carry, &carry);
            cpu->r[rd] = result; set_nz(cpu, result);
            cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0);
            break;
        case 3:
            result = shift_c(a, 1, (int)(b & 0xFFu), carry, &carry);
            cpu->r[rd] = result; set_nz(cpu, result);
            cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0);
            break;
        case 4:
            result = shift_c(a, 2, (int)(b & 0xFFu), carry, &carry);
            cpu->r[rd] = result; set_nz(cpu, result);
            cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0);
            break;
        case 5:
            cpu->r[rd] = add_with_carry(cpu, a, b, (uint32_t)carry, 1);
            break;
        case 6:
            cpu->r[rd] = add_with_carry(cpu, a, ~b, (uint32_t)carry, 1);
            break;
        case 7:
            result = shift_c(a, 3, (int)(b & 0xFFu), carry, &carry);
            cpu->r[rd] = result; set_nz(cpu, result);
            cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0);
            break;
        case 8: set_nz(cpu, a & b); break;
        case 9:
            cpu->r[rd] = add_with_carry(cpu, ~a, b, 1, 1); /* RSB rd, rn? 16-bit RSB is rd = 0 - rm, and rd is also rn */
            /* Thumb RSB: RD = 0 - RM, RM is bits 5:3, RD bits 2:0. a above is rd. */
            cpu->r[rd] = add_with_carry(cpu, 0, ~b, 1, 1);
            break;
        case 10: add_with_carry(cpu, a, ~b, 1, 1); break;
        case 11: add_with_carry(cpu, a, b, 0, 1); break;
        case 12: result = a | b; set_nz(cpu, result); cpu->r[rd] = result; break;
        case 13: result = a * b; set_nz(cpu, result); cpu->r[rd] = result; break;
        case 14: result = a & ~b; set_nz(cpu, result); cpu->r[rd] = result; break;
        default: result = ~b; set_nz(cpu, result); cpu->r[rd] = result; break;
        }
        cpu->r[15] = next;
        return 0;
    }

    if ((insn & 0xFC00u) == 0x4400u) {
        int rd = (insn & 7) | ((insn >> 4) & 8);
        int rm = (insn >> 3) & 0xF;
        int op2 = (insn >> 8) & 3;
        uint32_t rm_val = read_reg(cpu, rm, pc, 0);
        uint32_t rd_val = read_reg(cpu, rd, pc, 0);
        if (op2 == 0) {
            uint32_t result = rd_val + rm_val;
            if (rd == 15) {
                cpu->r[15] = result & ~1u;
                return 0;
            }
            cpu->r[rd] = result;
        } else if (op2 == 1) {
            add_with_carry(cpu, rd_val, ~rm_val, 1, 1);
        } else if (op2 == 2) {
            if (rd == 15) {
                cpu->r[15] = rm_val & ~1u;
                return 0;
            }
            cpu->r[rd] = rm_val;
        } else {
            if ((insn & 0x0080u) == 0) {
                cpu->r[15] = rm_val & ~1u;
                return 0;
            }
            cpu->r[14] = next | 1u;
            cpu->r[15] = rm_val & ~1u;
            return 0;
        }
        cpu->r[15] = next;
        return 0;
    }

    if ((insn & 0xF800u) == 0x4800u) {
        int rt = (insn >> 8) & 7;
        uint32_t addr = align4(pc + 4u) + ((uint32_t)(insn & 0xFFu) << 2);
        uint32_t value = 0;
        if (load_imm(cpu, addr, 4, 0, &value) != 0)
            return -1;
        cpu->r[rt] = value;
        cpu->r[15] = next;
        return 0;
    }

    if ((insn & 0xF000u) == 0x5000u) {
        int rt = insn & 7;
        int rn = (insn >> 3) & 7;
        int rm = (insn >> 6) & 7;
        int opb = (insn >> 9) & 7;
        uint32_t addr = cpu->r[rn] + cpu->r[rm];
        uint32_t value = 0;
        if (opb == 0) {
            if (bus_write(cpu, addr, 4, cpu->r[rt]) != 0) return -1;
        } else if (opb == 1) {
            if (bus_write(cpu, addr, 2, cpu->r[rt]) != 0) return -1;
        } else if (opb == 2) {
            if (bus_write(cpu, addr, 1, cpu->r[rt]) != 0) return -1;
        } else if (opb == 3) {
            if (load_imm(cpu, addr, 1, 1, &value) != 0) return -1;
            cpu->r[rt] = value;
        } else if (opb == 4) {
            if (load_imm(cpu, addr, 4, 0, &value) != 0) return -1;
            cpu->r[rt] = value;
        } else if (opb == 5) {
            if (load_imm(cpu, addr, 2, 0, &value) != 0) return -1;
            cpu->r[rt] = value;
        } else if (opb == 6) {
            if (load_imm(cpu, addr, 1, 0, &value) != 0) return -1;
            cpu->r[rt] = value;
        } else {
            if (load_imm(cpu, addr, 2, 1, &value) != 0) return -1;
            cpu->r[rt] = value;
        }
        cpu->r[15] = next;
        return 0;
    }

    if ((insn & 0xE000u) == 0x6000u) {
        int rt = insn & 7;
        int rn = (insn >> 3) & 7;
        int imm = (insn >> 6) & 0x1F;
        int byte = (insn >> 12) & 1;
        int load = (insn >> 11) & 1;
        uint32_t addr = cpu->r[rn] + (byte ? (uint32_t)imm : ((uint32_t)imm << 2));
        uint32_t value = 0;
        if (!load) {
            if (bus_write(cpu, addr, byte ? 1 : 4, cpu->r[rt]) != 0) return -1;
        } else {
            if (load_imm(cpu, addr, byte ? 1 : 4, 0, &value) != 0) return -1;
            cpu->r[rt] = value;
        }
        cpu->r[15] = next;
        return 0;
    }

    if ((insn & 0xF000u) == 0x8000u) {
        int rt = insn & 7;
        int rn = (insn >> 3) & 7;
        int imm = (insn >> 6) & 0x1F;
        int load = (insn >> 11) & 1;
        uint32_t addr = cpu->r[rn] + ((uint32_t)imm << 1);
        uint32_t value = 0;
        if (!load) {
            if (bus_write(cpu, addr, 2, cpu->r[rt]) != 0) return -1;
        } else {
            if (load_imm(cpu, addr, 2, 0, &value) != 0) return -1;
            cpu->r[rt] = value;
        }
        cpu->r[15] = next;
        return 0;
    }

    if ((insn & 0xF000u) == 0x9000u) {
        int rt = (insn >> 8) & 7;
        int load = (insn >> 11) & 1;
        uint32_t addr = cpu->r[13] + ((uint32_t)(insn & 0xFFu) << 2);
        uint32_t value = 0;
        if (!load) {
            if (bus_write(cpu, addr, 4, cpu->r[rt]) != 0) return -1;
        } else {
            if (load_imm(cpu, addr, 4, 0, &value) != 0) return -1;
            cpu->r[rt] = value;
        }
        cpu->r[15] = next;
        return 0;
    }

    if ((insn & 0xF000u) == 0xA000u) {
        int rd = (insn >> 8) & 7;
        uint32_t imm = (uint32_t)(insn & 0xFFu) << 2;
        if (insn & 0x0800u)
            cpu->r[rd] = cpu->r[13] + imm;
        else
            cpu->r[rd] = align4(pc + 4u) + imm;
        cpu->r[15] = next;
        return 0;
    }

    if ((insn & 0xF000u) == 0xB000u) {
        if ((insn & 0xFF00u) == 0xB000u) {
            uint32_t imm = (uint32_t)(insn & 0x7Fu) << 2;
            cpu->r[13] = (insn & 0x80u) ? cpu->r[13] - imm : cpu->r[13] + imm;
            cpu->r[15] = next;
            return 0;
        }
        if ((insn & 0xF500u) == 0xB100u) {
            int rn = insn & 7;
            uint32_t imm = ((uint32_t)(insn & 0xF8u) >> 2) | ((insn & 0x0200u) >> 3);
            int nonzero = (insn & 0x0800u) != 0;
            int take = nonzero ? cpu->r[rn] != 0 : cpu->r[rn] == 0;
            cpu->r[15] = take ? pc + 4u + imm : next;
            return 0;
        }
        if ((insn & 0xFFC0u) == 0xB200u || (insn & 0xFFC0u) == 0xB240u ||
            (insn & 0xFFC0u) == 0xB280u || (insn & 0xFFC0u) == 0xB2C0u) {
            int rd = insn & 7;
            int rm = (insn >> 3) & 7;
            uint32_t value = cpu->r[rm];
            if ((insn & 0xFFC0u) == 0xB200u)
                value = (uint32_t)(int32_t)(int16_t)value;
            else if ((insn & 0xFFC0u) == 0xB240u)
                value = (uint32_t)(int32_t)(int8_t)value;
            else if ((insn & 0xFFC0u) == 0xB280u)
                value &= 0xFFFFu;
            else
                value &= 0xFFu;
            cpu->r[rd] = value;
            cpu->r[15] = next;
            return 0;
        }
        if ((insn & 0xFE00u) == 0xB400u) {
            uint32_t regs = insn & 0xFFu;
            int lr = (insn >> 8) & 1;
            int count = lr;
            for (int i = 0; i < 8; i++)
                count += (regs >> i) & 1;
            uint32_t addr = cpu->r[13] - (uint32_t)count * 4u;
            uint32_t sp = addr;
            for (int i = 0; i < 8; i++) {
                if (regs & (1u << i)) {
                    if (bus_write(cpu, addr, 4, cpu->r[i]) != 0) return -1;
                    addr += 4;
                }
            }
            if (lr) {
                if (bus_write(cpu, addr, 4, cpu->r[14]) != 0) return -1;
            }
            cpu->r[13] = sp;
            cpu->r[15] = next;
            return 0;
        }
        if ((insn & 0xFE00u) == 0xBC00u) {
            uint32_t regs = insn & 0xFFu;
            int pc_bit = (insn >> 8) & 1;
            uint32_t addr = cpu->r[13];
            for (int i = 0; i < 8; i++) {
                if (regs & (1u << i)) {
                    uint32_t value = 0;
                    if (load_imm(cpu, addr, 4, 0, &value) != 0) return -1;
                    cpu->r[i] = value;
                    addr += 4;
                }
            }
            if (pc_bit) {
                uint32_t value = 0;
                if (load_imm(cpu, addr, 4, 0, &value) != 0) return -1;
                addr += 4;
                cpu->r[13] = addr;
                cpu->r[15] = value & ~1u;
                return 0;
            }
            cpu->r[13] = addr;
            cpu->r[15] = next;
            return 0;
        }
        if ((insn & 0xFF00u) == 0xBA00u) {
            int rd = insn & 7;
            int rm = (insn >> 3) & 7;
            uint32_t value = cpu->r[rm];
            int opb = (insn >> 6) & 3;
            if (opb == 0)
                value = __builtin_bswap32(value);
            else if (opb == 1)
                value = ((value & 0x00FF00FFu) << 8) | ((value & 0xFF00FF00u) >> 8);
            else
                value = (uint32_t)(int32_t)(int16_t)__builtin_bswap16((uint16_t)value);
            cpu->r[rd] = value;
            cpu->r[15] = next;
            return 0;
        }
        if ((insn & 0xFF00u) == 0xBE00u) {
            fault(cpu, "bkpt");
            return -1;
        }
        if ((insn & 0xFF00u) == 0xBF00u) {
            int mask = insn & 0xF;
            if (mask == 0) {
                cpu->r[15] = next;
                return 0;
            }
            int firstcond = (insn >> 4) & 0xF;
            uint32_t it = ((uint32_t)firstcond << 4) | (uint32_t)mask;
            cpu->xpsr &= ~0x0600FC00u;
            cpu->xpsr |= (it & 0x3u) << 25;
            cpu->xpsr |= (it & 0xFCu) << 8;
            cpu->r[15] = next;
            return 0;
        }
        if ((insn & 0xFFE0u) == 0xB660u || (insn & 0xFFE0u) == 0xB670u) {
            if (insn & 0x0010u)
                cpu->primask = (insn & 0x10u) && ((insn & 0xFFE0u) == 0xB670u) ? 1u : cpu->primask;
            if ((insn & 0xFFE0u) == 0xB660u)
                cpu->primask = 0;
            else
                cpu->primask = 1;
            cpu->r[15] = next;
            return 0;
        }
        fault(cpu, "unimplemented thumb16 misc");
        return -1;
    }

    if ((insn & 0xF000u) == 0xC000u) {
        int rn = (insn >> 8) & 7;
        uint32_t regs = insn & 0xFFu;
        int load = (insn >> 11) & 1;
        uint32_t addr = cpu->r[rn];
        int count = 0;
        for (int i = 0; i < 8; i++)
            count += (regs >> i) & 1;
        for (int i = 0; i < 8; i++) {
            if ((regs & (1u << i)) == 0)
                continue;
            if (load) {
                uint32_t value = 0;
                if (load_imm(cpu, addr, 4, 0, &value) != 0) return -1;
                cpu->r[i] = value;
            } else {
                if (bus_write(cpu, addr, 4, cpu->r[i]) != 0) return -1;
            }
            addr += 4;
        }
        if (!load || ((regs & (1u << rn)) == 0))
            cpu->r[rn] = cpu->r[rn] + (uint32_t)count * 4u;
        cpu->r[15] = next;
        return 0;
    }

    if ((insn & 0xF000u) == 0xD000u) {
        int cond = (insn >> 8) & 0xF;
        if (cond == 0xE) {
            fault(cpu, "udf");
            return -1;
        }
        if (cond == 0xF) {
            fault(cpu, "svc");
            return -1;
        }
        int32_t imm = (int32_t)(int8_t)(insn & 0xFFu);
        cpu->r[15] = cond_passed(cpu, cond) ? pc + 4u + (uint32_t)(imm << 1) : next;
        return 0;
    }

    if ((insn & 0xF800u) == 0xE000u) {
        int32_t imm = (int32_t)(insn & 0x7FFu);
        if (imm & 0x400)
            imm |= ~0x7FF;
        cpu->r[15] = pc + 4u + (uint32_t)(imm << 1);
        return 0;
    }

    (void)op;
    fault(cpu, "unimplemented thumb16");
    return -1;
}

static int exec_dataproc_imm(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t next = pc + 4u;
    int op = (int)((insn >> 21) & 0xF);
    int s = (int)((insn >> 20) & 1);
    int rn = (int)((insn >> 16) & 0xF);
    int rd = (int)((insn >> 8) & 0xF);
    uint32_t imm12 = ((insn >> 15) & 0x800u) | ((insn >> 4) & 0x700u) | (insn & 0xFFu);
    int carry = (cpu->xpsr & XPSR_C) != 0;
    uint32_t imm = thumb_expand_imm(imm12, carry, &carry);
    uint32_t a = read_reg(cpu, rn, pc, 1);
    uint32_t result = 0;
    int write = 1;

    switch (op) {
    case 0:
        result = a & imm;
        if (s) { set_nz(cpu, result); cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0); }
        if (rd == 15) write = 0;
        break;
    case 1:
        result = a & ~imm;
        if (s) { set_nz(cpu, result); cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0); }
        break;
    case 2:
        result = (rn == 15) ? imm : (a | imm);
        if (s) { set_nz(cpu, result); cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0); }
        break;
    case 3:
        result = (rn == 15) ? ~imm : (a | ~imm);
        if (s) { set_nz(cpu, result); cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0); }
        break;
    case 4:
        result = a ^ imm;
        if (s) { set_nz(cpu, result); cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0); }
        if (rd == 15) write = 0;
        break;
    case 8:
        result = add_with_carry(cpu, a, imm, 0, s);
        if (rd == 15) write = 0;
        break;
    case 10:
        result = add_with_carry(cpu, a, imm, (cpu->xpsr & XPSR_C) ? 1u : 0u, s);
        break;
    case 11:
        result = add_with_carry(cpu, a, ~imm, (cpu->xpsr & XPSR_C) ? 1u : 0u, s);
        break;
    case 13:
        result = add_with_carry(cpu, a, ~imm, 1, s);
        if (rd == 15) write = 0;
        break;
    case 14:
        result = add_with_carry(cpu, ~a, imm, 1, s);
        break;
    default:
        fault(cpu, "unimplemented dataproc imm");
        return -1;
    }
    if (write)
        write_rd(cpu, rd, result, next);
    else
        cpu->r[15] = next;
    return 0;
}

static int exec_dataproc_plain(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t next = pc + 4u;
    int rn = (int)((insn >> 16) & 0xF);
    int rd = (int)((insn >> 8) & 0xF);
    if ((insn & 0xFBF08000u) == 0xF2400000u || (insn & 0xFBF08000u) == 0xF2C00000u) {
        uint32_t imm16 = ((insn >> 4) & 0xF000u) | ((insn >> 15) & 0x0800u) |
                         ((insn >> 4) & 0x0700u) | (insn & 0xFFu);
        if (insn & 0x00800000u)
            cpu->r[rd] = (cpu->r[rd] & 0xFFFFu) | (imm16 << 16);
        else
            cpu->r[rd] = imm16;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFBE08000u) == 0xF2000000u || (insn & 0xFBE08000u) == 0xF2A00000u) {
        uint32_t imm12 = ((insn >> 15) & 0x800u) | ((insn >> 4) & 0x700u) | (insn & 0xFFu);
        uint32_t base = (rn == 15) ? align4(pc + 4u) : cpu->r[rn];
        cpu->r[rd] = (insn & 0x00A00000u) ? base - imm12 : base + imm12;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFBE08000u) == 0xF3C00000u) { /* UBFX */
        int width = (int)(insn & 0x1Fu) + 1;
        int lsb = (int)(((insn >> 12) & 7u) << 2 | ((insn >> 6) & 3u));
        uint32_t value = cpu->r[rn] >> lsb;
        if (width < 32)
            value &= (1u << width) - 1u;
        cpu->r[rd] = value;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFBE08000u) == 0xF3400000u) { /* SBFX */
        int width = (int)(insn & 0x1Fu) + 1;
        int lsb = (int)(((insn >> 12) & 7u) << 2 | ((insn >> 6) & 3u));
        uint32_t value = cpu->r[rn] << (32 - width - lsb);
        cpu->r[rd] = (uint32_t)((int32_t)value >> (32 - width));
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFBE08000u) == 0xF3600000u) { /* BFI / BFC */
        int msb = (int)(insn & 0x1Fu);
        int lsb = (int)(((insn >> 12) & 7u) << 2 | ((insn >> 6) & 3u));
        int width = msb - lsb + 1;
        uint32_t mask = width >= 32 ? 0xFFFFFFFFu : (((1u << width) - 1u) << lsb);
        uint32_t src = (rn == 15) ? 0 : (cpu->r[rn] << lsb);
        cpu->r[rd] = (cpu->r[rd] & ~mask) | (src & mask);
        cpu->r[15] = next;
        return 0;
    }
    fault(cpu, "unimplemented plain imm");
    return -1;
}

static int exec_branch_misc(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t next = pc + 4u;
    if ((insn & 0xFFF0D000u) == 0xF3B08000u || (insn & 0xFFFFFFF0u) == 0xF3AF8000u ||
        (insn & 0xFFFFFF00u) == 0xF3BF8F00u) {
        cpu->r[15] = next; /* hints, DSB, DMB, ISB */
        return 0;
    }
    if ((insn & 0xF800D000u) == 0xF0008000u && ((insn >> 22) & 0xFu) < 14u) {
        int cond = (int)((insn >> 22) & 0xF);
        uint32_t s = (insn >> 26) & 1u;
        uint32_t j1 = (insn >> 13) & 1u;
        uint32_t j2 = (insn >> 11) & 1u;
        uint32_t imm6 = (insn >> 16) & 0x3Fu;
        uint32_t imm11 = insn & 0x7FFu;
        int32_t imm = (int32_t)((s << 20) | (j2 << 19) | (j1 << 18) | (imm6 << 12) | (imm11 << 1));
        if (s)
            imm |= ~0x1FFFFF;
        cpu->r[15] = cond_passed(cpu, cond) ? pc + 4u + (uint32_t)imm : next;
        return 0;
    }
    if ((insn & 0xF800D000u) == 0xF0009000u || (insn & 0xF800D000u) == 0xF000D000u) {
        uint32_t s = (insn >> 26) & 1u;
        uint32_t j1 = (insn >> 13) & 1u;
        uint32_t j2 = (insn >> 11) & 1u;
        uint32_t imm10 = (insn >> 16) & 0x3FFu;
        uint32_t imm11 = insn & 0x7FFu;
        uint32_t i1 = ~(j1 ^ s) & 1u;
        uint32_t i2 = ~(j2 ^ s) & 1u;
        int32_t imm = (int32_t)((s << 24) | (i1 << 23) | (i2 << 22) | (imm10 << 12) | (imm11 << 1));
        if (s)
            imm |= ~0x1FFFFFF;
        int is_bl = (insn & 0x4000u) != 0;
        if (is_bl)
            cpu->r[14] = next | 1u;
        cpu->r[15] = pc + 4u + (uint32_t)imm;
        return 0;
    }
    if ((insn & 0xFFFFF000u) == 0xF3EF8000u) { /* MRS */
        int rd = (int)((insn >> 8) & 0xF);
        int sysm = (int)(insn & 0xFFu);
        uint32_t value = 0;
        if (sysm == 0)
            value = cpu->xpsr;
        else if (sysm == 1)
            value = cpu->xpsr & 0xF80001FFu;
        else if (sysm == 5) /* IPSR */
            value = cpu->xpsr & 0x1FFu;
        else if (sysm == 2)
            value = cpu->xpsr & 0xF8000000u;
        else if (sysm == 3)
            value = cpu->xpsr;
        else if (sysm == 8)
            value = cpu->r[13];
        else if (sysm == 9)
            value = cpu->r[13];
        else if (sysm == 16)
            value = cpu->primask;
        else if (sysm == 20)
            value = cpu->control;
        else {
            fault(cpu, "unimplemented mrs");
            return -1;
        }
        cpu->r[rd] = value;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF0D000u) == 0xF3808000u) { /* MSR */
        int rn = (int)((insn >> 16) & 0xF);
        int sysm = (int)(insn & 0xFFu);
        uint32_t value = cpu->r[rn];
        if (sysm == 0 || sysm == 3)
            cpu->xpsr = (cpu->xpsr & 0x07F00FFFu) | (value & 0xF8000000u) | XPSR_T;
        else if (sysm == 16)
            cpu->primask = value & 1u;
        else if (sysm == 20)
            cpu->control = value & 3u;
        else {
            fault(cpu, "unimplemented msr");
            return -1;
        }
        cpu->r[15] = next;
        return 0;
    }
    fault(cpu, "unimplemented branch/misc");
    return -1;
}

static int exec_loadstore_multiple(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t next = pc + 4u;
    int rn = (int)((insn >> 16) & 0xF);
    int w = (int)((insn >> 21) & 1);
    int load = (int)((insn >> 20) & 1);
    uint32_t regs = insn & 0xFFFFu;
    int count = 0;
    for (int i = 0; i < 16; i++)
        count += (regs >> i) & 1;
    uint32_t addr;
    int decrement = ((insn >> 24) & 1) == 0 && ((insn >> 23) & 1) == 1;
    /* STMDB/LDMDB: 1110 1001 00, STMIA/LDMIA: 1110 1000 10 */
    if ((insn & 0xFFD00000u) == 0xE9000000u || (insn & 0xFFD00000u) == 0xE9100000u)
        decrement = 1;
    else
        decrement = 0;
    if (decrement)
        addr = cpu->r[rn] - (uint32_t)count * 4u;
    else
        addr = cpu->r[rn];
    uint32_t start = addr;
    for (int i = 0; i < 16; i++) {
        if ((regs & (1u << i)) == 0)
            continue;
        if (load) {
            uint32_t value = 0;
            if (load_imm(cpu, addr, 4, 0, &value) != 0)
                return -1;
            if (i == 15) {
                cpu->r[13] = w ? (decrement ? start : addr + 4u) : cpu->r[13];
                if (w && rn != 13)
                    cpu->r[rn] = decrement ? start : addr + 4u;
                else if (w)
                    cpu->r[13] = decrement ? start : addr + 4u;
                cpu->r[15] = value & ~1u;
                return 0;
            }
            cpu->r[i] = value;
        } else {
            uint32_t value = (i == 15) ? pc + 4u : cpu->r[i];
            if (bus_write(cpu, addr, 4, value) != 0)
                return -1;
        }
        addr += 4;
    }
    if (w)
        cpu->r[rn] = decrement ? start : addr;
    cpu->r[15] = next;
    return 0;
}

static int exec_ldrd_strd(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t next = pc + 4u;
    int p = (int)((insn >> 24) & 1);
    int u = (int)((insn >> 23) & 1);
    int w = (int)((insn >> 21) & 1);
    int load = (int)((insn >> 20) & 1);
    int rn = (int)((insn >> 16) & 0xF);
    int rt = (int)((insn >> 12) & 0xF);
    int rt2 = (int)((insn >> 8) & 0xF);
    uint32_t imm = (insn & 0xFFu) << 2;
    uint32_t base = (rn == 15) ? align4(pc + 4u) : cpu->r[rn];
    uint32_t offset_addr = u ? base + imm : base - imm;
    uint32_t addr = p ? offset_addr : base;
    if (load) {
        uint32_t a = 0, b = 0;
        if (load_imm(cpu, addr, 4, 0, &a) != 0 || load_imm(cpu, addr + 4u, 4, 0, &b) != 0)
            return -1;
        cpu->r[rt] = a;
        cpu->r[rt2] = b;
    } else {
        if (bus_write(cpu, addr, 4, cpu->r[rt]) != 0 || bus_write(cpu, addr + 4u, 4, cpu->r[rt2]) != 0)
            return -1;
    }
    if (w && rn != 15)
        cpu->r[rn] = offset_addr;
    cpu->r[15] = next;
    return 0;
}

static int exec_loadstore_single(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t next = pc + 4u;
    int rn = (int)((insn >> 16) & 0xF);
    int rt = (int)((insn >> 12) & 0xF);
    uint32_t op1 = (insn >> 20) & 0x1FFu;
    int size = 4;
    int sign = 0;
    int load = 1;
    if ((op1 & 0x1E0u) == 0x180u || (insn & 0xFFF00000u) == 0xF8C00000u) {
        /* handled below by size bits */
    }
    uint32_t sizebits = (insn >> 21) & 3u;
    if ((insn & 0xFE000000u) == 0xF8000000u) {
        size = sizebits == 0 ? 1 : sizebits == 1 ? 2 : 4;
        sign = (insn >> 24) & 1;
        load = (insn >> 20) & 1;
        if (!load)
            sign = 0;
    }
    uint32_t addr;
    int writeback_imm = 0;
    uint32_t wb = 0;
    if ((insn & 0xFF000000u) == 0xF8000000u || (insn & 0xFF000000u) == 0xF9000000u) {
        /* 12-bit immediate F8x0 / F9x0 */
        if (((insn >> 23) & 1) == 0 && ((insn >> 8) & 0xF00) ) {
            /* fall through */
        }
    }
    if (((insn >> 23) & 1) && ((insn & 0x00800000u) == 0) && ((insn >> 8) & 0x800u) == 0 &&
        (insn & 0x00000800u) == 0 && ((insn >> 11) & 1) == 0 && ((insn & 0x00000FC0u) != 0 || 1)) {
        /* keep structure simple below */
    }

    if ((insn & 0x00800000u) && ((insn & 0xFF000000u) == 0xF8000000u || (insn & 0xFF000000u) == 0xF9000000u ||
                                 (insn & 0xFE000000u) == 0xF8000000u)) {
        uint32_t imm12 = insn & 0xFFFu;
        uint32_t base = (rn == 15) ? align4(pc + 4u) : cpu->r[rn];
        addr = base + imm12;
    } else if ((insn & 0x00000FC0u) == 0) {
        uint32_t rm = insn & 0xF;
        uint32_t shift = (insn >> 4) & 3u;
        uint32_t base = cpu->r[rn];
        addr = base + (cpu->r[rm] << shift);
    } else {
        int p = (int)((insn >> 10) & 1);
        int u = (int)((insn >> 9) & 1);
        int w = (int)((insn >> 8) & 1);
        uint32_t imm8 = insn & 0xFFu;
        uint32_t base = cpu->r[rn];
        uint32_t offset_addr = u ? base + imm8 : base - imm8;
        addr = p ? offset_addr : base;
        if (w) {
            writeback_imm = 1;
            wb = offset_addr;
        }
    }

    if (rn == 15 && load) {
        uint32_t base = align4(pc + 4u);
        if (insn & 0x00800000u)
            addr = ((insn >> 23) & 1) ? base + (insn & 0xFFFu) : base - (insn & 0xFFFu);
        else
            addr = ((insn >> 23) & 1) ? base + (insn & 0xFFFu) : base - (insn & 0xFFFu);
        /* literal form uses U bit at 23 */
        addr = ((insn >> 23) & 1) ? base + (insn & 0xFFFu) : base - (insn & 0xFFFu);
    }

    uint32_t value = 0;
    if (load) {
        if (load_imm(cpu, addr, size, sign, &value) != 0)
            return -1;
        if (rt == 15) {
            if (writeback_imm)
                cpu->r[rn] = wb;
            cpu->r[15] = value & ~1u;
            return 0;
        }
        cpu->r[rt] = value;
    } else {
        if (bus_write(cpu, addr, size, cpu->r[rt]) != 0)
            return -1;
    }
    if (writeback_imm)
        cpu->r[rn] = wb;
    cpu->r[15] = next;
    return 0;
}

static int exec_exclusive(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t next = pc + 4u;
    int rn = (int)((insn >> 16) & 0xF);
    int rt = (int)((insn >> 12) & 0xF);
    uint32_t imm = (insn & 0xFFu) << 2;
    uint32_t addr = cpu->r[rn] + imm;
    if ((insn & 0xFFF0FFE0u) == 0xE8D0F000u) {
        int rm = (int)(insn & 0xF);
        int half = (int)((insn >> 4) & 1);
        uint32_t base = (rn == 15) ? (pc + 4u) : cpu->r[rn];
        uint32_t index = cpu->r[rm];
        uint32_t offset = 0;
        if (load_imm(cpu, base + (half ? index << 1 : index), half ? 2 : 1, 0, &offset) != 0)
            return -1;
        cpu->r[15] = pc + 4u + (offset << 1);
        return 0;
    }
    if ((insn & 0xFFF00FF0u) == 0xE8D00F40u || (insn & 0xFFF00FF0u) == 0xE8D00F50u) {
        int size = ((insn >> 4) & 1) ? 2 : 1;
        uint32_t value = 0;
        if (load_imm(cpu, cpu->r[rn], size, 0, &value) != 0)
            return -1;
        cpu->r[rt] = value;
        cpu->exclusive_addr = cpu->r[rn];
        cpu->exclusive_valid = 1;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF00FF0u) == 0xE8C00F40u || (insn & 0xFFF00FF0u) == 0xE8C00F50u) {
        int rd = (int)(insn & 0xF); /* not where the word form has it */
        int size = ((insn >> 4) & 1) ? 2 : 1;
        uint32_t excl = cpu->r[rn];
        if (cpu->exclusive_valid && cpu->exclusive_addr == excl) {
            if (bus_write(cpu, excl, size, cpu->r[rt]) != 0)
                return -1;
            cpu->r[rd] = 0;
            cpu->exclusive_valid = 0;
        } else {
            cpu->r[rd] = 1;
        }
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF000F0u) == 0xE8500F00u || (insn & 0xFFF00000u) == 0xE8500000u) {
        uint32_t value = 0;
        int size = 4;
        if ((insn & 0xFFE00000u) == 0xE8D00000u) {
            /* table branch or exclusive byte/half */
        }
        if ((insn & 0xFFF000F0u) == 0xE8D00F00u) {
            fault(cpu, "unimplemented tbb");
            return -1;
        }
        if (load_imm(cpu, addr, size, 0, &value) != 0)
            return -1;
        cpu->r[rt] = value;
        cpu->exclusive_addr = addr;
        cpu->exclusive_valid = 1;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF00000u) == 0xE8400000u) {
        int rd = (int)((insn >> 8) & 0xF);
        if (cpu->exclusive_valid && cpu->exclusive_addr == addr) {
            if (bus_write(cpu, addr, 4, cpu->r[rt]) != 0)
                return -1;
            cpu->r[rd] = 0;
            cpu->exclusive_valid = 0;
        } else {
            cpu->r[rd] = 1;
        }
        cpu->r[15] = next;
        return 0;
    }
    fault(cpu, "unimplemented exclusive");
    return -1;
}

static int exec_dataproc_reg(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t next = pc + 4u;
    int rn = (int)((insn >> 16) & 0xF);
    int rd = (int)((insn >> 8) & 0xF);
    int rm = (int)(insn & 0xF);
    int s = (int)((insn >> 20) & 1);
    int op = (int)((insn >> 21) & 0xF);
    int type, amount;
    decode_imm_shift(insn, &type, &amount);
    int carry = (cpu->xpsr & XPSR_C) != 0;
    uint32_t shifted;
    if (type == 3 && amount == 0) { /* RRX */
        shifted = ((uint32_t)carry << 31) | (cpu->r[rm] >> 1);
        carry = (int)(cpu->r[rm] & 1u);
    } else {
        shifted = shift_c(cpu->r[rm], type, amount, carry, &carry);
    }
    uint32_t a = read_reg(cpu, rn, pc, 1);
    uint32_t result = 0;
    int write = 1;
    switch (op) {
    case 0:
        result = a & shifted;
        if (rd == 15) write = 0;
        break;
    case 1: result = a & ~shifted; break;
    case 2: result = (rn == 15) ? shifted : (a | shifted); break;
    case 3: result = (rn == 15) ? ~shifted : (a | ~shifted); break;
    case 4:
        result = a ^ shifted;
        if (rd == 15) write = 0;
        break;
    case 8:
        result = add_with_carry(cpu, a, shifted, 0, s);
        if (rd == 15) write = 0;
        if (s) carry = (cpu->xpsr & XPSR_C) != 0;
        break;
    case 10:
        result = add_with_carry(cpu, a, shifted, (cpu->xpsr & XPSR_C) ? 1u : 0u, s);
        if (s) carry = (cpu->xpsr & XPSR_C) != 0;
        break;
    case 11:
        result = add_with_carry(cpu, a, ~shifted, (cpu->xpsr & XPSR_C) ? 1u : 0u, s);
        if (s) carry = (cpu->xpsr & XPSR_C) != 0;
        break;
    case 13:
        result = add_with_carry(cpu, a, ~shifted, 1, s);
        if (rd == 15) write = 0;
        if (s) carry = (cpu->xpsr & XPSR_C) != 0;
        break;
    case 14:
        result = add_with_carry(cpu, ~a, shifted, 1, s);
        if (s) carry = (cpu->xpsr & XPSR_C) != 0;
        break;
    default:
        fault(cpu, "unimplemented dataproc reg");
        return -1;
    }
    if (s && op != 8 && op != 10 && op != 11 && op != 13 && op != 14) {
        set_nz(cpu, result);
        cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0);
    } else if (s && (op == 0 || op == 1 || op == 2 || op == 3 || op == 4)) {
        set_nz(cpu, result);
        cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0);
    }
    if (write)
        write_rd(cpu, rd, result, next);
    else
        cpu->r[15] = next;
    return 0;
}

static int exec_shift_reg(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    /* MOV/shift register forms: 1111 1010 0xxx */
    uint32_t next = pc + 4u;
    int rd = (int)((insn >> 8) & 0xF);
    int rm = (int)(insn & 0xF);
    int rs = (int)((insn >> 16) & 0xF);
    int s = (int)((insn >> 20) & 1);
    int type = (int)((insn >> 21) & 3);
    int carry = (cpu->xpsr & XPSR_C) != 0;
    uint32_t result;
    if ((insn & 0xFF80F0C0u) == 0xFA00F000u || (insn & 0xFFE0F0C0u) == 0xFA00F000u) {
        result = shift_c(cpu->r[rs], type, (int)(cpu->r[rm] & 0xFFu), carry, &carry);
        cpu->r[rd] = result;
        if (s) {
            set_nz(cpu, result);
            cpu->xpsr = (cpu->xpsr & ~XPSR_C) | (carry ? XPSR_C : 0);
        }
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF0F0C0u) == 0xFA80F080u || (insn & 0xFFF0F0F0u) == 0xFA80F080u) {
        /* SXTAH etc */
    }
    if ((insn & 0xFFFFFFC0u) == 0xFA0FF080u || (insn & 0xFFF0F0F0u) == 0xFA90F080u ||
        (insn & 0xFFFFF0C0u) == 0xFA0FF080u) {
        /* REV */
    }
    if ((insn & 0xFFF0F0C0u) == 0xFA90F080u || (insn & 0xFFFFF0C0u) == 0xFA9FF080u) {
        fault(cpu, "unimplemented extend");
        return -1;
    }
    if ((insn & 0xFFF0F0F0u) == 0xFAB0F080u && ((insn >> 16) & 0xFu) == (insn & 0xFu)) { /* CLZ */
        uint32_t value = cpu->r[rm];
        cpu->r[rd] = value ? (uint32_t)__builtin_clz(value) : 32u;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF0F0F0u) == 0xFA90F0A0u && ((insn >> 16) & 0xFu) == (insn & 0xFu)) { /* RBIT */
        uint32_t value = cpu->r[rm];
        uint32_t out = 0;
        for (int i = 0; i < 32; i++)
            out |= ((value >> i) & 1u) << (31 - i);
        cpu->r[rd] = out;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF0F0F0u) == 0xFA80F080u) { /* SXTH etc with rotate */
        int rot = (int)((insn >> 4) & 3) * 8;
        uint32_t value = cpu->r[rm];
        if (rot)
            value = (value >> rot) | (value << (32 - rot));
        int opb = (int)((insn >> 20) & 7);
        if ((insn & 0xFF8FF0C0u) == 0xFA0FF080u) {
            /* handled below */
        }
        (void)opb;
    }
    /* extend and add: 1111 1010 0 op Rn Rd 1 rot Rm */
    if ((insn & 0xFF00F0C0u) == 0xFA00F080u) {
        int rn_ext = (int)((insn >> 16) & 0xF);
        int rot = (int)((insn >> 4) & 3) * 8;
        uint32_t value = cpu->r[rm];
        if (rot)
            value = (value >> rot) | (value << (32 - rot));
        int opb = (int)((insn >> 20) & 7);
        if (opb == 0) value = (uint32_t)(int32_t)(int16_t)value;
        else if (opb == 1) value &= 0xFFFFu;
        else if (opb == 4) value = (uint32_t)(int32_t)(int8_t)value;
        else if (opb == 5) value &= 0xFFu;
        else {
            fault(cpu, "unimplemented extend op");
            return -1;
        }
        if (rn_ext != 15)
            value += cpu->r[rn_ext];
        cpu->r[rd] = value;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF0F0C0u) == 0xFA90F080u && ((insn >> 16) & 0xFu) == (insn & 0xFu)) {
        uint32_t value = cpu->r[rm];
        int kind = (int)((insn >> 4) & 3);
        if (kind == 0)
            value = __builtin_bswap32(value);
        else if (kind == 1)
            value = ((value & 0x00FF00FFu) << 8) | ((value & 0xFF00FF00u) >> 8);
        else
            value = (uint32_t)(int32_t)(int16_t)__builtin_bswap16((uint16_t)value);
        cpu->r[rd] = value;
        cpu->r[15] = next;
        return 0;
    }
    fault(cpu, "unimplemented shift/misc reg");
    return -1;
}

static int exec_mul(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t next = pc + 4u;
    int rn = (int)((insn >> 16) & 0xF);
    int ra = (int)((insn >> 12) & 0xF);
    int rd = (int)((insn >> 8) & 0xF);
    int rm = (int)(insn & 0xF);
    if ((insn & 0xFFF000F0u) == 0xFB000000u) {
        uint32_t result = cpu->r[rn] * cpu->r[rm];
        if (ra != 15)
            result += cpu->r[ra];
        cpu->r[rd] = result;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF000F0u) == 0xFB000010u) { /* MLS */
        cpu->r[rd] = cpu->r[ra] - cpu->r[rn] * cpu->r[rm];
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF000F0u) == 0xFB800000u) { /* SMULL */
        int64_t result = (int64_t)(int32_t)cpu->r[rn] * (int64_t)(int32_t)cpu->r[rm];
        cpu->r[ra] = (uint32_t)result;
        cpu->r[rd] = (uint32_t)((uint64_t)result >> 32);
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF000F0u) == 0xFBA00000u) { /* UMULL */
        uint64_t result = (uint64_t)cpu->r[rn] * (uint64_t)cpu->r[rm];
        cpu->r[ra] = (uint32_t)result;
        cpu->r[rd] = (uint32_t)(result >> 32);
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF000F0u) == 0xFBE00000u) { /* UMLAL */
        uint64_t acc = ((uint64_t)cpu->r[rd] << 32) | cpu->r[ra];
        acc += (uint64_t)cpu->r[rn] * (uint64_t)cpu->r[rm];
        cpu->r[ra] = (uint32_t)acc;
        cpu->r[rd] = (uint32_t)(acc >> 32);
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF000C0u) == 0xFB100000u) {
        /* SMLABB family */
        int n_high = (insn >> 5) & 1;
        int m_high = (insn >> 4) & 1;
        int32_t n = n_high ? (int32_t)cpu->r[rn] >> 16 : (int32_t)(int16_t)cpu->r[rn];
        int32_t m = m_high ? (int32_t)cpu->r[rm] >> 16 : (int32_t)(int16_t)cpu->r[rm];
        uint32_t result = (uint32_t)(n * m);
        if (ra != 15)
            result += cpu->r[ra];
        cpu->r[rd] = result;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF0F0F0u) == 0xFB90F0F0u) { /* SDIV */
        int32_t n = (int32_t)cpu->r[rn];
        int32_t m = (int32_t)cpu->r[rm];
        /* INT_MIN / -1 overflows, which traps in WebAssembly. */
        cpu->r[rd] = m == 0 ? 0 : m == -1 ? 0u - (uint32_t)n : (uint32_t)(n / m);
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF0F0F0u) == 0xFBB0F0F0u) { /* UDIV */
        uint32_t m = cpu->r[rm];
        cpu->r[rd] = m == 0 ? 0 : cpu->r[rn] / m;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF0F0F0u) == 0xFA80F040u) { /* UADD8? actually FA8 */
    }
    if ((insn & 0xFFF0F0F0u) == 0xFA80F040u || (insn & 0xFFF0F0F0u) == 0xFA80F050u) {
    }
    /* parallel add: 1111 1010 1 op Rn Rd 0100 Rm  -- uadd8 is FA8? FA85 F547 */
    if ((insn & 0xFFF0F0F0u) == 0xFA80F040u) {
        fault(cpu, "uadd8 decode miss");
        return -1;
    }
    fault(cpu, "unimplemented mul");
    return -1;
}

static int exec_parallel(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t next = pc + 4u;
    int rn = (int)((insn >> 16) & 0xF);
    int rd = (int)((insn >> 8) & 0xF);
    int rm = (int)(insn & 0xF);
    if ((insn & 0xFFF0F0F0u) == 0xFAB0F080u && rn == rm) { /* CLZ */
        uint32_t value = cpu->r[rm];
        cpu->r[rd] = value ? (uint32_t)__builtin_clz(value) : 32u;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF0F0F0u) == 0xFA90F0A0u && rn == rm) { /* RBIT */
        uint32_t value = cpu->r[rm];
        uint32_t out = 0;
        for (int i = 0; i < 32; i++)
            out |= ((value >> i) & 1u) << (31 - i);
        cpu->r[rd] = out;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF0F0C0u) == 0xFA90F080u && rn == rm) { /* REV / REV16 / REVSH */
        uint32_t value = cpu->r[rm];
        int kind = (int)((insn >> 4) & 3);
        if (kind == 0)
            value = __builtin_bswap32(value);
        else if (kind == 1)
            value = ((value & 0x00FF00FFu) << 8) | ((value & 0xFF00FF00u) >> 8);
        else
            value = (uint32_t)(int32_t)(int16_t)__builtin_bswap16((uint16_t)value);
        cpu->r[rd] = value;
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF0F0F0u) == 0xFA80F040u) { /* UADD8 */
        uint32_t a = cpu->r[rn];
        uint32_t b = cpu->r[rm];
        uint32_t result = 0;
        uint32_t ge = 0;
        for (int i = 0; i < 4; i++) {
            uint32_t sum = ((a >> (i * 8)) & 0xFFu) + ((b >> (i * 8)) & 0xFFu);
            result |= (sum & 0xFFu) << (i * 8);
            if (sum > 0xFFu)
                ge |= 0x3u << (i * 2); /* GE bits are 4 bits in APSR; store roughly */
            (void)ge;
        }
        cpu->r[rd] = result;
        cpu->ge = 0;
        for (int i = 0; i < 4; i++) {
            uint32_t sum = ((a >> (i * 8)) & 0xFFu) + ((b >> (i * 8)) & 0xFFu);
            if (sum > 0xFFu)
                cpu->ge |= 1u << i;
        }
        cpu->r[15] = next;
        return 0;
    }
    if ((insn & 0xFFF0F0F0u) == 0xFAA0F080u) { /* SEL */
        uint32_t a = cpu->r[rn];
        uint32_t b = cpu->r[rm];
        uint32_t result = 0;
        for (int i = 0; i < 4; i++) {
            uint32_t src = (cpu->ge & (1u << i)) ? a : b;
            result |= src & (0xFFu << (i * 8));
        }
        cpu->r[rd] = result;
        cpu->r[15] = next;
        return 0;
    }
    fault(cpu, "unimplemented parallel");
    return -1;
}

static int exec_thumb32(KfCpu *cpu, uint32_t insn, uint32_t pc)
{
    uint32_t hw1 = insn >> 16;
    uint32_t hw2 = insn & 0xFFFFu;

    if ((hw1 & 0xFE00u) == 0xEA00u || (hw1 & 0xFE00u) == 0xEB00u)
        return exec_dataproc_reg(cpu, insn, pc);

    if ((hw1 & 0xF800u) == 0xF000u) {
        if (hw2 & 0x8000u)
            return exec_branch_misc(cpu, insn, pc);
        if (hw1 & 0x0200u)
            return exec_dataproc_plain(cpu, insn, pc);
        return exec_dataproc_imm(cpu, insn, pc);
    }

    if ((hw1 & 0xFE00u) == 0xE800u) {
        if ((hw1 & 0xFFF0u) == 0xE850u || (hw1 & 0xFFF0u) == 0xE840u ||
            (hw1 & 0xFFF0u) == 0xE8D0u || (hw1 & 0xFFF0u) == 0xE8C0u)
            return exec_exclusive(cpu, insn, pc);
        if (hw1 & 0x0040u)
            return exec_ldrd_strd(cpu, insn, pc);
        return exec_loadstore_multiple(cpu, insn, pc);
    }

    if ((hw1 & 0xFE00u) == 0xF800u)
        return exec_loadstore_single(cpu, insn, pc);
    if ((hw1 & 0xFF80u) == 0xFA00u)
        return exec_shift_reg(cpu, insn, pc);
    if ((hw1 & 0xFF80u) == 0xFA80u)
        return exec_parallel(cpu, insn, pc);
    if ((hw1 & 0xFF00u) == 0xFB00u)
        return exec_mul(cpu, insn, pc);
    if ((hw1 & 0xEF00u) == 0xEC00u || (hw1 & 0xEF00u) == 0xED00u ||
        (hw1 & 0xEF00u) == 0xEE00u || (hw1 & 0xFF00u) == 0xFE00u) {
        return kf_vfp_exec(cpu, insn, pc);
    }
    fault(cpu, "unimplemented thumb32");
    return -1;
}

void kf_cpu_reset(KfCpu *cpu, uint32_t sp, uint32_t reset)
{
    memset(cpu->r, 0, sizeof(cpu->r));
    cpu->r[13] = sp;
    cpu->r[15] = reset & ~1u;
    cpu->xpsr = XPSR_T;
    cpu->primask = 0;
    cpu->control = 0;
    cpu->fpscr = 0;
    memset(cpu->d, 0, sizeof(cpu->d));
    cpu->exclusive_valid = 0;
    cpu->ge = 0;
    cpu->fault = 0;
    cpu->fault_msg[0] = 0;
}

uint32_t kf_cpu_pc(const KfCpu *cpu)
{
    return cpu->r[15] & ~1u;
}

int kf_cpu_step(KfCpu *cpu)
{
    if (cpu->fault)
        return -1;
    uint32_t pc = cpu->r[15] & ~1u;
    uint16_t hw1 = (uint16_t)fetch16(cpu, pc);
    if (cpu->fault)
        return -1;
    int wide = ((hw1 & 0xF800u) == 0xE800u) || ((hw1 & 0xF800u) == 0xF000u) ||
               ((hw1 & 0xF800u) == 0xF800u);
    int skip = 0;
    if (in_it(cpu) && !((hw1 & 0xFF00u) == 0xBF00u && (hw1 & 0xFu))) {
        if (!cond_passed(cpu, it_cond(cpu)))
            skip = 1;
    }
    if (skip) {
        cpu->r[15] = pc + (wide ? 4u : 2u);
        it_advance(cpu);
        return 0;
    }
    int rc;
    if (wide) {
        uint16_t hw2 = (uint16_t)fetch16(cpu, pc + 2u);
        if (cpu->fault)
            return -1;
        uint32_t insn = ((uint32_t)hw1 << 16) | hw2;
        rc = exec_thumb32(cpu, insn, pc);
    } else {
        uint32_t saved_flags = cpu->xpsr & 0xF0000000u;
        int compare = ((hw1 & 0xF800u) == 0x2800u) ||
                      ((hw1 & 0xFFC0u) == 0x4280u) ||
                      ((hw1 & 0xFF00u) == 0x4500u) ||
                      ((hw1 & 0xFFC0u) == 0x4200u) ||
                      ((hw1 & 0xFFC0u) == 0x42C0u);
        rc = exec_thumb16(cpu, hw1, pc);
        if (rc == 0 && in_it(cpu) && !compare)
            cpu->xpsr = (cpu->xpsr & 0x0FFFFFFFu) | saved_flags;
    }
    if (rc == 0 && in_it(cpu) && !((hw1 & 0xFF00u) == 0xBF00u && (hw1 & 0xFu)))
        it_advance(cpu);
    return rc;
}
