/* Random single-instruction cases, shared by the two instruction checks:
 *
 *   kf_insn_check.c              interpreter against Unicorn, native
 *   kf_jit_boot.c --insn-check   Wasm JIT against the interpreter, Node
 *
 * A case is one instruction, sometimes under an IT condition, with random
 * registers, flags, and memory. The sequence depends only on the seed, so a
 * failure can be repeated.
 *
 * Bits in a pattern: 0 and 1 are fixed, d n m a t u are register fields that
 * avoid SP and PC when four bits wide, and any other letter is random.
 */
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define KFC_RAM 0x24000000u
#define KFC_CODE 0x24001000u /* branches reach up to 2 KB back from here */
#define KFC_DATA 0x24040000u /* 4 KB window, registers point near the middle */
#define KFC_DATA_SIZE 4096u
#define KFC_BASE (KFC_DATA + 0x800u)
#define KFC_STRIDE 16u

enum {
    KFC_MEM = 1,     /* n is an address */
    KFC_INDEX = 2,   /* m is a small offset */
    KFC_BRANCH = 4,  /* ends the block, never under IT */
    KFC_SP = 8,      /* uses SP as an address */
    KFC_NO_IT = 16
};

typedef struct {
    const char *name;
    const char *bits;
    int flags;
    int (*valid)(uint32_t insn);
} KfcTemplate;

typedef struct {
    const KfcTemplate *t;
    uint32_t insn;
    int wide;
    int cond;      /* -1, or the IT condition */
    int count;     /* instructions to run, including the closing branch */
    uint32_t end;  /* offset of the code after the closing branch */
    int f64;
    uint32_t base; /* bit per register that must hold an address */
    uint32_t index;
} KfcCase;

typedef struct {
    uint32_t r[15];
    uint32_t nzcv;
    uint32_t fpscr;
    uint32_t s[32];
} KfcState;

typedef struct {
    uint32_t x;
} KfcRng;

static uint32_t kfc_rand(KfcRng *g)
{
    g->x ^= g->x << 13;
    g->x ^= g->x >> 17;
    g->x ^= g->x << 5;
    return g->x * 0x9E3779B1u;
}
static uint32_t kfc_below(KfcRng *g, uint32_t n) { return (kfc_rand(g) >> 8) % n; }

#define F(hi, lo) ((i >> (lo)) & ((1u << ((hi) - (lo) + 1)) - 1u))

