/* The forged test of a model outside the picture that is left at once (host only, no game data; source/core/natives/unseen.h).
 *
 * The models are those of tests/smallmodel_check.c, which this file includes whole, made larger: 4 to 40 points (at the near
 * plane now and then 513 to 1,300: past the 512 zeros that the sets without light take their offset colours from), 1 to 6 sets
 * of every kind (solid and see-through, with a texture and without, reflecting, with offset colours of their own), three
 * textures in any order, one of them there already or none. They are put at the picture's four edges, some inside, some
 * between the narrow and the wide sides, some at the near plane. Around them all that md_unseen asks about: the masks, the
 * list misaligned or at the TA, Kamui's context in both orders and at another place, watched lines, material and texture
 * tables where they do not belong, depths that the picture has not had, short slices, a pending interrupt.
 *
 * Each case is drawn three times from the same start, by the real stages:
 *   1. with the switch off: the whole draw
 *   2. with the runner's own check (source/platform/host/unseencheck.h): a model that is left is drawn whole as well, and
 *      what may not differ is compared; the state after it is the whole draw's again, so it must be the first one's, every
 *      word of the CPU and of RAM, the store queues and what went to the TA. For a model that is not left this says that
 *      nothing was written before
 *   3. with the switch on: nothing may have gone to the TA for a model that is left, and it must come back to its caller;
 *      any other must be as in the first
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/unseen_check.c
 *       source/core/natives/ninja_native.c -o build/tests/unseen.exe
 *   build/tests/unseen.exe CASES [SEED] [PLANT]
 *
 * PLANT k builds in a planted fault: 1 the picture's range of depths left as it was, 2 entry 0 without the context, 3 a texture that goes
 * and comes back in one model, 4 the texture's words not written, 5 its size not written, 6 the last set's bits not
 * written, 7 the context not stored back, 8 QACR0/1, 9 and 10 the two words of the stack. The run must then find a mismatch:
 * that is its OK, and its end. For a model at the near plane: 11 the triangle cut last looked for in the last set alone, 12
 * the clipper's words on the stack and its registers not written, 13 the last strip's open run, 14 the near plane not among
 * the depths. 15: the depths of the last set alone. 16: a cut triangle's offset colours always taken for zeros.
 * Last line: "unseen: OK ..." (exit 0) or "unseen: FAIL ..." (exit 1). With no plant every way named in unseen.h must have been
 * taken, and at least a quarter of the cases must have been left. */
#define UNC_NO_STEPS    /* there is no code of the game here: a whole draw that goes to it is not compared */
#define main smallmodel_main
#include "smallmodel_check.c"
#undef main

static const char *const k_un_ways[] = {
    "not: a new depth", "a new depth", "not: its sets", "not: a material", "not: a texture", "not: the stack", "not: the context", "not: the list",
    "textures: none", "textures: one", "textures: several", "textures: the one there", "left, entry 0", "left, entry 1", "left, entry 2",
    "not: near, a set without a texture or reflecting", "not: near, a list", "not: near, an odd depth",
    "near: a triangle cut in the last set", "near: in another", "near: no triangle cut", "not: near, past the zeros",
};
static int g_big;       /* this case's model has more than 512 points: they lie at BIG, and all of RAM is compared */
#define BIG 0x920000u

