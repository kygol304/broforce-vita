/* alignfix.c -- see alignfix.h. Pure C, also built on the PC for its test. */
#include "utils/alignfix.h"

typedef struct __attribute__((packed)) { uint32_t v; } u32u;
#ifdef ALIGNFIX_TEST
uint8_t *alignfix_mem;
#define P(a) ((u32u *) (alignfix_mem + (a)))
#else
#define P(a) ((u32u *) (uintptr_t) (a))
#endif

static uint32_t rd(uint32_t a) { return P(a)->v; }
static void wr(uint32_t a, uint32_t v) { P(a)->v = v; }
static int bits(uint32_t v) { return __builtin_popcount(v); }

/* ldm/stm in all four modes; ia/ib/da/db from the P and U bits. */
static int multi(uint32_t r[16], uint32_t insn, uint32_t list, int *jumped) {
    int p = insn >> 24 & 1, u = insn >> 23 & 1, s = insn >> 22 & 1, w = insn >> 21 & 1, load = insn >> 20 & 1;
    uint32_t rn = insn >> 16 & 15, n = 4u * bits(list), base = r[rn];
    if (s || !list || rn == 15) return 0;
    if (!load && (list & 0x8000)) return 0;
    uint32_t a = u ? base + (p ? 4 : 0) : base - n + (p ? 0 : 4);
    uint32_t v[16];
    int k = 0;
    if (load) {
        for (int i = 0; i < 16; i++) if (list >> i & 1) { v[k] = rd(a + 4u * k); k++; }
        if (w) r[rn] = u ? base + n : base - n;
        k = 0;
        for (int i = 0; i < 16; i++) if (list >> i & 1) r[i] = v[k++];
        *jumped = list >> 15 & 1;
    } else {
        for (int i = 0; i < 16; i++) if (list >> i & 1) { wr(a + 4u * k, r[i]); k++; }
        if (w) r[rn] = u ? base + n : base - n;
    }
    return 1;
}

/* vldr/vstr/vldm/vstm; same fields in ARM and Thumb. pc = value the
 * instruction reads for r15. */
static int vfp(uint32_t r[16], uint64_t d[32], uint32_t insn, uint32_t pc) {
    int p = insn >> 24 & 1, u = insn >> 23 & 1, w = insn >> 21 & 1, load = insn >> 20 & 1, dbl = insn >> 8 & 1;
    uint32_t rn = insn >> 16 & 15, imm = (insn & 255) * 4, vd = insn >> 12 & 15, x = insn >> 22 & 1;
    uint32_t *s = (uint32_t *) d;
    uint32_t base = rn == 15 ? (pc & ~3u) : r[rn], a, words;
    if ((insn >> 9 & 7) != 5) return 0;
    uint32_t first = dbl ? (x << 4 | vd) * 2 : (vd << 1 | x);
    if (p && !w) {
        a = u ? base + imm : base - imm;
        words = dbl ? 2 : 1;
    } else {
        if (p == u || (rn == 15 && w)) return 0;   /* 64-bit core transfers, undefined */
        words = dbl ? (insn & 0xfe) : (insn & 255);
        a = u ? base : base - imm;
        if (w) r[rn] = u ? base + imm : base - imm;
    }
    if (!words || first + words > (dbl ? 64u : 32u)) return 0;
    for (uint32_t i = 0; i < words; i++) {
        if (load) s[first + i] = rd(a + 4 * i);
        else wr(a + 4 * i, s[first + i]);
    }
    return 1;
}

/* vld1/vst1 of 1 to 4 whole registers (the only NEON form whose layout does
 * not depend on the element size on a little endian machine). */
static int neon(uint32_t r[16], uint64_t d[32], uint32_t insn) {
    uint32_t type = insn >> 8 & 15, rn = insn >> 16 & 15, rm = insn & 15, load = insn >> 21 & 1;
    uint32_t vd = (insn >> 22 & 1) << 4 | (insn >> 12 & 15), n;
    uint32_t *s = (uint32_t *) d;
    if (insn >> 23 & 1 || insn >> 20 & 1) return 0;
    if (type == 7) n = 1; else if (type == 10) n = 2; else if (type == 6) n = 3; else if (type == 2) n = 4; else return 0;
    if (vd + n > 32 || rn == 15) return 0;
    uint32_t a = r[rn];
    for (uint32_t i = 0; i < 2 * n; i++) {
        if (load) s[2 * vd + i] = rd(a + 4 * i);
        else wr(a + 4 * i, s[2 * vd + i]);
    }
    if (rm == 13) r[rn] = a + 8 * n;
    else if (rm != 15) r[rn] = a + r[rm];
    return 1;
}

