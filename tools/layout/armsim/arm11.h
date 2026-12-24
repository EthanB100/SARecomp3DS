/* arm11.h - a user-mode ARMv6K + VFPv2 simulator that counts (docs/design/code-order.md).
 *
 * It runs the finished 3DS program's own code. Counted are, for each code word, how often it was fetched (also when its
 * condition failed), and the misses of the console's two caches: 16 KB, four ways, lines of 32 bytes, round robin. The
 * ARM11 also fetches on behind a branch before it goes elsewhere: 6 words when the branch is turned at issue (it was seen
 * lately: a table of 128), 12 when only at execute (im2; im is the path alone). Floats are the PC's SSE with
 * flush-to-zero and the guest's rounding. What the program does not use ends the run ("die"). */
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <setjmp.h>
#include <xmmintrin.h>
#include <emmintrin.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define END_PC 0xFFFF0000u
#define TEXT_LO 0x00100000u
#define TEXT_HI 0x02800000u           /* counted code words */

static u8 *pg[65536];
static u32 R[16], S[32];
static u32 Nf, Zf, Cf, Vf, vN, vZ, vC, vV, fpscr = 0x03000000;
static u64 g_n;                        /* instructions executed */
static u32 *g_cnt;                     /* per code word */
static int g_count = 1;
static u64 g_dm, g_dacc;
static u32 dc_tag[128][4]; static u8 dc_rr[128];
static u32 g_tls_page = 0x1FF82000u;

static void die(const char *m, u32 a, u32 b);
static u8 *newpage(u32 a) {
    u8 *p = calloc(1, 65536 + 8);
    if (!p) { fprintf(stderr, "out of memory\n"); exit(3); }
    pg[a >> 16] = p;
    return p;
}
static int g_strict = 1;
static u8 *fault(u32 a) {
    if (g_strict && a < 0x00100000u) die("access to an unmapped address", a, R[15]);
    return newpage(a);
}
#define PG(a) (LIKELY(pg[(a) >> 16] != NULL) ? pg[(a) >> 16] : fault(a))

/* one way the code may lie in memory, and what the instruction cache then does: map 0 is the program as it was linked,
 * the others (-map) are trials without a build: where each code word would stand */
typedef struct { const u32 *at; u32 tag[128][4], tag2[128][4], btb[128], last, line; u8 rr[128], rr2[128]; u64 im, im2, tk; } Layout;
#define MAXLAY 9
static Layout g_lay[MAXLAY]; static int g_nlay = 1;
static inline int lookup4(u32 (*t)[4], u8 *rr, u32 line) { u32 s = line & 127, *q = t[s]; if (q[0] == line || q[1] == line || q[2] == line || q[3] == line) return 0; q[rr[s]] = line; rr[s] = (rr[s] + 1) & 3; return 1; }
static inline void fetch(Layout *l, u32 pc) {
    if (l->at && pc >= TEXT_LO && pc < TEXT_HI) pc = l->at[(pc - TEXT_LO) >> 2];
    if (pc != l->last + 4) {                  /* a branch was taken: at l->last */
        u32 b = l->last, k = (b >> 2) & 127, r = l->btb[k] == b ? 6 : 12;
        l->tk++; l->btb[k] = b;
        for (u32 x = b >> 5; x <= (b + 4 * r) >> 5; x++) l->im2 += lookup4(l->tag2, l->rr2, x);
        l->line = ~0u;
    }
    l->last = pc;
    if (pc >> 5 != l->line) { l->line = pc >> 5; l->im += lookup4(l->tag, l->rr, l->line); l->im2 += lookup4(l->tag2, l->rr2, l->line); }
}
/* who calls which function (OUT/NAME.edg: g_fidx names for each code word its function's start), and every branch that was
 * taken (OUT/NAME.jmp: the branch, where it went) */
