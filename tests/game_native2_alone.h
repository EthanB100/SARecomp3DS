#pragma once
/* What game_native2.c and drawglue.c take from elsewhere, for the host tests that include both whole (onepass_draw_check.c,
 * onepass_arc_check.c): RAM, the CPU, the tables and the switches, all empty. Each test makes the memory outside the plain
 * paths, the draw's stages and the interpreter's instructions itself. */
#include "core/natives/tailsonce.h"
_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 g_code_line[RAM_SIZE >> 5];
u32 g_sq[16], g_p4[256][64];
Sh4 g_cpu;
OpFn g_ops[65536];
RecompFront g_recomp_front[RECOMP_FRONT];
int g_native_enabled = 1, g_onepass, g_walkcf_on, g_wcf_oracle, g_wcf_plant, g_dn_on, g_dn_site, g_dn_cw_opened;
WcfCount g_wcf_n[WCF_NW][2];
u64 g_wcf_cells[WCF_NCELL], g_wcf_fam[WCF_NW], g_dn[DN_NB][DN_N];
unsigned g_dn_b;
u32 g_dn_hist[4][DN_NB][DN_HMAX + 1], g_dn_hmax[4][DN_NB];
DnWalk g_dn_walk[4];
int g_offscreen, g_off_wide, g_ta_640;
int g_unseen_on;
u32 g_unseen_left;
NjOut g_nj_out;
/* the picture's range of depths (ta.c), at first with everything in it */
static u32 g_alone_z[2] = {0, 0xFFFFFFFFu};
int ta_z_has(u32 lo, u32 hi) { return lo >= g_alone_z[0] && hi <= g_alone_z[1]; }
void ta_z_add(u32 z) {
    if (z - 0x00800000u > 0x7149F2CAu - 0x00800000u) return;
    if (z < g_alone_z[0]) g_alone_z[0] = z;
    if (z > g_alone_z[1]) g_alone_z[1] = z;
}
void ta_z_range(u32 r[2], int put) { memcpy(put ? g_alone_z : r, put ? r : g_alone_z, 8); }
TailsOnce g_to; /* no drawing of Tails runs: his models have a test of their own (tailsonce_check.c) */
void to_mark(const Sh4 *c, int store) { (void)c; (void)store; }
int to_model(const Sh4 *c) { (void)c; return 0; }
void to_drew(const Sh4 *c) { (void)c; }
void wcf_env(void) {}
void wcf_decline(int w, int e, int why, const Sh4 *c, const Sh4 *entry) {}
void wcf_ref(Sh4 *ref, const Sh4 *c, s32 cost) {}
void wcf_cmp(int w, int cell, const Sh4 *c, Sh4 *ref, s32 cost, u32 pc, s32 left) {}
int recomp_code_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok) { return 1; }
const RecompFront *recomp_lookup_fit(u32 pc, s32 budget) { return NULL; }
