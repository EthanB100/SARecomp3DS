#pragma once
/* What game_native2.c and drawglue.c take from elsewhere, for the host tests that include both whole (onepass_draw_check.c,
 * onepass_arc_check.c): RAM, the CPU, the tables and the switches, all empty. Each test makes the memory outside the plain
 * paths, the draw's stages and the interpreter's instructions itself. */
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
NjOut g_nj_out;
void wcf_env(void) {}
void wcf_decline(int w, int e, int why, const Sh4 *c, const Sh4 *entry) {}
void wcf_ref(Sh4 *ref, const Sh4 *c, s32 cost) {}
void wcf_cmp(int w, int cell, const Sh4 *c, Sh4 *ref, s32 cost, u32 pc, s32 left) {}
int recomp_code_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok) { return 1; }
const RecompFront *recomp_lookup_fit(u32 pc, s32 budget) { return NULL; }