typedef struct { u32 a, b, n; } Pair;
typedef struct { Pair *e; u32 bits, used; } Tally;
static Tally g_calls = {NULL, 17, 0}, g_jumps = {NULL, 20, 0};
static u32 *g_fidx, g_prevpc;
static void tally(Tally *t, u32 a, u32 b) {
    const u32 mask = (1u << t->bits) - 1;
    for (u32 k = (a * 0x9E3779B1u ^ b * 0x85EBCA6Bu) >> (32 - t->bits);; k = (k + 1) & mask) {
        Pair *e = &t->e[k];
        if (!e->n) {
            *e = (Pair){a, b, 1};
            if (++t->used > mask / 2) { fprintf(stderr, "too many calls or branches\n"); exit(3); }
            return;
        }
        if (e->a == a && e->b == b) { e->n++; return; }
    }
}
static inline u32 pk32(u32 a);
static inline void calls(u32 pc) {
    if (pc != g_prevpc + 4 && pc >= TEXT_LO && pc < TEXT_HI && g_prevpc >= TEXT_LO && g_prevpc < TEXT_HI) {
        const u32 w = pk32(g_prevpc), a = g_fidx[(g_prevpc - TEXT_LO) >> 2];
        if (g_fidx[(pc - TEXT_LO) >> 2] == pc && a && a != pc) tally(&g_calls, a, pc);
        if ((w & 0x0F000000u) == 0x0A000000u || (w & 0x0FFFFFF0u) == 0x008FF100u) tally(&g_jumps, g_prevpc, pc); /* b, and a switch */
    }
    g_prevpc = pc;
}
static inline void dtouch(u32 a) {
    u32 line = a >> 5, set = line & 127; g_dacc++;
    u32 *t = dc_tag[set];
    if (t[0] == line || t[1] == line || t[2] == line || t[3] == line) return;
    t[dc_rr[set]] = line; dc_rr[set] = (dc_rr[set] + 1) & 3; g_dm++;
}
static inline u32 rd8(u32 a) { dtouch(a); return PG(a)[a & 0xFFFF]; }
static inline u32 rd16(u32 a) { dtouch(a); u8 *p = PG(a); if (UNLIKELY((a & 0xFFFF) == 0xFFFF)) return p[0xFFFF] | PG(a + 1)[0] << 8; u16 v; memcpy(&v, p + (a & 0xFFFF), 2); return v; }
static inline u32 rd32(u32 a) {
    dtouch(a); u32 o = a & 0xFFFF; u8 *p = PG(a); u32 v;
    if (UNLIKELY(o > 0xFFFC)) { v = 0; for (int i = 0; i < 4; i++) v |= (u32)PG(a + i)[(a + i) & 0xFFFF] << 8 * i; return v; }
    memcpy(&v, p + o, 4); return v;
}
static inline void wr8(u32 a, u32 v) { dtouch(a); PG(a)[a & 0xFFFF] = (u8)v; }
static inline void wr16(u32 a, u32 v) { dtouch(a); u8 *p = PG(a); if (UNLIKELY((a & 0xFFFF) == 0xFFFF)) { p[0xFFFF] = (u8)v; PG(a + 1)[0] = (u8)(v >> 8); return; } u16 w = (u16)v; memcpy(p + (a & 0xFFFF), &w, 2); }
static inline void wr32(u32 a, u32 v) {
    dtouch(a); u32 o = a & 0xFFFF; u8 *p = PG(a);
    if (UNLIKELY(o > 0xFFFC)) { for (int i = 0; i < 4; i++) PG(a + i)[(a + i) & 0xFFFF] = (u8)(v >> 8 * i); return; }
    memcpy(p + o, &v, 4);
}
/* for the harness: no cache effect */
static inline u32 pk32(u32 a) { u32 v; memcpy(&v, PG(a) + (a & 0xFFFF), 4); return v; }
static void po32(u32 a, u32 v) { memcpy(PG(a) + (a & 0xFFFF), &v, 4); }
static void rdb(u32 a, void *d, u32 n) { u8 *q = d; while (n) { u32 k = 65536 - (a & 0xFFFF); if (k > n) k = n; memcpy(q, PG(a) + (a & 0xFFFF), k); a += k; q += k; n -= k; } }
static void wrb(u32 a, const void *d, u32 n) { const u8 *q = d; while (n) { u32 k = 65536 - (a & 0xFFFF); if (k > n) k = n; memcpy(PG(a) + (a & 0xFFFF), q, k); a += k; q += k; n -= k; } }

/* ---- floats ---- */
static inline float fb(u32 u) { float f; memcpy(&f, &u, 4); return f; }
static inline u32 bf(float f) { u32 u; memcpy(&u, &f, 4); return u; }
static inline u32 canon(__m128 r) { u32 u = (u32)_mm_cvtsi128_si32(_mm_castps_si128(r)); return (u & 0x7FFFFFFF) > 0x7F800000 ? 0x7FC00000 : u; }
#define SSV(u) _mm_castsi128_ps(_mm_cvtsi32_si128((int)(u)))
static inline u32 fadd(u32 a, u32 b) { return canon(_mm_add_ss(SSV(a), SSV(b))); }
static inline u32 fsub(u32 a, u32 b) { return canon(_mm_sub_ss(SSV(a), SSV(b))); }
static inline u32 fmul(u32 a, u32 b) { return canon(_mm_mul_ss(SSV(a), SSV(b))); }
static inline u32 fdiv(u32 a, u32 b) { return canon(_mm_div_ss(SSV(a), SSV(b))); }
static inline u32 fsqr(u32 a) { return canon(_mm_sqrt_ss(SSV(a))); }
static void set_fpscr(u32 v) {
    static const u32 rm[4] = {_MM_ROUND_NEAREST, _MM_ROUND_UP, _MM_ROUND_DOWN, _MM_ROUND_TOWARD_ZERO};
    fpscr = v; vN = v >> 31; vZ = v >> 30 & 1; vC = v >> 29 & 1; vV = v >> 28 & 1;
    if (v >> 16 & 7) die("VFP vector length", v, R[15]);
    _mm_setcsr(0x1F80 | rm[v >> 22 & 3] | (v >> 24 & 1 ? 0x8040 : 0));
}
static double rdd(int d) { u64 v = (u64)S[2 * d + 1] << 32 | S[2 * d]; double x; memcpy(&x, &v, 8); return x; }
static void wdd(int d, double x) { u64 v; memcpy(&v, &x, 8); S[2 * d] = (u32)v; S[2 * d + 1] = (u32)(v >> 32); }
static void vcmp_(double a, double b) { if (a != a || b != b) { vN = 0; vZ = 0; vC = 1; vV = 1; } else if (a == b) { vN = 0; vZ = 1; vC = 1; vV = 0; } else if (a < b) { vN = 1; vZ = vC = vV = 0; } else { vN = vZ = 0; vC = 1; vV = 0; } }
static u32 toint(double x, int sg, int zero) {
    if (x != x) return 0;
    if (!zero) { u32 rm = fpscr >> 22 & 3; x = rm == 0 ? nearbyint(x) : rm == 1 ? ceil(x) : rm == 2 ? floor(x) : trunc(x); }
    else x = trunc(x);
    if (sg) { if (x >= 2147483647.0) return 0x7FFFFFFF; if (x <= -2147483648.0) return 0x80000000u; return (u32)(s32)x; }
    if (x >= 4294967295.0) return 0xFFFFFFFFu; if (x <= 0) return 0; return (u32)x;
}
static double daz(u32 u) { if ((u & 0x7F800000) == 0) u &= 0x80000000; return fb(u); }