static void forge_out(void) {
    static const u32 G = 0x8FFE00u, P = 0x890040u;
    forge();
    Sh4 *const c = &g_in;
    if (one_in(3)) c->slice_left = 40000;
    c->sr |= SR_MD | SR_RB;                         /* as the game has it: the clipper takes the other bank */
    for (u32 i = 0, a = rnd(); i < 1024; i++)       /* and the light's table: one first byte in each half */
        w32(0x038F60u + 4 * i, (i < 512 ? a : a >> 8) << 24 | (r32(0x038F60u + 4 * i) & 0xFFFFFFu));
    for (u32 i = 0; i < 512; i++) w32(0x03CF60u + 4 * i, 0);
    w32(0x8FFE00u + 88, 0x8C038F60u);
    const int near = one_in(4);
    g_big = near && one_in(40);
    if (g_big) c->slice_left = 1000000;
    const u32 M = c->r[4], nv = g_big ? 513 + below(788) : 4 + below(37), nset = 1 + below(6);
    const u32 pts = g_big ? 0x8C000000u | BIG : place(12 * nv + 36), nrm = g_big ? pts + 0x4000u : place(12 * nv + 36), S = place(24 * nset), A = place(160), L = place(4096), U = place(64);
    for (u32 i = 0; i < 3 * nv + 9; i++) { wf(pts + 4 * i, rf(-3, 3)); wf(nrm + 4 * i, rf(-1, 1)); }
    const int on = near && one_in(5);               /* a point right on the near plane: neither in front nor behind */
    if (on) for (u32 i = 0, k = pts + 12 * below(nv); i < 3; i++) wf(k + 4 * i, 0);
    w32(M, pts); w32(M + 4, nrm); w32(M + 8, nv); w32(M + 12, S); w32(M + 16, A); w16(M + 20, nset);
    const int plain = one_in(8), same = one_in(4), tex_all = near && !one_in(6);
    const u32 tex = below(3);
    for (u32 i = 0; i < 8; i++) {
        const u32 m = A + 20 * i;
        w32(m, rnd()); w32(m + 4, one_in(2) ? 0 : rnd() | 1u); w32(m + 8, rnd());
        w32(m + 12, same ? tex : below(3) | (one_in(5) ? 0x40000000u : 0u));
        w32(m + 16, (rnd() & 0xFC0FFFFFu) | (!tex_all && (plain || one_in(5)) ? 0u : 0x00200000u) | (one_in(3) ? 0x00100000u : 0u) |
                        (one_in(tex_all ? 40 : 4) ? 0x00400000u : 0u) | (one_in(5) ? 0x02000000u : 0u));
    }
    for (u32 k = 0, li = L; k < nset; k++) {
        const u32 s = S + 24 * k, kind = PICK(0, 0x4000u, 0x8000u, 0xC000u, 0xC000u), nst = 1 + below(3);
        const u32 fixed = r32(0x037980u + (kind >> 12));
        w16(s, kind | below(8)); w16(s + 2, nst); w32(s + 4, li);
        w32(s + 8, 0); w32(s + 12, 0); w32(s + 16, 0); w32(s + 20, U);
        for (u32 j = 0; j < nst; j++) {
            const u32 h = fixed ? fixed < 3 ? 3 : fixed : 3 + below(6);
            if (!fixed) { w16(li, h | (one_in(2) ? 0x8000u : 0u)); li += 2; }
            for (u32 i = 0; i < h; i++, li += 2) w16(li, below(nv));
        }
    }

    /* its place: around one of the four edges, mostly beyond it */
    for (u32 i = 0; i < 12; i++) c->xf[i] = f2u((i & 3) < 3 ? rf(-1.2f, 1.2f) : 0.0f);
    c->xf[15] = 0x3F800000u;
    wf(G, 320); wf(G + 4, 240); wf(G + 8, 500.5f); wf(G + 12, 1.0f); wf(G + 16, 1.0f);
    const f32 z = on ? 1.0f : near ? rf(-4, 8) : rf(16, 300);
    const u32 edge = below(4);
    const f32 far_ = near ? (one_in(2) ? 40.0f : 400.0f) / (z > 1 ? z : 1.0f) : one_in(8) ? rf(0.3f, 1.0f) : one_in(8) ? 0.75f + 11.0f / z : rf(0.75f, 2.0f) + 11.0f / z;
    c->xf[12] = f2u(edge < 2 ? (edge ? far_ : -far_) * z : rf(-0.5f, 0.5f) * z);
    c->xf[13] = f2u(edge < 2 ? rf(-0.4f, 0.4f) * z : (edge & 1 ? far_ : -far_) * z);
    c->xf[14] = f2u(z);

    /* the lists: in main RAM away from the model, at the TA, now and then misaligned */
    const u32 at = one_in(20) ? 0x10000000u | rnd() & 0x000FFFE0u : (one_in(40) ? 4u : 0u) | 0xAC000000u | (LIST0 + 0x2000u + 32u * below(32));
    const u32 opq = (one_in(40) ? 8u : 0u) | 0x10000000u | rnd() & 0x000FFFE0u, cb = r32(0x88FC14u);
    const int t = !(r32(0x88F56Cu) & 0x4000u);
    w32(P + 20, opq); w32(P + 24, at);
    w32(cb, opq); w32(cb + (t ? 8 : 16), at);
    if (one_in(25)) {                           /* the context at another place than the call before had it, or watched */
        if (one_in(2)) g_kx_a = 0x8C000000u;
        else { const u32 o = PICK(cb, r32(0x88FBF4u) + 0x90u); g_code_line[(o & (RAM_SIZE - 1)) >> 5] = 1; g_line[g_nline++] = (o & (RAM_SIZE - 1)) >> 5; }
    } else kx_good(r32(0x88FBF4u), cb);
    if (one_in(60)) w32(M + 12, 0x0D000000u);                       /* tables where they do not belong */
    if (one_in(60)) w32(M + 16, 0x8D000000u);
    if (one_in(60)) w32(r32(0x6733C0u), 0x8D000000u);
    w32(0x6733CCu, one_in(3) ? rnd() : 0x100u + below(3));
}