/* i:imm3:imm8 constants that repeat a zero byte are unpredictable. */
static int kfc_const(uint32_t i) { return F(26, 26) || F(14, 14) || !F(13, 12) || F(7, 0); }
static int kfc_v_const_logic(uint32_t i)
{
    uint32_t op = F(24, 21);
    return kfc_const(i) && (op <= 4 || op == 8 || op == 10 || op == 11 || op == 13 || op == 14);
}
static int kfc_v_reg(uint32_t i)
{
    uint32_t op = F(24, 21);
    return op <= 4 || op == 8 || op == 10 || op == 11 || op == 13 || op == 14;
}
static int kfc_v_test(uint32_t i)
{
    uint32_t op = F(24, 21);
    return (op == 0 || op == 4 || op == 8 || op == 13) && ((i >> 27) == 0x1Du || kfc_const(i));
}
static int kfc_v_width(uint32_t i) { return ((F(14, 12) << 2) | F(7, 6)) + F(4, 0) < 32; }
static int kfc_v_msb(uint32_t i) { return F(4, 0) >= ((F(14, 12) << 2) | F(7, 6)); }
static int kfc_v_size(uint32_t i) { return F(22, 21) != 3; }
static int kfc_v_load_signed(uint32_t i) { return F(22, 21) < 2; }
static int kfc_v_index(uint32_t i)
{
    int p = (int)F(10, 10), u = (int)F(9, 9), w = (int)F(8, 8);
    return F(22, 21) != 3 && (p || w) && !(p && u && !w) && (!w || F(19, 16) != F(15, 12));
}
static int kfc_v_dual(uint32_t i)
{
    uint32_t n = F(19, 16), t = F(15, 12), u = F(11, 8);
    return (F(24, 24) || F(21, 21)) && t != u && (!F(21, 21) || (n != t && n != u));
}
/* Without a load before it, so it stores nothing and reports that. */
static int kfc_v_strex(uint32_t i) { return F(3, 0) != F(19, 16) && F(3, 0) != F(15, 12); }
static int kfc_v_long(uint32_t i) { return F(15, 12) != F(11, 8); }
static int kfc_v_pair(uint32_t i) { return F(19, 16) != F(15, 12); }
static int kfc_v_hi(uint32_t i)
{
    uint32_t d = (F(7, 7) << 3) | F(2, 0), m = F(6, 3);
    /* CMP of two low registers belongs to the other encoding. */
    return d != 13 && d != 15 && m != 13 && m != 15 && (F(9, 8) != 1 || d > 7 || m > 7);
}
static int kfc_v_list(uint32_t i) { return F(7, 0) != 0; }
static int kfc_v_list_base(uint32_t i) { return F(7, 0) != 0 && !((i >> F(10, 8)) & 1u); }
static int kfc_v_wide_list(uint32_t i)
{
    uint32_t list = F(12, 0);
    return (list & (list - 1u)) != 0 && !((list >> F(19, 16)) & 1u);
}
static int kfc_v_bcond(uint32_t i) { return F(11, 8) < 14; }
/* The 16-bit pair extends are not implemented, and fault when they are met. */
static int kfc_v_extend(uint32_t i) { return F(22, 20) < 6 && F(22, 21) != 1; }
static int kfc_v_same(uint32_t i) { return F(19, 16) == F(3, 0); }
/* A 16-bit value has at most 16 fraction bits. */
static int kfc_v_fixed(uint32_t i) { return F(7, 7) || ((F(3, 0) << 1) | F(5, 5)) <= 16; }
static int kfc_v_vlist(uint32_t i)
{
    uint32_t first = (F(15, 12) << 1) | F(22, 22), n = F(7, 0);
    return n > 0 && n <= 16 && first + n <= 32;
}
static int kfc_v_vlist_d(uint32_t i)
{
    uint32_t n = F(7, 1);
    return n > 0 && n <= 8 && F(15, 12) + n <= 16;
}
#undef F