/* ---- hooks: the word 0xE7Fxxxxx (udf) at a hooked address; the original word is kept ---- */
typedef int (*Hook)(void);              /* returns 0: return to the caller (R14); 1: run the original instruction; 2: stop the run */
static struct { u32 pc, w; Hook f; } hk[256]; static int nhk;
static void hook(u32 pc, Hook f) { if (!pc) return; for (int i = 0; i < nhk; i++) if (hk[i].pc == pc) { hk[i].f = f; return; } hk[nhk].pc = pc; hk[nhk].w = pk32(pc); hk[nhk].f = f; po32(pc, 0xE7F000F0u | (nhk & 15) | (nhk >> 4) << 8); nhk++; }
static void (*g_svc)(u32 n);

static inline int cond(u32 cc) {
    switch (cc) {
    case 0: return Zf; case 1: return !Zf; case 2: return Cf; case 3: return !Cf; case 4: return Nf; case 5: return !Nf; case 6: return Vf; case 7: return !Vf;
    case 8: return Cf && !Zf; case 9: return !Cf || Zf; case 10: return Nf == Vf; case 11: return Nf != Vf; case 12: return !Zf && Nf == Vf; case 13: return Zf || Nf != Vf;
    }
    return 1;
}
static const char *symname(u32 a);
static jmp_buf g_jb; static int g_jbon; static char g_diemsg[256];
static void die(const char *m, u32 a, u32 b) {
    if (g_jbon) { snprintf(g_diemsg, 256, "%s: %08X, pc %08X (%s) lr %08X (%s)", m, a, b, symname(b), R[14], symname(R[14])); longjmp(g_jb, 1); }
    fprintf(stderr, "SIM: %s: %08X, pc %08X (%s) lr %08X (%s) after %llu instructions\n", m, a, b, symname(b), R[14], symname(R[14]), (unsigned long long)g_n);
    for (int i = 0; i < 16; i++) fprintf(stderr, "r%d=%08X%s", i, R[i], i == 7 || i == 15 ? "\n" : " ");
    exit(4);
}
static void vfp(u32 w, u32 pc);
static u32 ge_;                         /* the SIMD GE bits */