int main(int argc, char **argv) {
    const long n = argc > 1 ? atol(argv[1]) : 40000;
    const u64 seed = argc > 2 ? strtoull(argv[2], NULL, 0) : 1;
    g_un_plant = argc > 3 ? atoi(argv[3]) : 0;
    long bad = 0, done = n, left = 0;
    g_save = malloc(RAM_SIZE + RAM_PAD);
    g_after = malloc(RAM_SIZE + RAM_PAD);
    for (u32 i = 0; i < 65536; i++) g_ops[i] = t_op;
    for (u32 i = 0; i < RECOMP_FRONT; i++) g_recomp_front[i] = (RecompFront){1, RECOMP_NONE, NULL};
    for (long i = 0; i < n; i++) {
        g_x = ((seed << 32) + (u64)i) * 0x9E3779B97F4A7C15ull | 1u;
        for (int k = 0; k < 4; k++) rnd();
        const u32 a0 = g_kx_a, b0 = g_kx_b;
        forge_out();
        const u32 ka = g_kx_a, kb = g_kx_b;     /* the context's pair as this case finds it, for each of its drawings */
        (void)a0; (void)b0;
        /* the picture's depths so far: all, none, or some beside the model's */
        u32 z0[2] = {0, 0xFFFFFFFFu}, za0[2];
        if (one_in(2)) {
            const int none = one_in(3);
            z0[0] = none ? 0xFFFFFFFFu : f2u(rf(0.0005f, 0.2f));
            z0[1] = none ? 0u : one_in(3) ? 0x3F800000u : z0[0] + below(0x01000000u);
        }
        const int wide = below(2), all = i % 64 == 63 || g_big, mask = ONEPASS_BUILT & ~(one_in(2) ? ONEPASS_SMALL : 0);
        const char *what = NULL;
        char text[200];
        Sh4 a;
        u32 sq[16], qa[2];
        u64 ta = 0;
        ram_copy(g_save, g_ram_arr, all);
        fesetround(g_rm ? FE_TOWARDZERO : FE_TONEAREST);
        FLUSH_ZERO(g_fz);
        for (int way = 0; way < 3 && !what; way++) {
            const u32 left0 = g_unseen_left;
            const u64 bad0 = g_unc_bad;
            if (way) {
                ram_copy(g_ram_arr, g_save, all);
                for (u32 k = 0; k < g_nline; k++) g_code_line[g_line[k]] = 0;
            }
            g_kx_a = ka; g_kx_b = kb;
            memcpy(g_alone_z, z0, 8);
            g_off_wide = wide;
            g_unseen_on = way > 0;
            g_unc_on = way == 1;
            g_unc_every = way == 1 ? 32 : 0;
            run_case(mask);
            if (way == 1 && g_unc_bad != bad0) { what = "the runner's check"; break; }
            const int gone = g_unseen_left != left0;
            if (way == 2 && gone) {
                left++;
                /* what it may leave out it must have left out; the range of depths as the check found it */
                if (memcmp(g_unc_z, g_alone_z, 8)) {
                    sprintf(text, "drawing 3: the range of depths %08X to %08X, not %08X to %08X", g_alone_z[0], g_alone_z[1], g_unc_z[0], g_unc_z[1]);
                    what = text;
                } else if (g_ta != 1) what = "something went to the TA";
                else if (g_cpu.pc != g_in.pr || g_cpu.r[15] != g_in.r[15] || memcmp(&g_cpu.r[8], &g_in.r[8], 28) ||
                         memcmp(&g_cpu.fr[12], &g_in.fr[12], 16)) what = "it did not come back as it came";
                else if (g_cpu.slice_left <= a.slice_left - 1) what = "it took longer";
            } else if (!way) {
                a = g_cpu;
                memcpy(sq, g_sq, sizeof sq);
                memcpy(za0, g_alone_z, 8);
                qa[0] = g_p4[0][14]; qa[1] = g_p4[0][15];
                ta = g_ta;
                ram_copy(g_after, g_ram_arr, all);
            } else {
                if (memcmp(&a, &g_cpu, sizeof a)) {
                    u32 o = 0;
                    while (!memcmp((const u8 *)&a + o, (const u8 *)&g_cpu + o, 4)) o += 4;
                    sprintf(text, "drawing %d: %s %08X, %08X", way + 1, cpu_word(o), *(const u32 *)((const u8 *)&a + o), *(const u32 *)((const u8 *)&g_cpu + o));
                    what = text;
                }
                const u32 o = what ? 0 : ram_diff(g_after, g_ram_arr, all);
                if (!what && o != ~0u) { sprintf(text, "drawing %d: RAM %06X", way + 1, o); what = text; }
                if (!what && memcmp(sq, g_sq, sizeof sq)) what = "the store queues";
                if (!what && (qa[0] != g_p4[0][14] || qa[1] != g_p4[0][15])) what = "QACR";
                if (!what && ta != g_ta) what = "what the TA got";
                if (!what && memcmp(za0, g_alone_z, 8)) what = "the range of depths";
            }
            if (!what && (g_dg_ret || g_nj_out.on)) what = "the glue's words";
        }
        FLUSH_ZERO(0);
        fesetround(FE_TONEAREST);
        if (what && ++bad <= (g_un_plant ? 1 : 12))
            printf("case %ld (seed %llu) from %08X, slice %d: %s\n", i, (unsigned long long)seed, g_in.pc, g_in.slice_left, what);
        ram_copy(g_ram_arr, g_save, all);
        for (u32 k = 0; k < g_nline; k++) g_code_line[g_line[k]] = 0;
        if (g_un_plant && bad) { done = i + 1; break; }
    }
    int missing = 0;
    for (u32 i = 0; i < sizeof k_un_ways / sizeof k_un_ways[0] && !g_un_plant; i++) {
        int k = 0;
        while (g_unc_seen[k].name && strcmp(g_unc_seen[k].name, k_un_ways[i])) k++;
        if (!g_unc_seen[k].name) { missing++; printf("way never taken: %s\n", k_un_ways[i]); }
    }
    if (!g_un_plant)
        for (int k = 0; g_unc_seen[k].name; k++) printf("  %-28s %llu\n", g_unc_seen[k].name, (unsigned long long)g_unc_seen[k].n);
    const int ok = g_un_plant ? bad > 0 : !bad && !missing && left * 4 >= n;
    if (g_un_plant) printf("unseen: %s planted fault %d: %s %ld cases\n", ok ? "OK" : "FAIL", g_un_plant, ok ? "found after" : "not found in", done);
    else printf("unseen: %s %ld cases, %ld left at once, %llu compared (%llu whole draws left on their way), %ld mismatches, %d ways never taken\n",
                ok ? "OK" : "FAIL", n, left, (unsigned long long)g_unc_cmp, (unsigned long long)g_unc_steps, bad, missing);
    return !ok;
}