static const KfcTemplate kfc_templates[] = {
    /* 16-bit */
    {"shift/add/sub", "000xxxxxxxxxxxxx", KFC_NO_IT, 0},
    {"add/sub in IT", "00011xxxxxxxxxxx", 0, 0},
    {"shift in IT", "00001xxxxxxxxxxx", 0, 0},
    {"asr in IT", "00010xxxxxxxxxxx", 0, 0},
    {"mov/cmp/add/sub imm8", "001xxxxxxxxxxxxx", 0, 0},
    {"data processing", "010000xxxxxxxxxx", 0, 0},
    {"add hi", "01000100xxxxxxxx", 0, kfc_v_hi},
    {"cmp hi", "01000101xxxxxxxx", 0, kfc_v_hi},
    {"mov hi", "01000110xxxxxxxx", 0, kfc_v_hi},
    {"ldr literal", "01001xxxxxxxxxxx", 0, 0},
    {"load/store reg", "0101xxxmmmnnnxxx", KFC_MEM | KFC_INDEX, 0},
    {"load/store imm5", "011xxxxxxxnnnxxx", KFC_MEM, 0},
    {"load/store half", "1000xxxxxxnnnxxx", KFC_MEM, 0},
    {"load/store sp", "1001xxxxxxxxxxxx", KFC_SP, 0},
    {"add rd, sp", "10101xxxxxxxxxxx", 0, 0},
    {"add/sub sp", "10110000xxxxxxxx", 0, 0},
    {"extend", "10110010xxxxxxxx", 0, 0},
    {"rev/rev16", "101110100xxxxxxx", 0, 0},
    {"revsh", "1011101011xxxxxx", 0, 0},
    {"push", "1011010xxxxxxxxx", KFC_SP, kfc_v_list},
    {"pop", "10111100xxxxxxxx", KFC_SP, kfc_v_list},
    {"ldm/stm", "1100xnnnxxxxxxxx", KFC_MEM, kfc_v_list_base},
    {"b<cond>", "1101xxxxxxxxxxxx", KFC_BRANCH, kfc_v_bcond},
    {"cbz/cbnz", "1011x0x1xxxxxxxx", KFC_BRANCH, 0},
    {"b", "11100xxxxxxxxxxx", KFC_BRANCH, 0},
    /* 32-bit integer. MOV/MVN and the compares are data processing with PC
     * in the unused field, so each has to be tried with and without it. */
    {"dp const", "11110x0xxxxxnnnn0xxxddddxxxxxxxx", 0, kfc_v_const_logic},
    {"mov const", "11110x00010x11110xxxddddxxxxxxxx", 0, kfc_const},
    {"mvn const", "11110x00011x11110xxxddddxxxxxxxx", 0, kfc_const},
    {"tst/teq/cmp/cmn const", "11110x0xxxx1nnnn0xxx1111xxxxxxxx", 0, kfc_v_test},
    {"dp reg", "1110101xxxxxnnnn0xxxddddxxxxmmmm", 0, kfc_v_reg},
    {"mov/shift reg", "11101010010x11110xxxddddxxxxmmmm", 0, 0},
    {"mvn reg", "11101010011x11110xxxddddxxxxmmmm", 0, 0},
    {"tst/teq/cmp/cmn reg", "1110101xxxx1nnnn0xxx1111xxxxmmmm", 0, kfc_v_test},
    {"addw", "11110x100000nnnn0xxxddddxxxxxxxx", 0, 0},
    {"subw", "11110x101010nnnn0xxxddddxxxxxxxx", 0, 0},
    {"movw/movt", "11110x10x100xxxx0xxxddddxxxxxxxx", 0, 0},
    {"sbfx", "111100110100nnnn0xxxddddxx0xxxxx", 0, kfc_v_width},
    {"ubfx", "111100111100nnnn0xxxddddxx0xxxxx", 0, kfc_v_width},
    {"bfi", "111100110110nnnn0xxxddddxx0xxxxx", 0, kfc_v_msb},
    {"bfc", "11110011011011110xxxddddxx0xxxxx", 0, kfc_v_msb},
    {"shift by reg", "111110100xxxnnnn1111dddd0000mmmm", 0, 0},
    {"extend.w", "111110100xxx11111111dddd10xxmmmm", 0, kfc_v_extend},
    {"extend and add", "111110100xxxnnnn1111dddd10xxmmmm", 0, kfc_v_extend},
    {"rev/rbit", "111110101001nnnn1111dddd10xxmmmm", 0, kfc_v_same},
    {"clz", "111110101011nnnn1111dddd1000mmmm", 0, kfc_v_same},
    {"mla", "111110110000nnnnaaaadddd0000mmmm", 0, 0},
    {"mul", "111110110000nnnn1111dddd0000mmmm", 0, 0},
    {"mls", "111110110000nnnnaaaadddd0001mmmm", 0, 0},
    {"smlaxy", "111110110001nnnnaaaadddd00xxmmmm", 0, 0},
    {"smulxy", "111110110001nnnn1111dddd00xxmmmm", 0, 0},
    {"smull", "111110111000nnnnaaaadddd0000mmmm", 0, kfc_v_long},
    {"umull", "111110111010nnnnaaaadddd0000mmmm", 0, kfc_v_long},
    {"umlal", "111110111110nnnnaaaadddd0000mmmm", 0, kfc_v_long},
    {"sdiv", "111110111001nnnn1111dddd1111mmmm", 0, 0},
    {"udiv", "111110111011nnnn1111dddd1111mmmm", 0, 0},
    {"load/store imm12", "111110001xxxnnnntttt00xxxxxxxxxx", KFC_MEM, kfc_v_size},
    {"load signed imm12", "111110011xx1nnnntttt00xxxxxxxxxx", KFC_MEM, kfc_v_load_signed},
    {"load/store indexed", "111110000xxxnnnntttt1xxxxxxxxxxx", KFC_MEM, kfc_v_index},
    {"load/store reg.w", "111110000xxxnnnntttt000000xxmmmm", KFC_MEM | KFC_INDEX, kfc_v_size},
    {"load signed reg.w", "111110010xx1nnnntttt000000xxmmmm", KFC_MEM | KFC_INDEX, kfc_v_load_signed},
    {"ldrd/strd", "1110100xx1xxnnnnttttuuuuxxxxxxxx", KFC_MEM, kfc_v_dual},
    {"strexb/strexh", "111010001100nnnntttt1111010xdddd", KFC_MEM, kfc_v_strex},
    {"ldmia/stmia.w", "1110100010xxnnnn000xxxxxxxxxxxxx", KFC_MEM, kfc_v_wide_list},
    {"ldmdb/stmdb.w", "1110100100xxnnnn000xxxxxxxxxxxxx", KFC_MEM, kfc_v_wide_list},
    /* Floating point, single then double */
    {"vmla/vmls/vnmla/vnmls", "111011100x0xxxxxxxxx1010xxx0xxxx", 0, 0},
    {"vmul/vnmul/vadd/vsub", "111011100x1xxxxxxxxx1010xxx0xxxx", 0, 0},
    {"vdiv", "111011101x00xxxxxxxx1010x0x0xxxx", 0, 0},
    {"vfma/vfms", "111011101x10xxxxxxxx1010xxx0xxxx", 0, 0},
    {"vfnma/vfnms", "111011101x01xxxxxxxx1010xxx0xxxx", 0, 0},
    {"vsel", "111111100xxxxxxxxxxx1010x0x0xxxx", KFC_NO_IT, 0},
    {"vmaxnm/vminnm", "111111101x00xxxxxxxx1010xxx0xxxx", KFC_NO_IT, 0},
    {"vrinta/n/p/m", "111111101x1110xxxxxx101001x0xxxx", KFC_NO_IT, 0},
    {"vmov/vabs/vneg/vsqrt", "111011101x11000xxxxx1010x1x0xxxx", 0, 0},
    {"vcmp", "111011101x110100xxxx1010x1x0xxxx", 0, 0},
    {"vcmp zero", "111011101x110101xxxx1010x1000000", 0, 0},
    {"vcvt f32 from int", "111011101x111000xxxx1010x1x0xxxx", 0, 0},
    {"vcvt int from f32", "111011101x11110xxxxx101011x0xxxx", 0, 0},
    {"vcvt fixed", "111011101x111x1xxxxx1010x1x0xxxx", 0, kfc_v_fixed},
    {"vcvt f64 from f32", "1110111010110111xxxx101011x0xxxx", 0, 0},
    {"vmov imm", "111011101x11xxxxxxxx10100000xxxx", 0, 0},
    {"vmov core", "11101110000xxxxxtttt1010x0010000", 0, 0},
    {"mrs ipsr", "11110011111011111000dddd00000101", 0, 0},
    {"vmrs", "1110111011110001tttt101000010000", 0, 0},
    {"vmrs flags", "11101110111100011111101000010000", 0, 0},
    {"vldr/vstr", "11101101xx0xnnnnxxxx1010xxxxxxxx", KFC_MEM, 0},
    {"vldm/vstm", "111011001xxxnnnnxxxx1010xxxxxxxx", KFC_MEM, kfc_v_vlist},
    {"vldmdb/vstmdb", "111011010x1xnnnnxxxx1010xxxxxxxx", KFC_MEM, kfc_v_vlist},
    {"vmla/vmls.f64", "11101110000xxxxxxxxx10110x00xxxx", 0, 0},
    {"vmul/vadd/vsub.f64", "11101110001xxxxxxxxx10110x00xxxx", 0, 0},
    {"vdiv.f64", "111011101000xxxxxxxx10110000xxxx", 0, 0},
    {"vfma/vfms.f64", "111011101010xxxxxxxx10110x00xxxx", 0, 0},
    {"vsel.f64", "1111111000xxxxxxxxxx10110000xxxx", KFC_NO_IT, 0},
    {"vrinta/n/p/m.f64", "11111110101110xxxxxx10110100xxxx", KFC_NO_IT, 0},
    {"vmaxnm/vminnm.f64", "111111101000xxxxxxxx10110x00xxxx", KFC_NO_IT, 0},
    {"vmov/vabs/vneg/vsqrt.f64", "111011101011000xxxxx1011x100xxxx", 0, 0},
    {"vcmp.f64", "1110111010110100xxxx1011x100xxxx", 0, 0},
    {"vcvt f32 from f64", "111011101x110111xxxx10111100xxxx", 0, 0},
    {"vcvt f64 from int", "1110111010111000xxxx1011x1x0xxxx", 0, 0},
    {"vcvt int from f64", "111011101x11110xxxxx10111100xxxx", 0, 0},
    {"vcvt fixed.f64", "1110111010111x1xxxxx1011x1x0xxxx", 0, kfc_v_fixed},
    {"vmov core pair", "11101100010xuuuutttt10110001xxxx", 0, kfc_v_pair},
    {"vldr/vstr.f64", "11101101x00xnnnnxxxx1011xxxxxxxx", KFC_MEM, 0},
    {"vldm/vstm.f64", "1110110010xxnnnnxxxx1011xxxxxxx0", KFC_MEM, kfc_v_vlist_d},
};
#define KFC_TEMPLATES ((int)(sizeof(kfc_templates) / sizeof(kfc_templates[0])))