static void dual(uint32_t r[16], uint32_t a, uint32_t t, uint32_t t2, int load, int wb, uint32_t rn, uint32_t nb) {
    if (load) {
        uint32_t x = rd(a), y = rd(a + 4);
        if (wb) r[rn] = nb;
        r[t] = x; r[t2] = y;
    } else {
        wr(a, r[t]); wr(a + 4, r[t2]);
        if (wb) r[rn] = nb;
    }
}

int alignfix(uint32_t r[16], uint64_t d[32], uint32_t *cpsr, uint32_t insn, int thumb, int wide) {
    uint32_t pc = r[15];
    int ok = 0, jumped = 0;
    if (!thumb) {
        if (insn >> 28 == 15) {
            if ((insn >> 24 & 15) == 4) ok = neon(r, d, insn);
        } else if ((insn >> 25 & 7) == 4) {
            ok = multi(r, insn, insn & 0xffff, &jumped);
        } else if ((insn >> 25 & 7) == 6) {
            ok = vfp(r, d, insn, pc + 8);
        } else if ((insn >> 25 & 7) == 0 && !(insn >> 20 & 1) && (insn & 0xd0) == 0xd0) {
            int p = insn >> 24 & 1, u = insn >> 23 & 1, imm = insn >> 22 & 1, w = insn >> 21 & 1, load = !(insn >> 5 & 1);
            uint32_t rn = insn >> 16 & 15, t = insn >> 12 & 15, rm = insn & 15;
            if ((t & 1) || t == 14 || (!imm && rm == 15) || (!p && w)) return 0;
            uint32_t off = imm ? ((insn >> 4 & 0xf0) | (insn & 15)) : r[rm];
            uint32_t base = rn == 15 ? pc + 8 : r[rn], nb = u ? base + off : base - off;
            if ((!p || w) && (rn == 15 || rn == t || rn == t + 1)) return 0;   /* unpredictable */
            dual(r, p ? nb : base, t, t + 1, load, !p || w, rn, nb);
            ok = 1;
        }
    } else if (!wide) {
        uint32_t list = insn & 255, rn = insn >> 8 & 7;
        if ((insn & 0xf800) == 0xc000) ok = multi(r, 0x00a00000u | rn << 16, list, &jumped);
        else if ((insn & 0xf800) == 0xc800) ok = multi(r, 0x00900000u | (list >> rn & 1 ? 0 : 1u << 21) | rn << 16, list, &jumped);
        else if ((insn & 0xfe00) == 0xb400) ok = multi(r, 0x01200000u | 13u << 16, list | (insn & 0x100 ? 0x4000 : 0), &jumped);
        else if ((insn & 0xfe00) == 0xbc00) ok = multi(r, 0x00b00000u | 13u << 16, list | (insn & 0x100 ? 0x8000 : 0), &jumped);
    } else {
        uint32_t hi = insn >> 16;
        if ((hi & 0xff10) == 0xf900 || (hi & 0xff10) == 0xf910) {
            ok = neon(r, d, insn);
        } else if ((hi & 0xfe00) == 0xec00) {
            ok = vfp(r, d, insn, pc + 4);
        } else if ((hi & 0xfe40) == 0xe800) {
            uint32_t op = hi >> 7 & 3;
            if (op == 1 || op == 2) ok = multi(r, insn, insn & 0xffff, &jumped);
        } else if ((hi & 0xfe40) == 0xe840) {
            int p = insn >> 24 & 1, u = insn >> 23 & 1, w = insn >> 21 & 1, load = insn >> 20 & 1;
            uint32_t rn = insn >> 16 & 15, t = insn >> 12 & 15, t2 = insn >> 8 & 15, off = (insn & 255) * 4;
            if ((!p && !w) || t == 13 || t == 15 || t2 == 13 || t2 == 15) return 0;   /* exclusives, table branches */
            if (w && (rn == 15 || rn == t || rn == t2)) return 0;
            uint32_t base = rn == 15 ? ((pc + 4) & ~3u) : r[rn], nb = u ? base + off : base - off;
            dual(r, p ? nb : base, t, t2, load, w, rn, nb);
            ok = 1;
        }
    }
    if (!ok) return 0;
    if (!jumped) {
        r[15] = pc + (thumb && !wide ? 2 : 4);
    } else if (r[15] & 1) {
        *cpsr |= 0x20; r[15] &= ~1u;
    } else {
        *cpsr &= ~0x20u; r[15] &= ~3u;
    }
    if (thumb) {   /* next step of an IT block */
        uint32_t it = (*cpsr >> 8 & 0xfc) | (*cpsr >> 25 & 3);
        it = (it & 7) ? ((it & 0xe0) | (it << 1 & 0x1f)) : 0;
        *cpsr = (*cpsr & ~0x0600fc00u) | (it & 0xfc) << 8 | (it & 3) << 25;
    }
    return 1;
}