static int sim_run(u32 entry, u64 limit) {   /* runs until END_PC; 0, or 2 when a hook stopped it */
    u32 pc = entry; u32 lr0 = R[14]; u64 n0 = g_n;
    R[14] = END_PC;
    for (;;) {
        if (UNLIKELY(pc == END_PC)) break;
        u8 *p = pg[pc >> 16];
        if (UNLIKELY(!p)) die("code outside the program", pc, R[15]);
        u32 w; memcpy(&w, p + (pc & 0xFFFF), 4);
        R[15] = pc;
        if (g_count) {
            g_n++;
            calls(pc);
            if (LIKELY(pc >= TEXT_LO && pc < TEXT_HI)) g_cnt[(pc - TEXT_LO) >> 2]++;
            for (int k = 0; k < g_nlay; k++) fetch(&g_lay[k], pc);
        } else g_n++;
        if (UNLIKELY(g_n - n0 > limit)) die("instruction limit", (u32)limit, pc);
    again:;
        u32 next = pc + 4, cc = w >> 28;
        if (cc != 14) {
            if (cc == 15) {
                if ((w & 0x0D70F000) == 0x0550F000) { pc = next; continue; }            /* pld */
                if ((w & 0x0FFFFFFF) == 0x057FF01F) { pc = next; continue; }            /* clrex */
                if ((w & 0x0E000000) == 0x0A000000) die("blx imm", w, pc);
                die("unconditional", w, pc);
            }
            if (!cond(cc)) { pc = next; continue; }
        }
        u32 rn = w >> 16 & 15, rd = w >> 12 & 15, rs = w >> 8 & 15, rm = w & 15;
#define RG(i) ((i) == 15 ? pc + 8 : R[i])
        switch (w >> 25 & 7) {
        case 0:
            if ((w & 0x90) == 0x90) {
                u32 op = w >> 5 & 3;
                if (op == 0) {
                    if ((w & 0x0FF00FFF) == 0x01900F9F) { R[rd] = rd32(R[rn]); break; }
                    if ((w & 0x0FF00FF0) == 0x01800F90) { wr32(R[rn], R[rm]); R[rd] = 0; break; }
                    if ((w & 0x0FF00FFF) == 0x01D00F9F) { R[rd] = rd8(R[rn]); break; }
                    if ((w & 0x0FF00FF0) == 0x01C00F90) { wr8(R[rn], R[rm]); R[rd] = 0; break; }
                    if (w >> 24 & 1) die("swp/ldrex", w, pc);
                    u32 o = w >> 21 & 7, sf = w >> 20 & 1;
                    if (o == 0) R[rn] = R[rm] * R[rs];
                    else if (o == 1) R[rn] = R[rm] * R[rs] + R[rd];
                    else if (o == 2) { u64 t = (u64)R[rm] * R[rs] + R[rd] + R[rn]; R[rd] = (u32)t; R[rn] = (u32)(t >> 32); }
                    else if (o == 4 || o == 5) { u64 t = (u64)R[rm] * R[rs]; if (o == 5) t += (u64)R[rn] << 32 | R[rd]; R[rd] = (u32)t; R[rn] = (u32)(t >> 32); if (sf) { Nf = R[rn] >> 31; Zf = !t; } }
                    else if (o == 6 || o == 7) { s64 t = (s64)(s32)R[rm] * (s32)R[rs]; if (o == 7) t += (s64)((u64)R[rn] << 32 | R[rd]); R[rd] = (u32)t; R[rn] = (u32)((u64)t >> 32); if (sf) { Nf = R[rn] >> 31; Zf = !t; } }
                    else die("multiply", w, pc);
                    if (sf && o < 2) { Nf = R[rn] >> 31; Zf = !R[rn]; }
                    break;
                }
                u32 pre = w >> 24 & 1, up = w >> 23 & 1, imm = w >> 22 & 1, wbk = w >> 21 & 1, ld = w >> 20 & 1;
                u32 off = imm ? (w >> 4 & 0xF0) | (w & 15) : R[rm], b = RG(rn), e = up ? b + off : b - off, a = pre ? e : b;
                if (ld) {
                    u32 v = op == 1 ? rd16(a) : op == 2 ? (u32)(s32)(s8)rd8(a) : (u32)(s32)(s16)rd16(a);
                    if (!pre || wbk) R[rn] = e;
                    if (rd == 15) die("ldrh pc", w, pc);
                    R[rd] = v;
                } else if (op == 1) { wr16(a, RG(rd)); if (!pre || wbk) R[rn] = e; }
                else if (op == 2) { u32 v = rd32(a), v2 = rd32(a + 4); if (!pre || wbk) R[rn] = e; R[rd] = v; R[rd + 1] = v2; }
                else { wr32(a, R[rd]); wr32(a + 4, R[rd + 1]); if (!pre || wbk) R[rn] = e; }
                break;
            }
            if ((w & 0x01900000) == 0x01000000) {
                if ((w & 0x0FFFFFF0) == 0x012FFF10) { next = RG(rm) & ~1u; break; }
                if ((w & 0x0FFFFFF0) == 0x012FFF30) { u32 t = RG(rm) & ~1u; R[14] = pc + 4; next = t; break; }
                if ((w & 0x0FFF0FF0) == 0x016F0F10) { R[rd] = R[rm] ? (u32)__builtin_clz(R[rm]) : 32; break; }
                if ((w & 0x0FBF0FFF) == 0x010F0000) { R[rd] = Nf << 31 | Zf << 30 | Cf << 29 | Vf << 28 | ge_ << 16 | 0x10; break; }
                if ((w & 0x0FB0FFF0) == 0x0120F000) { u32 v = R[rm]; if (w >> 19 & 1) { Nf = v >> 31; Zf = v >> 30 & 1; Cf = v >> 29 & 1; Vf = v >> 28 & 1; } if (w >> 18 & 1) ge_ = v >> 16 & 15; break; }
#define HL(reg, t) ((s32)(s16)(R[reg] >> ((t) ? 16 : 0)))
                u32 o = w >> 21 & 3;
                if ((w & 0x90) == 0x80) {
                    if (o == 3) { R[rn] = (u32)(HL(rm, w >> 5 & 1) * HL(rs, w >> 6 & 1)); break; }
                    if (o == 0) { R[rn] = (u32)(HL(rm, w >> 5 & 1) * HL(rs, w >> 6 & 1)) + R[rd]; break; }
                    if (o == 1) { s64 t = (s64)(s32)R[rm] * HL(rs, w >> 6 & 1) >> 16; R[rn] = (u32)t + (w >> 5 & 1 ? 0 : R[rd]); break; }
                    s64 t = (s64)HL(rm, w >> 5 & 1) * HL(rs, w >> 6 & 1) + (s64)((u64)R[rn] << 32 | R[rd]); R[rd] = (u32)t; R[rn] = (u32)((u64)t >> 32); break;
                }
                if ((w & 0x0F900FF0) == 0x01000050) {
                    s64 a = (s32)R[rm], b = (s32)R[rn]; if (o & 2) { b *= 2; b = b > 0x7FFFFFFF ? 0x7FFFFFFF : b < -0x80000000LL ? -0x80000000LL : b; }
                    s64 t = o & 1 ? a - b : a + b; R[rd] = (u32)(t > 0x7FFFFFFF ? 0x7FFFFFFF : t < -0x80000000LL ? -0x80000000LL : t); break;
                }
                die("miscellaneous", w, pc);
            }
            /* fall through */
        case 1: {
            if ((w >> 25 & 7) == 1 && (w & 0x01900000) == 0x01000000) {
                if ((w & 0x0FFFFF00) == 0x0320F000) break;                             /* nop, wfe ... */
                if ((w & 0x0FB0F000) == 0x0320F000) { u32 rot = (w >> 8 & 15) * 2, v = w & 255; if (rot) v = v >> rot | v << (32 - rot); if (w >> 19 & 1) { Nf = v >> 31; Zf = v >> 30 & 1; Cf = v >> 29 & 1; Vf = v >> 28 & 1; } break; }
                die("msr/movw", w, pc);
            }
            u32 op = w >> 21 & 15, sf = w >> 20 & 1, x, c = Cf;
            if (w >> 25 & 1) { u32 rot = (w >> 8 & 15) * 2; x = w & 255; if (rot) { x = x >> rot | x << (32 - rot); c = x >> 31; } }
            else {
                u32 ty = w >> 5 & 3;
                if (w & 16) {
                    u32 n = R[rs] & 255, v = rm == 15 ? pc + 12 : R[rm];
                    if (!n) x = v;
                    else if (ty == 0) { if (n < 32) { c = v >> (32 - n) & 1; x = v << n; } else { c = n == 32 ? v & 1 : 0; x = 0; } }
                    else if (ty == 1) { if (n < 32) { c = v >> (n - 1) & 1; x = v >> n; } else { c = n == 32 ? v >> 31 : 0; x = 0; } }
                    else if (ty == 2) { if (n >= 32) { x = (u32)((s32)v >> 31); c = v >> 31; } else { c = v >> (n - 1) & 1; x = (u32)((s32)v >> n); } }
                    else { n &= 31; x = n ? v >> n | v << (32 - n) : v; c = x >> 31; }
                } else {
                    u32 n = w >> 7 & 31, v = RG(rm);
                    if (ty == 0) { if (n) { c = v >> (32 - n) & 1; x = v << n; } else x = v; }
                    else if (ty == 1) { if (n) { c = v >> (n - 1) & 1; x = v >> n; } else { c = v >> 31; x = 0; } }
                    else if (ty == 2) { if (n) { c = v >> (n - 1) & 1; x = (u32)((s32)v >> n); } else { c = v >> 31; x = (u32)((s32)v >> 31); } }
                    else if (n) { c = v >> (n - 1) & 1; x = v >> n | v << (32 - n); }
                    else { x = v >> 1 | Cf << 31; c = v & 1; }
                }
            }
            u32 a = rn == 15 ? pc + ((w >> 25 & 7) == 0 && (w & 16) ? 12 : 8) : R[rn], v = 0; u64 t; int ar = 0, wr = 1;
#define ADC(p, q, ci) do { u32 p_ = (p), q_ = (q); t = (u64)p_ + q_ + (ci); v = (u32)t; if (sf) { ar = 1; Cf = (u32)(t >> 32); Vf = ((p_ ^ v) & (q_ ^ v)) >> 31; } } while (0)
            switch (op) {
            case 0: v = a & x; break; case 1: v = a ^ x; break; case 2: ADC(a, ~x, 1); break; case 3: ADC(~a, x, 1); break;
            case 4: ADC(a, x, 0); break; case 5: ADC(a, x, Cf); break; case 6: ADC(a, ~x, Cf); break; case 7: ADC(~a, x, Cf); break;
            case 8: v = a & x; wr = 0; break; case 9: v = a ^ x; wr = 0; break; case 10: ADC(a, ~x, 1); wr = 0; break; case 11: ADC(a, x, 0); wr = 0; break;
            case 12: v = a | x; break; case 13: v = x; break; case 14: v = a & ~x; break; case 15: v = ~x; break;
            }
            if (sf) { Nf = v >> 31; Zf = !v; if (!ar) Cf = c; }
            if (wr) { if (rd == 15) { next = v & ~1u; } else R[rd] = v; }
            break;
        }
        case 3:
            if (w & 16) {
                u32 o = w >> 20 & 0xFF;
                if ((o & 0xF8) == 0x68 && (w >> 4 & 15) == 7) {
                    u32 rot = (w >> 10 & 3) * 8, v = R[rm]; if (rot) v = v >> rot | v << (32 - rot);
                    u32 g;
                    switch (o & 7) {
                    case 2: g = (u32)(s32)(s8)v; break; case 3: g = (u32)(s32)(s16)v; break; case 6: g = v & 255; break; case 7: g = v & 65535; break;
                    case 0: g = ((u32)(s32)(s8)v & 0xFFFF) | (u32)(s32)(s8)(v >> 16) << 16; if (rn != 15) g = ((R[rn] + g) & 0xFFFF) | ((R[rn] >> 16) + (g >> 16)) << 16; R[rd] = g; goto done;
                    case 4: g = v & 0x00FF00FF; if (rn != 15) g = ((R[rn] + g) & 0xFFFF) | ((R[rn] >> 16) + (g >> 16)) << 16; R[rd] = g; goto done;
                    default: die("extend", w, pc); g = 0;
                    }
                    R[rd] = rn == 15 ? g : R[rn] + g; break;
                }
                if ((w & 0x0FFF0FF0) == 0x06BF0F30) { R[rd] = __builtin_bswap32(R[rm]); break; }
                if ((w & 0x0FFF0FF0) == 0x06BF0FB0) { u32 v = R[rm]; R[rd] = (v & 0xFF00FF) << 8 | (v >> 8 & 0xFF00FF); break; }
                if ((w & 0x0FFF0FF0) == 0x06FF0FB0) { R[rd] = (u32)(s32)(s16)__builtin_bswap16((u16)R[rm]); break; }
                if ((w & 0x0FE00030) == 0x06E00010) { u32 n = w >> 16 & 31, sh = w >> 7 & 31; s64 a = w & 64 ? (s32)R[rm] >> (sh ? sh : 31) : (s32)(R[rm] << sh); s64 hi = (1LL << n) - 1; R[rd] = (u32)(a < 0 ? 0 : a > hi ? hi : a); break; }
                if ((w & 0x0FE00030) == 0x06A00010) { u32 n = (w >> 16 & 31) + 1, sh = w >> 7 & 31; s64 a = w & 64 ? (s32)R[rm] >> (sh ? sh : 31) : (s32)(R[rm] << sh); s64 hi = (1LL << (n - 1)) - 1; R[rd] = (u32)(s32)(a < -hi - 1 ? -hi - 1 : a > hi ? hi : a); break; }
                if ((w & 0x0FF00FF0) == 0x06E00F30) { u32 n = rn; for (u32 k = 0, out = 0; k < 2; k++) { s32 a = (s16)(R[rm] >> 16 * k), hi = (1 << n) - 1; a = a < 0 ? 0 : a > hi ? hi : a; out |= (u32)(a & 0xFFFF) << 16 * k; if (k) R[rd] = out; } break; }
                if ((w & 0x0FF00030) == 0x06800010) { u32 sh = w >> 7 & 31; if (w & 64) R[rd] = (R[rn] & 0xFFFF0000) | ((u32)((s32)R[rm] >> (sh ? sh : 31)) & 0xFFFF); else R[rd] = (R[rn] & 0xFFFF) | ((R[rm] << sh) & 0xFFFF0000); break; }
                if ((w & 0x0FF00FF0) == 0x06800FB0) { u32 v = 0; for (int i = 0; i < 4; i++) v |= (ge_ >> i & 1 ? R[rn] : R[rm]) & 0xFFu << 8 * i; R[rd] = v; break; }
                if ((w & 0x0FF00FF0) == 0x06500F90 || (w & 0x0FF00FF0) == 0x06500FF0) { u32 v = 0; ge_ = 0; for (int i = 0; i < 4; i++) { u32 a = R[rn] >> 8 * i & 255, b = R[rm] >> 8 * i & 255, t = w & 0x40 ? a - b : a + b; v |= (t & 255) << 8 * i; if (w & 0x40 ? a >= b : t > 255) ge_ |= 1u << i; } R[rd] = v; break; }
                if ((w & 0x0F800F10) == 0x06000F10) {                                  /* parallel add/sub, 16 bit, signed/saturating/halving */
                    u32 kind = w >> 20 & 7, o2 = w >> 5 & 7; s32 al, ah, bl, bh, x0, x1;
                    if (o2 > 3 || kind == 0 || kind == 4) die("parallel add", w, pc);
                    int uns = kind >= 5;
                    if (uns) { al = R[rn] & 0xFFFF; ah = R[rn] >> 16; bl = R[rm] & 0xFFFF; bh = R[rm] >> 16; } else { al = (s16)R[rn]; ah = (s16)(R[rn] >> 16); bl = (s16)R[rm]; bh = (s16)(R[rm] >> 16); }
                    if (o2 == 0) { x0 = al + bl; x1 = ah + bh; } else if (o2 == 1) { x0 = al - bh; x1 = ah + bl; } else if (o2 == 2) { x0 = al + bh; x1 = ah - bl; } else { x0 = al - bl; x1 = ah - bh; }
                    if (kind == 2) { x0 = x0 > 32767 ? 32767 : x0 < -32768 ? -32768 : x0; x1 = x1 > 32767 ? 32767 : x1 < -32768 ? -32768 : x1; }
                    else if (kind == 6) { x0 = x0 > 65535 ? 65535 : x0 < 0 ? 0 : x0; x1 = x1 > 65535 ? 65535 : x1 < 0 ? 0 : x1; }
                    else if (kind == 3 || kind == 7) { x0 >>= 1; x1 >>= 1; }
                    else { ge_ = 0; if (uns ? (o2 == 0 ? x0 > 0xFFFF : x0 >= 0) : x0 >= 0) ge_ |= 3; if (uns ? (o2 == 0 ? x1 > 0xFFFF : x1 >= 0) : x1 >= 0) ge_ |= 12; }
                    R[rd] = (u32)(x0 & 0xFFFF) | (u32)x1 << 16; break;
                }
                if ((w & 0x0FF000D0) == 0x07500010) { s64 t = (s64)(s32)R[rm] * (s32)R[rs]; if (rd != 15) t += (s64)((u64)R[rd] << 32); if (w & 32) t += 0x80000000LL; R[rn] = (u32)((u64)t >> 32); break; }
                if ((w & 0x0FF000D0) == 0x075000D0) { s64 t = (s64)((u64)R[rd] << 32) - (s64)(s32)R[rm] * (s32)R[rs]; if (w & 32) t += 0x80000000LL; R[rn] = (u32)((u64)t >> 32); break; }
                if ((w & 0x0FF00090) == 0x07000010) { u32 b = R[rs]; if (w & 32) b = b >> 16 | b << 16; s64 p1 = (s64)(s16)R[rm] * (s16)b, p2 = (s64)((s32)R[rm] >> 16) * ((s32)b >> 16); s64 t = w & 64 ? p1 - p2 : p1 + p2; if (rd != 15) t += (s32)R[rd]; R[rn] = (u32)t; break; }
                if ((w & 0x0FF000F0) == 0x07F000F0) {
                    u32 id = (w & 15) | (w >> 8 & 15) << 4;
                    if (id < (u32)nhk && hk[id].pc == pc) {
                        int k = hk[id].f();
                        if (k == 0) { next = R[14] & ~1u; break; }
                        if (k == 1) { w = hk[id].w; goto again; }
                        R[15] = pc; R[14] = lr0; return k;
                    }
                }
                die("media", w, pc);
            }
            /* fall through */
        case 2: {
            u32 pre = w >> 24 & 1, up = w >> 23 & 1, by = w >> 22 & 1, wbk = w >> 21 & 1, ld = w >> 20 & 1, off;
            if (!(w >> 25 & 1)) off = w & 0xFFF;
            else {
                u32 n = w >> 7 & 31, ty = w >> 5 & 3, v = RG(rm);
                off = ty == 0 ? v << n : ty == 1 ? (n ? v >> n : 0) : ty == 2 ? (u32)((s32)v >> (n ? n : 31)) : n ? v >> n | v << (32 - n) : v >> 1 | Cf << 31;
            }
            u32 b = RG(rn), e = up ? b + off : b - off, a = pre ? e : b;
            if (ld) {
                u32 v = by ? rd8(a) : rd32(a);
                if (!pre || wbk) R[rn] = e;
                if (rd == 15) { next = v & ~1u; } else R[rd] = v;
            } else {
                u32 v = RG(rd);
                if (by) wr8(a, v); else wr32(a, v);
                if (!pre || wbk) R[rn] = e;
            }
            break;
        }
        case 4: {
            u32 pre = w >> 24 & 1, up = w >> 23 & 1, wbk = w >> 21 & 1, ld = w >> 20 & 1, n = 4 * (u32)__builtin_popcount(w & 0xFFFF);
            if (w >> 22 & 1) die("ldm/stm with ^", w, pc);
            u32 b = R[rn], e = up ? b + (pre ? 4 : 0) : b - n + (pre ? 0 : 4), nb = up ? b + n : b - n;
            if (ld) {
                if (wbk) R[rn] = nb;
                for (u32 i = 0; i < 16; i++) if (w >> i & 1) { u32 v = rd32(e); e += 4; if (i == 15) { next = v & ~1u; } else R[i] = v; }
            } else {
                for (u32 i = 0; i < 16; i++) if (w >> i & 1) { wr32(e, i == 15 ? pc + 8 : R[i]); e += 4; }
                if (wbk) R[rn] = nb;
            }
            break;
        }
        case 5: {
            s32 off = (s32)(w << 8) >> 6;
            if (w >> 24 & 1) R[14] = pc + 4;
            next = pc + 8 + (u32)off;
            break;
        }
        default:
            if ((w >> 24 & 15) == 15) { if (g_svc) g_svc(w & 0xFFFFFF); else die("svc", w, pc); break; }
            {
                u32 cp = w >> 8 & 15;
                if (cp == 15) {
                    if ((w & 0x0FFF0FFF) == 0x0E1D0F70) { R[rd] = g_tls_page; break; }  /* mrc p15,0,rd,c13,c0,3 */
                    if (!(w >> 20 & 1)) break;                                          /* mcr: barriers */
                    die("mrc p15", w, pc);
                }
                if (cp != 10 && cp != 11) die("coprocessor", w, pc);
                vfp(w, pc);
            }
        }
    done:
        pc = next;
    }
    R[14] = lr0;
    return 0;
}