static KfcCase kfc_case(KfcRng *g, int index)
{
    const KfcTemplate *t = &kfc_templates[index];
    KfcCase c;
    int width = (int)strlen(t->bits);
    for (;;) {
        uint32_t field[128] = {0};
        int bits[128] = {0};
        int ok = 1;
        memset(&c, 0, sizeof(c));
        for (int k = 0; k < width; k++) {
            int ch = t->bits[k];
            uint32_t bit = ch == '0' ? 0u : ch == '1' ? 1u : (kfc_rand(g) >> 13) & 1u;
            c.insn = (c.insn << 1) | bit;
            field[ch] = (field[ch] << 1) | bit;
            bits[ch]++;
        }
        for (const char *p = "dnmatu"; *p; p++)
            if (bits[(int)*p] == 4 && (field[(int)*p] == 13 || field[(int)*p] == 15))
                ok = 0;
        if (t->flags & KFC_INDEX && field['m'] == field['n'])
            ok = 0;
        if (!ok || (t->valid && !t->valid(c.insn)))
            continue;
        if (t->flags & KFC_MEM)
            c.base = 1u << field['n'];
        if (t->flags & KFC_INDEX)
            c.index = 1u << field['m'];
        break;
    }
    c.t = t;
    c.wide = width == 32;
    c.cond = (t->flags & (KFC_BRANCH | KFC_NO_IT)) || kfc_below(g, 4) ? -1 : (int)kfc_below(g, 14);
    c.f64 = strstr(t->name, "f64") != NULL;
    c.end = (c.cond >= 0 ? 2u : 0u) + (c.wide ? 4u : 2u) + 2u;
    c.count = t->flags & KFC_BRANCH ? 1 : c.cond >= 0 ? 3 : 2;
    return c;
}

/* The instruction, then a branch to the next one so that the JIT takes it. */
static void kfc_encode(const KfcCase *c, uint16_t out[KFC_STRIDE / 2])
{
    int n = 0;
    if (c->cond >= 0)
        out[n++] = (uint16_t)(0xBF08u | ((uint32_t)c->cond << 4));
    if (c->wide)
        out[n++] = (uint16_t)(c->insn >> 16);
    out[n++] = (uint16_t)c->insn;
    out[n++] = 0xE7FFu;
    while (n < (int)KFC_STRIDE / 2)
        out[n++] = 0xBF00u;
}

static uint32_t kfc_value(KfcRng *g)
{
    static const uint32_t edge[] = {0u, 1u, 2u, 31u, 32u, 33u, 0xFFu, 0x7FFFu, 0x8000u, 0xFFFFu,
                                    0x7FFFFFFFu, 0x80000000u, 0x80000001u, 0xFFFFFFFFu};
    uint32_t v = kfc_rand(g);
    switch (kfc_below(g, 4)) {
    case 0: return edge[kfc_below(g, sizeof(edge) / sizeof(edge[0]))];
    case 1: return v >> kfc_below(g, 32);
    default: return v;
    }
}

static uint32_t kfc_float(KfcRng *g)
{
    static const float edge[] = {0.f, -0.f, 0.5f, -0.5f, 1.f, -1.f, 1.5f, 2.5f, 255.9f,
                                 2147483648.f, -2147483648.f, 3e9f, 4294967296.f, -1e10f, 1e-40f};
    uint32_t bits;
    float f;
    switch (kfc_below(g, 8)) {
    case 0: return kfc_value(g);
    case 1: return 0x7F800000u | (kfc_rand(g) & 0x80000000u);
    case 2:
    case 3: f = edge[kfc_below(g, sizeof(edge) / sizeof(edge[0]))]; break;
    default: f = (float)(int32_t)kfc_rand(g) * (kfc_below(g, 2) ? 1.f : 1e-7f); break;
    }
    memcpy(&bits, &f, 4);
    return bits;
}