static void vfp(u32 w, u32 pc) {
    u32 rn = w >> 16 & 15, rd = w >> 12 & 15, dbl = (w >> 8 & 15) == 11;
    u32 sd = rd << 1 | (w >> 22 & 1), sn = rn << 1 | (w >> 7 & 1), sm = (w & 15) << 1 | (w >> 5 & 1), dd = rd, dn = rn, dm = w & 15;
    if ((w >> 25 & 7) == 6) {
        if ((w & 0x0FE00000) == 0x0C400000) {
            u32 lo = dbl ? 2 * dm : sm;
            if (w >> 20 & 1) { R[rd] = S[lo]; R[rn] = S[lo + 1]; } else { S[lo] = R[rd]; S[lo + 1] = R[rn]; }
            return;
        }
        u32 pre = w >> 24 & 1, up = w >> 23 & 1, wbk = w >> 21 & 1, ld = w >> 20 & 1, imm = (w & 255) * 4, first = dbl ? 2 * dd : sd, b = RG(rn), n, e;
        if (pre && !wbk) { e = up ? b + imm : b - imm; n = dbl ? 2 : 1; }
        else { n = w & 255; if (dbl) n &= ~1u; e = up ? b : b - imm; if (wbk) R[rn] = up ? b + imm : b - imm; }
        for (u32 i = 0; i < n; i++) if (ld) S[first + i] = rd32(e + 4 * i); else wr32(e + 4 * i, S[first + i]);
        return;
    }
    if (w & 16) {
        u32 o = w >> 21 & 7;
        if (o == 0 && !dbl) { if (w >> 20 & 1) R[rd] = S[sn]; else S[sn] = RG(rd); return; }
        if (dbl && (o == 0 || o == 1)) { if (w >> 20 & 1) R[rd] = S[2 * dn + o]; else S[2 * dn + o] = R[rd]; return; }
        if (o == 7 && w >> 20 & 1) {
            if (rn == 0) { R[rd] = 0x410120B4; return; }
            if (rd == 15) { Nf = vN; Zf = vZ; Cf = vC; Vf = vV; return; }
            R[rd] = (fpscr & 0x0FFFFFFF) | vN << 31 | vZ << 30 | vC << 29 | vV << 28; return;
        }
        if (o == 7) { if (rn == 1) set_fpscr(R[rd]); return; }
        die("vmov", w, pc);
    }
    u32 c = (w >> 23 & 1) << 3 | (w >> 21 & 1) << 2 | (w >> 20 & 1) << 1 | (w >> 6 & 1);
    if (dbl) {
        double a = rdd(dn), b = rdd(dm), d = rdd(dd);
        switch (c) {
        case 6: wdd(dd, a + b); return; case 7: wdd(dd, a - b); return; case 4: wdd(dd, a * b); return; case 5: wdd(dd, -(a * b)); return; case 8: wdd(dd, a / b); return;
        case 0: wdd(dd, d + a * b); return; case 1: wdd(dd, d - a * b); return; case 2: wdd(dd, -d + a * b); return; case 3: wdd(dd, -d - a * b); return;
        case 14: case 15:
            switch (sn) {
            case 0: wdd(dd, b); return; case 1: wdd(dd, fabs(b)); return; case 2: wdd(dd, -b); return; case 3: wdd(dd, sqrt(b)); return;
            case 8: case 9: vcmp_(d, b); return; case 10: case 11: vcmp_(d, 0); return;
            case 15: { __m128d x = _mm_set_sd(b); __m128 r = _mm_cvtsd_ss(_mm_setzero_ps(), x); S[sd] = canon(r); return; }
            case 16: wdd(dd, (double)S[sm]); return; case 17: wdd(dd, (double)(s32)S[sm]); return;
            case 24: S[sd] = toint(b, 0, 0); return; case 25: S[sd] = toint(b, 0, 1); return; case 26: S[sd] = toint(b, 1, 0); return; case 27: S[sd] = toint(b, 1, 1); return;
            }
        }
        die("vfp double", w, pc);
    }
    switch (c) {
    case 6: S[sd] = fadd(S[sn], S[sm]); return; case 7: S[sd] = fsub(S[sn], S[sm]); return; case 4: S[sd] = fmul(S[sn], S[sm]); return; case 5: S[sd] = fmul(S[sn], S[sm]) ^ 0x80000000u; return;
    case 8: S[sd] = fdiv(S[sn], S[sm]); return; case 0: S[sd] = fadd(S[sd], fmul(S[sn], S[sm])); return; case 1: S[sd] = fsub(S[sd], fmul(S[sn], S[sm])); return;
    case 2: S[sd] = fsub(fmul(S[sn], S[sm]), S[sd]); return; case 3: S[sd] = fsub(S[sd] ^ 0x80000000u, fmul(S[sn], S[sm])); return;
    case 14: case 15:
        switch (sn) {
        case 0: S[sd] = S[sm]; return; case 1: S[sd] = S[sm] & 0x7FFFFFFF; return; case 2: S[sd] = S[sm] ^ 0x80000000u; return; case 3: S[sd] = fsqr(S[sm]); return;
        case 8: case 9: vcmp_(daz(S[sd]), daz(S[sm])); return; case 10: case 11: vcmp_(daz(S[sd]), 0); return;
        case 15: wdd(dd, daz(S[sm])); return;
        case 16: { __m128 r = _mm_cvtsd_ss(_mm_setzero_ps(), _mm_set_sd((double)S[sm])); S[sd] = canon(r); return; }
        case 17: S[sd] = canon(_mm_cvtsi32_ss(_mm_setzero_ps(), (int)S[sm])); return;
        case 24: S[sd] = toint(daz(S[sm]), 0, 0); return; case 25: S[sd] = toint(daz(S[sm]), 0, 1); return; case 26: S[sd] = toint(daz(S[sm]), 1, 0); return; case 27: S[sd] = toint(daz(S[sm]), 1, 1); return;
        }
    }
    die("vfp", w, pc);
}