static KfcState kfc_state(KfcRng *g, const KfcCase *c)
{
    KfcState s;
    for (int i = 0; i < 15; i++)
        s.r[i] = kfc_value(g);
    s.r[13] = KFC_BASE;
    for (int i = 0; i < 13; i++) {
        if ((c->base >> i) & 1u)
            s.r[i] = KFC_BASE + 4u * kfc_below(g, 16);
        if ((c->index >> i) & 1u)
            s.r[i] = 4u * kfc_below(g, 32);
    }
    if ((c->base >> 14) & 1u)
        s.r[14] = KFC_BASE;
    if ((c->index >> 14) & 1u)
        s.r[14] = 4u * kfc_below(g, 32);
    s.nzcv = kfc_rand(g) & 0xF0000000u;
    s.fpscr = kfc_rand(g) & 0xF0000000u;
    if (c->f64) {
        for (int i = 0; i < 16; i++) {
            float f;
            double d;
            uint32_t b = kfc_float(g);
            memcpy(&f, &b, 4);
            d = kfc_below(g, 4) ? (double)f * 1.0000001 : (double)f;
            memcpy(&s.s[2 * i], &d, 8);
            /* Conversions read an integer or a single from half of it. */
            if (strstr(c->t->name, "from int") || strstr(c->t->name, "from f32"))
                s.s[2 * i] = kfc_float(g), s.s[2 * i + 1] = kfc_value(g);
        }
    } else {
        int ints = strstr(c->t->name, "from int") != NULL;
        for (int i = 0; i < 32; i++)
            s.s[i] = ints ? kfc_value(g) : kfc_float(g);
    }
    return s;
}

/* Which NaN comes out of an operation is not modelled, only that one does. */
static int kfc_same_fp(const uint32_t *a, const uint32_t *b)
{
    for (int i = 0; i < 32; i += 2) {
        double da, db;
        float fa, fb;
        if (a[i] == b[i] && a[i + 1] == b[i + 1])
            continue;
        memcpy(&da, a + i, 8);
        memcpy(&db, b + i, 8);
        if (da != da && db != db)
            continue;
        for (int k = i; k < i + 2; k++) {
            memcpy(&fa, a + k, 4);
            memcpy(&fb, b + k, 4);
            if (a[k] != b[k] && !(fa != fa && fb != fb))
                return 0;
        }
    }
    return 1;
}

/* Prints what the two machines disagree on. Returns 1 when they agree. */
static int kfc_agree(const KfcCase *c, const KfcState *in, const char *who, const char *want_who,
                     const KfcState *got, uint32_t got_pc, const KfcState *want, uint32_t want_pc,
                     int same_memory, int quiet)
{
    int same = got_pc == want_pc && got->nzcv == want->nzcv && got->fpscr == want->fpscr &&
               memcmp(got->r, want->r, sizeof(got->r)) == 0 && kfc_same_fp(got->s, want->s) &&
               same_memory;
    if (same || quiet)
        return same;
    printf("FAIL insn %s: %0*x%s\n", c->t->name, c->wide ? 8 : 4, c->insn, c->cond >= 0 ? " in IT" : "");
    printf("  %-12s %-10s %-10s before\n", "", who, want_who);
    for (int i = 0; i < 15; i++)
        if (got->r[i] != want->r[i])
            printf("  r%-11d %08x   %08x   %08x\n", i, got->r[i], want->r[i], in->r[i]);
    if (got_pc != want_pc)
        printf("  %-12s %08x   %08x\n", "pc", got_pc, want_pc);
    if (got->nzcv != want->nzcv)
        printf("  %-12s %08x   %08x   %08x\n", "flags", got->nzcv, want->nzcv, in->nzcv);
    if (got->fpscr != want->fpscr)
        printf("  %-12s %08x   %08x   %08x\n", "fp flags", got->fpscr, want->fpscr, in->fpscr);
    for (int i = 0; i < 32; i++)
        if (got->s[i] != want->s[i])
            printf("  s%-11d %08x   %08x   %08x\n", i, got->s[i], want->s[i], in->s[i]);
    if (!same_memory)
        printf("  memory differs\n");
    return 0;
}
