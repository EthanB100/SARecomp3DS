/* Check of the mixer's shortcuts for channels nobody can hear (source/core/sound/aica.c, aica_set_quiet; docs/design/
 * sound.md "Channels nobody can hear"). No game data: sound RAM is random bytes, the channels are forged.
 *
 * Each case forges up to 64 channel states (every format, looped and one-shot, LEA 0, positions at and around the loop
 * start and end, fractions, pitches from OCT -8 to +7, every phase of the listener's envelope with levels around the
 * silent level and the last gain step, the old release, TL and DISDL around the exact gain boundary of the quiet test,
 * the stream mute's ramp with the real-time clock on, the mixer off, the state log's hash on), then runs a few hundred
 * samples of mix_sample twice from the same state: in mode 0 (every channel takes the full step: the reference) and in
 * the mode under test. Between samples both runs get the same register writes (TL, DISDL, DIPAN, pitch, the rates,
 * the addresses, the format, key-ons and key-offs through KYONEX) and the same SH-4 stores to sound RAM. Required:
 * every output sample equal, and afterwards every channel's state (active, position, fraction, predictor, loop save,
 * last, release, lp, the interpolation's cached next sample where both have one), the listener's envelopes, the whole
 * register file, sound RAM, the stream mute's tables and aica_state_hash equal, and every value the slot monitor gave.
 *
 * Mode 4 (the real-time clock's runs) mixes in pieces of 1 to 64 samples, with the writes, stores and monitor reads in
 * the middle of them; its counts (channels heard, unheard, lazy) must be mode 3's. Two exceptions: the gain of the stream
 * mute's ramp on a channel whose envelope is silent (a lazy run that marks its own ring as a stream goes on to its end
 * without the ramp; nothing of the channel is heard before a key-on, and that sets the gain anew); and sound RAM the ARM7
 * itself changes under a voice it takes again, which has a part of its own (take_part). A last part plays 50 copies of one
 * sound through aica_rt_produce with the sound driver's own rate of monitor reads, as aica_reset sets the mixer up: the
 * channels must go in long stretches. That is what keeps the console's sound thread in time (Twinkle Park's karts).
 *
 * usage: aica_quiet_check [cases [seed [plant]]]   plant n > 0 plants fault n into aica.c (AICA_PLANT): the check must
 * then FAIL (exit 1 when the fault is found, which run.sh turns into a pass). Exit code: 0 all equal, 1 a mismatch. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int g_plant;
#define AICA_PLANT(n) (g_plant == (n))
#include "../source/core/sound/aica.c"

/* ---- what aica.c needs from the rest of the machine ---- */
u8 *g_aram;
Arm7 g_arm;
int g_arm_wake, g_arm7_recheck;
u32 g_arm7_code_end;
volatile u32 g_emu_where, g_emu_wakes;
u64 (*g_prof_clock)(void);
u64 g_prof_exact;
int g_state_extra;
void arm7_reset(Arm7 *a) { (void)a; }
static void (*s_driver)(void);
void arm7_run(Arm7 *a, int count) { (void)a; (void)count; if (s_driver) s_driver(); }
void arm7_set_fiq(Arm7 *a, int level) { (void)a; (void)level; }
void arm7_static_reset(void) {}
void holly_raise_ext(u32 bits) { (void)bits; }
void holly_clear_ext(u32 bits) { (void)bits; }

static unsigned long long g_rng;
static u32 rnd(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return (u32)(g_rng >> 16);
}
static u32 rn(u32 n) { return n ? rnd() % n : 0; }

/* everything the mixer can change */
typedef struct Snap {
    u8 regs[0x8000];
    Chan ch[64];
    Env env[64];
    u64 active;
    AicaStats stats;
    u32 mix_hash, ring_w, ring_r;
    u8 rg[ARAM_SIZE >> 5];
    RgRing rg_ring[RG_RINGS];
    u32 rg_next, rg_cur[64], rg_fed[64], rg_fed0[64];
    u8 rg_lap[64], rg_mute[64], rg_gain[64];
    int aica_rt, mix, extra;
    Lazy lz[64];
    u64 lz_on;
} Snap;
static Snap s_start, s_ref;
static AicaStats s_st3;
static int s_own = -1; /* the one channel of this case that is a stream's, or -1 */
static u8 *s_aram_start, *s_aram_ref;

static void snap_take(Snap *s) {
    memcpy(s->regs, g_regs, sizeof g_regs);
    memcpy(s->ch, g_ch, sizeof g_ch);
    memcpy(s->env, g_env, sizeof g_env);
    s->active = g_active; s->stats = g_stats; s->mix_hash = g_mix_hash; s->ring_w = g_ring_w; s->ring_r = g_ring_r;
    memcpy(s->rg, g_rg, sizeof g_rg); memcpy(s->rg_cur, g_rg_cur, sizeof g_rg_cur);
    memcpy(s->rg_ring, g_rg_ring, sizeof g_rg_ring); s->rg_next = g_rg_next; memcpy(s->rg_lap, g_rg_lap, sizeof g_rg_lap);
    memcpy(s->rg_fed, g_rg_fed, sizeof g_rg_fed); memcpy(s->rg_fed0, g_rg_fed0, sizeof g_rg_fed0);
    memcpy(s->rg_mute, g_rg_mute, sizeof g_rg_mute); memcpy(s->rg_gain, g_rg_gain, sizeof g_rg_gain);
    s->aica_rt = g_aica_rt; s->mix = g_aica_mix; s->extra = g_state_extra;
    memcpy(s->lz, g_lz, sizeof g_lz); s->lz_on = g_lz_on;
}
static void snap_put(const Snap *s) {
    memcpy(g_regs, s->regs, sizeof g_regs);
    memcpy(g_ch, s->ch, sizeof g_ch);
    memcpy(g_env, s->env, sizeof g_env);
    g_active = s->active; g_stats = s->stats; g_mix_hash = s->mix_hash; g_ring_w = s->ring_w; g_ring_r = s->ring_r;
    memcpy(g_rg, s->rg, sizeof g_rg); memcpy(g_rg_cur, s->rg_cur, sizeof g_rg_cur);
    memcpy(g_rg_ring, s->rg_ring, sizeof g_rg_ring); g_rg_next = s->rg_next; memcpy(g_rg_lap, s->rg_lap, sizeof g_rg_lap);
    memcpy(g_rg_fed, s->rg_fed, sizeof g_rg_fed); memcpy(g_rg_fed0, s->rg_fed0, sizeof g_rg_fed0);
    memcpy(g_rg_mute, s->rg_mute, sizeof g_rg_mute); memcpy(g_rg_gain, s->rg_gain, sizeof g_rg_gain);
    g_aica_rt = s->aica_rt; g_aica_mix = s->mix; g_state_extra = s->extra;
    memcpy(g_lz, s->lz, sizeof g_lz); g_lz_on = s->lz_on;
}

/* coverage of the run under test */
static unsigned long long n_quiet, n_full, n_samples, n_writes, n_stores, n_keyons, n_ends, n_wraps;
static unsigned long long n_fmt[4], n_phase[4], n_bound, n_rt, n_mixoff, n_rel, n_lazy, n_paid, n_hashes;

static u32 pick_tl(u32 disdl) {
    /* around the boundary: (tl + (15 - disdl) * 8) * 4 + lvl >= 961 */
    s32 b = 241 - (s32)(15 - disdl) * 8;
    switch (rn(4)) {
    case 0: return rn(256);
    case 1: return rn(64);
    default: { s32 t = b + (s32)rn(9) - 4; return t < 0 ? 0 : t > 255 ? 255 : (u32)t; }
    }
}
static u32 pick_lvl(void) {
    switch (rn(6)) {
    case 0: return 0;
    case 1: return ENV_SILENT - 2 + rn(3);
    case 2: return ENV_SILENT;
    case 3: return rn(ENV_SILENT);
    case 4: return 0x280;
    default: return rn(16);
    }
}

static void forge_channel(int c) {
    u32 fmt = rn(4), loop = rn(3) != 0;
    u32 sa = rnd() & 0x7FFFFF;
    u32 lea = rn(8) == 0 ? 0 : 4 + rn(rn(2) ? 300 : 5000), lsa = lea ? rn(lea) : rn(40);
    if (rn(10) == 0) lsa = lea + rn(5); /* LSA at or past LEA */
    u32 pos;
    switch (rn(7)) {
    case 0: pos = 0; break;
    case 1: pos = lsa ? lsa - 1 : 0; break;
    case 2: pos = lsa; break;
    case 3: pos = lea ? lea - 1 : 0; break;
    case 4: pos = lea > 2 ? lea - 2 : 0; break;
    case 5: pos = lea + rn(3); break;
    default: pos = lea ? rn(lea) : rn(100);
    }
    s32 oct = rn(3) ? (s32)rn(6) - 3 : (s32)rn(16) - 8;
    u32 pitch = ((u32)(oct & 15) << 11) | (rn(4) ? rn(1024) : 0);
    u32 disdl = rn(5) ? 1 + rn(15) : 0, dipan = rn(32);
    u32 tl = pick_tl(disdl ? disdl : 15);
    u32 r0 = 0x4000u | (loop << 9) | (fmt << 7) | (sa >> 16);
    u32 base = (u32)c * 0x80;
    set16(base + 0x00, r0);
    set16(base + 0x04, sa & 0xFFFF);
    set16(base + 0x08, lsa & 0xFFFF);
    set16(base + 0x0C, lea & 0xFFFF);
    set16(base + 0x10, rnd() & 0xFFFF);              /* D2R, D1R, AR */
    set16(base + 0x14, (rn(2) ? 0 : (rnd() & 0x3C00)) | (rnd() & 0x3FF)); /* KRS (mostly 0), DL, RR */
    set16(base + 0x18, pitch);
    set16(base + 0x24, (disdl << 8) | dipan);
    set16(base + 0x28, tl << 8 | (rnd() & 0xFF));
    Chan *ch = &g_ch[c];
    memset(ch, 0, sizeof *ch);
    ch->active = 1;
    ch->pos = pos;
    ch->frac = rn(3) ? rnd() & 0xFFFF : 0;
    ch->adpcm_s = (s32)(rnd() & 0xFFFF) - 32768;
    ch->adpcm_step = 127 + (s32)rn(24576 - 127 + 1);
    ch->loop_s = (s32)(rnd() & 0xFFFF) - 32768;
    ch->loop_step = 127 + (s32)rn(24576 - 127 + 1);
    ch->loop_saved = rn(2);
    ch->last = (s32)(rnd() & 0xFFFF) - 32768;
    ch->sgc = rn(4) ? (int)rn(3) : 3;
    ch->eg = ch->sgc == 3 ? rn(EG_MAX) : 0;
    ch->lp = rn(2);
    g_active |= 1ull << c;
    Env *v = &g_env[c];
    memset(v, 0, sizeof *v);
    v->lvl = (u16)pick_lvl();
    v->acc = rnd() & 0x7FFF;
    u32 ph = ch->sgc == 3 ? ENV_OFF : 1 + rn(3);
    if (ph == ENV_OFF) { v->phase = ENV_OFF; v->speed = 0; }
    else {
        if (ph == ENV_ATTACK && !v->lvl) v->lvl = (u16)(1 + rn(0x280));
        env_enter(c, ph);
    }
#if AICA_RT
    g_rg_mute[c] = (u8)(rn(3) == 0);
    g_rg_gain[c] = (u8)(rn(2) ? 64 : rn(65));
    g_rg_cur[c] = rn(2) ? 0 : rn(ARAM_SIZE >> 5) + 1;
    g_rg_fed[c] = rn(2) ? 0 : rn(1200);
    g_rg_fed0[c] = rn(2) ? g_rg_fed[c] : rn(1200);
    g_rg_lap[c] = (u8)rn(2);
#endif
}

static void forge(void) {
    memset(g_regs, 0, sizeof g_regs);
    memset(g_ch, 0, sizeof g_ch);
    memset(g_env, 0, sizeof g_env);
    memset(g_lz, 0, sizeof g_lz); /* (the last case's lazy records belong to channels that are gone) */
    g_lz_on = 0;
    g_active = 0;
    for (int c = 0; c < 64; c++) { g_ch[c].eg = EG_MAX; g_ch[c].sgc = 3; }
    u32 n = rn(4) ? 1 + rn(24) : 1 + rn(64);
    for (u32 i = 0; i < n; i++) forge_channel((int)rn(64));
    memset(&g_stats, 0, sizeof g_stats);
    g_ring_r = g_ring_w = 0;
    g_mix_hash = 2166136261u;
#if AICA_RT
    g_aica_rt = rn(2);
    /* A stream's ring is one channel's, as the game's three rings are: which of two channels in one block is muted, and
     * which has met its new data (not compared in the cases without such a channel), follows the order they enter it, by
     * sample in modes 0-3, by slot within a piece in mode 4. */
    int own = rn(2) ? -1 : (int)rn(64); /* (the one channel of this case that is a stream's) */
    for (int i = 0; own >= 0 && i < 64 && !(g_active >> own & 1); i++) own = (own + 1) & 63;
    u32 lo = 1, hi = 0;
    if (own >= 0) {
        const u32 r0 = ch_reg(own, 0x00), sa = ((r0 & 0x7F) << 16) | ch_reg(own, 0x04), lea = ch_reg(own, 0x0C);
        lo = (sa & (ARAM_SIZE - 1)) >> 5;
        hi = lo + ((((r0 >> 7) & 3) == 0 ? lea * 2 : ((r0 >> 7) & 3) == 1 ? lea : lea / 2) >> 5) + 1;
        g_aica_rt = 1;
        /* the others keep out of it */
        for (int c = 0; c < 64; c++) if (c != own) { g_ch[c].active = 0; g_active &= ~(1ull << c); set16((u32)c * 0x80, 0); }
    }
    /* rings 1 to 7 are other sounds', 8 is that channel's: its blocks are marked with it, but for a few */
    memset(g_rg_ring, 0, sizeof g_rg_ring);
    g_rg_next = rn(RG_RINGS);
    for (u32 r = 1; r < 8; r++) g_rg_ring[r] = (RgRing){(u64)rnd() << 20 | 1u << 19, 1 + rn(600), rn(1000)};
    if (own >= 0) g_rg_ring[8] = (RgRing){rg_key(own), 1 + rn(8), rn(300)};
    else { memset(g_rg_fed, 0, sizeof g_rg_fed); memset(g_rg_fed0, 0, sizeof g_rg_fed0); } /* (no new ring here) */
    for (u32 i = 0; i < (ARAM_SIZE >> 5); i++) g_rg[i] = (u8)((i >= lo && i <= hi && rn(8) ? 8 : rn(8)) << 2 | rn(4));
    s_own = own;
#endif
    g_aica_mix = rn(6) != 0;
    g_state_extra = rn(4) == 0;
}

static u32 s_mon;                  /* every value the slot monitor (or a slot's 0x00) gave in this run */
static unsigned long long n_mon;
static u32 slot_r0(int c) { return rd_sized((u32)c * 0x80, 2); } /* as the sound driver reads it */
static u32 slot_pos(int c) { run_sync(c); return g_ch[c].pos; }

/* one register write, monitor read or store between samples (the same in both runs: the rng is reseeded) */
static void poke(int count) {
    if (rn(40) == 0) wr_sized(0x2800, rn(2) ? 0x800D : 0x000F, 2); /* Mono or Stereo, as the sound driver writes them */
    u32 k = rn(48);
    if (k >= 20) return;
    if (k >= 15) { /* the slot monitor, or a slot's 0x00 (KYONB) */
        const u32 slot = rn(64);
        if (k == 19) s_mon = s_mon * 31u + slot_r0((int)slot);
        else {
            wr_sized(0x280C, slot << 8, 2);
            s_mon = s_mon * 31u + rd_sized(k == 18 ? 0x2814 : 0x2810, 2);
        }
        if (count) n_mon++;
        return;
    }
    int c = (int)rn(64);
    if (s_own >= 0) c = s_own; /* a stream has its ring alone, as in the game: a write that starts another slot beside it
                                * would make a case in which mode 4 differs by design (its channels go one after another) */
    u32 base = (u32)c * 0x80;
    if (count) n_writes++;
    switch (k) {
    case 0: wr_sized(base + 0x28, (pick_tl(15) << 8) | (rnd() & 0xFF), 2); break;
    case 1: wr_sized(base + 0x24, ((rn(16)) << 8) | rn(32), 2); break;
    case 2: wr_sized(base + 0x18, ((u32)((rn(6) - 3) & 15) << 11) | rn(1024), 2); break;
    case 3: wr_sized(base + 0x10, rnd() & 0xFFFF, 2); break;
    case 4: wr_sized(base + 0x14, rnd() & 0x3FF, 2); break;
    case 5: wr_sized(base + 0x08, rn(400), 2); break;
    case 6: wr_sized(base + 0x0C, rn(8) ? rn(600) : 0, 2); break;
    case 7: wr_sized(base + 0x04, rnd() & 0xFFFF, 2); break;
    case 8: { /* the format, loop and SA's top bits; the key bits kept */
        u32 r0 = slot_r0(c);
        wr_sized(base, (r0 & 0x4000u) | (rnd() & 0x3FF), 2);
        break;
    }
    case 9: case 10: { /* KYONB on or off for this slot, then KYONEX (every slot) */
        u32 r0 = slot_r0(c);
        wr_sized(base, k == 9 ? (r0 | 0x4000u) : (r0 & ~0x4000u), 2);
        wr_sized(base, slot_r0(c) | 0x8000u, 2);
        if (count) n_keyons++;
        break;
    }
    case 11: { /* a TL write that makes this slot loud now */
        wr_sized(base + 0x28, rn(32) << 8, 2);
        wr_sized(base + 0x24, (15u << 8) | rn(32), 2);
        break;
    }
    case 14: { /* an AICA DMA (one bulk transfer) over a slot's position */
        u32 sa = ((ch_reg(c, 0x00) & 0x7F) << 16) | ch_reg(c, 0x04);
        u32 off = (sa + (slot_pos(c) >> 1) - rn(256)) & (ARAM_SIZE - 256) & ~3u;
        u8 buf[128];
        for (int i = 0; i < 128; i++) buf[i] = (u8)rnd();
        aram_store_bulk(off, buf, 128);
        if (count) n_stores++;
        break;
    }
    default: { /* an SH-4 store into sound RAM near a playing slot's sample data */
        u32 sa = ((ch_reg(c, 0x00) & 0x7F) << 16) | ch_reg(c, 0x04);
        u32 off = rn(2) ? sa + rn(1200) : sa + (slot_pos(c) >> 1) - rn(48); /* or just behind its position */
        off &= ARAM_SIZE - 4;
        aram_store(off, rnd(), 4);
        if (count) n_stores++;
        break;
    }
    }
}

static s16 s_out_ref[4096 * 2], s_out[4096 * 2];
static u32 s_hash_ref[4096], s_hash[4096];

/* run n samples from the current state in mode m; outputs to out; every hash_every samples (0: never) the state hash
 * into hashes (as the host's state lines: it pays the lazy channels' debts) */
static void run_pieces(u32 n, s16 *out, u32 hash_every, u32 *hashes);
static void run(int m, u32 n, unsigned long long seed, s16 *out, int count, u32 hash_every, u32 *hashes) {
    aica_set_quiet(m);
    g_rng = seed;
    s_mon = 0;
    if (m >= 4) { run_pieces(n, out, hash_every, hashes); return; }
    u64 lz0 = g_stats.lazy_samples, pd0 = g_stats.lazy_decoded;
    for (u32 i = 0; i < n; i++) {
        hashes[i] = hash_every && i % hash_every == hash_every - 1 ? aica_state_hash() : 0;
        if (count && hashes[i]) n_hashes++;
        if (count) {
            for (int c = 0; c < 64; c++) {
                if (!(g_active >> c & 1)) continue;
                const u32 fmt = (ch_reg(c, 0) >> 7) & 3, lea = ch_reg(c, 0x0C);
                n_fmt[fmt]++;
                n_phase[g_env[c].phase]++;
                if (g_ch[c].sgc == 3) n_rel++;
                const u32 sends = ch_reg(c, 0x24), dl = (sends >> 8) & 15, tl = (ch_reg(c, 0x28) >> 8) & 0xFF;
                const u32 a = (tl + (15 - dl) * 8) * 4 + g_env[c].lvl;
                if (dl && (a == 960 || a == 961)) n_bound++;
                if (lea && g_ch[c].pos + 2 >= lea) n_wraps++;
            }
            if (g_aica_rt) n_rt++;
            if (!g_aica_mix) n_mixoff++;
        }
        u64 q0 = g_stats.quiet_samples, cs0 = g_stats.channel_samples, act0 = g_active;
        mix_sample();
        if (count) {
            n_quiet += g_stats.quiet_samples - q0;
            n_full += (g_stats.channel_samples - cs0) - (g_stats.quiet_samples - q0);
            n_samples++;
            n_ends += (u64)__builtin_popcountll(act0 & ~g_active);
        }
        s16 f[2] = {0, 0};
        if (g_aica_mix || g_state_extra) aica_pop_audio(f, 1);
        out[i * 2] = f[0];
        out[i * 2 + 1] = f[1];
        poke(count);
    }
    if (count) { n_lazy += g_stats.lazy_samples - lz0; n_paid += g_stats.lazy_decoded - pd0; }
}

/* the same in pieces of 1 to 64 samples (aica_rt_produce): the pokes fall into them, the state hash between them */
static unsigned long long n_pieces, n_runs, n_runch;
static void run_pieces(u32 n, s16 *out, u32 hash_every, u32 *hashes) {
    u32 lr = (u32)g_rng | 1u, i = 0;
    const u64 r0 = g_stats.runs, c0 = g_stats.channel_samples;
    while (i < n) {
        lr = lr * 1664525u + 1013904223u;
        u32 k = (lr >> 28) < 4 ? 1 + ((lr >> 20) & 7) : (lr >> 28) < 9 ? 64 : 1 + ((lr >> 20) & 63), first = i;
        if (k > n - i) k = n - i;
        for (u32 j = 0; j < k; j++) { hashes[i + j] = 0; if (hash_every && (i + j) % hash_every == hash_every - 1 && j) k = j; }
        if (hash_every && i % hash_every == hash_every - 1) hashes[i] = aica_state_hash();
        if (!run_begin(k)) { printf("mode 4 takes no piece of %u samples\n", k); exit(1); }
        for (u32 j = 0; j < k; j++) {
            if (j) poke(0); /* (after the piece's last sample: below, as mix_sample's loop has it) */
            g_run_n++;
        }
        run_end();
        i += k;
        memset(out + first * 2, 0, k * 4);
        if (g_aica_mix || g_state_extra) aica_pop_audio(out + first * 2, k);
        poke(0);
        n_pieces++;
    }
    n_runs += g_stats.runs - r0;
    n_runch += g_stats.channel_samples - c0;
}

/* A case without a stream can still make one: stores that fall into a short loop lap after lap (about one case in 120). Other
 * channels may play in its blocks, and which of them met the new data first follows their order, which is another in mode 4
 * (forge()): there the streams' marks are not judged, everything that is heard or read is */
static int s_made;
/* the state after a run against the reference; prints the first difference */
static int same_state(const Snap *r, const u8 *aram_ref, u32 hash_ref, u32 hash, int mode) {
    const int strict_nx = mode < 3;
    for (int c = 0; c < 64; c++) {
        const Chan *a = &r->ch[c], *b = &g_ch[c];
        if (a->active != b->active || a->pos != b->pos || a->frac != b->frac || a->adpcm_s != b->adpcm_s ||
            a->adpcm_step != b->adpcm_step || a->loop_s != b->loop_s || a->loop_step != b->loop_step ||
            a->loop_saved != b->loop_saved || a->last != b->last || a->eg != b->eg || a->sgc != b->sgc ||
            a->lp != b->lp) {
            printf("  slot %d: active %d/%d pos %u/%u frac %u/%u s %d/%d step %d/%d loop %d,%d,%d/%d,%d,%d last %d/%d"
                   " eg %u/%u sgc %d/%d lp %d/%d\n", c, a->active, b->active, a->pos, b->pos, a->frac, b->frac,
                   a->adpcm_s, b->adpcm_s, a->adpcm_step, b->adpcm_step, a->loop_s, a->loop_step, a->loop_saved,
                   b->loop_s, b->loop_step, b->loop_saved, a->last, b->last, a->eg, b->eg, a->sgc, b->sgc, a->lp,
                   b->lp);
            return 0;
        }
        /* the cached next sample: equal wherever both have one (a silenced slot's is never used again) */
        if (strict_nx && a->nx_ok != b->nx_ok) { printf("  slot %d: nx_ok %d/%d\n", c, a->nx_ok, b->nx_ok); return 0; }
        const int silenced = r->env[c].lvl >= ENV_SILENT && r->env[c].phase != ENV_ATTACK; /* until a key-on */
        if (a->nx_ok && b->nx_ok && a->nx != b->nx && (strict_nx || !silenced)) {
            printf("  slot %d: nx %d/%d\n", c, a->nx, b->nx);
            return 0;
        }
        if (memcmp(&r->env[c], &g_env[c], sizeof(Env))) { printf("  slot %d: envelope differs\n", c); return 0; }
        if (!s_made && r->rg_gain[c] != g_rg_gain[c] && !(mode == 4 && silenced)) {
            printf("  slot %d: the stream mute's gain %d/%d\n", c, r->rg_gain[c], g_rg_gain[c]);
            return 0;
        }
    }
    if (memcmp(r->regs, g_regs, sizeof g_regs)) { printf("  register file differs\n"); return 0; }
    if (r->active != g_active) { printf("  active mask differs\n"); return 0; }
    if (memcmp(aram_ref, g_aram, ARAM_SIZE)) { printf("  sound RAM differs\n"); return 0; }
    if (!s_made &&
        (memcmp(r->rg, g_rg, sizeof g_rg) || memcmp(r->rg_cur, g_rg_cur, sizeof g_rg_cur) ||
         memcmp(r->rg_lap, g_rg_lap, sizeof g_rg_lap) || memcmp(r->rg_mute, g_rg_mute, sizeof g_rg_mute) ||
         (s_own >= 0 && (memcmp(r->rg_fed, g_rg_fed, sizeof g_rg_fed) || memcmp(r->rg_fed0, g_rg_fed0, sizeof g_rg_fed0) ||
                         memcmp(r->rg_ring, g_rg_ring, sizeof g_rg_ring) || r->rg_next != g_rg_next)))) {
        printf("  stream mute tables differ\n");
        return 0;
    }
    if (r->mix_hash != g_mix_hash || r->stats.channel_samples != g_stats.channel_samples) {
        printf("  mix hash or channel count differs\n");
        return 0;
    }
    if (hash_ref != hash) { printf("  aica_state_hash %08X/%08X\n", hash_ref, hash); return 0; }
    return 1;
}

/* Directed: the bounds of the owed bytes (lz_store). One silenced, looped ADPCM slot steps lazily for m1 samples (one
 * nibble a sample, no wrap, no first LSA), so it owes nibbles [pos0, pos) = bytes lo..hi. Then an SH-4 store of one
 * byte or an AICA DMA of 4 bytes lands at the first or last owed byte or one byte outside it (or, in the last 8
 * cases, aica_load_driver writes sound RAM up to the last owed byte), then the state hash at once and after m2 more
 * samples. Mode 3 must give mode 0's outputs and state. Returns the number of cases that differ. */
static int directed_stores(int *ncases) {
    int bad = 0;
    for (int k = 0; k < 72; k++) {
        const int c = k & 63, var = k < 64 ? k & 7 : 8; /* 8: the sound driver loaded over the owed bytes */
        const u32 sa = 0x1000u + (u32)(k & 63) * 0x2000u, pos0 = 400 + (u32)k, m1 = 8 + (u32)(k >> 3) * 5, m2 = 50;
        u32 outs0[2] = {0, 0}, outs[2] = {0, 0};
        Snap st;
        u8 *ram0 = malloc(ARAM_SIZE);
        if (!ram0) return 1;
        for (u32 i = 0; i < 0x400; i++) g_aram[sa + i] = (u8)(0x10 | (i & 1)); /* small steps: no clamp */
        memcpy(ram0, g_aram, ARAM_SIZE);
        for (int m = 0; m <= 3; m += 3) {
            memcpy(g_aram, ram0, ARAM_SIZE);
            memset(g_regs, 0, sizeof g_regs);
            memset(g_ch, 0, sizeof g_ch);
            memset(g_env, 0, sizeof g_env);
            memset(g_lz, 0, sizeof g_lz);
            g_lz_on = 0;
            g_active = 0;
            for (int i = 0; i < 64; i++) { g_ch[i].eg = EG_MAX; g_ch[i].sgc = 3; }
#if AICA_RT
            g_aica_rt = 0;
#endif
            g_aica_mix = 1;
            g_state_extra = 0;
            g_mix_hash = 2166136261u;
            g_ring_r = g_ring_w = 0;
            const u32 base = (u32)c * 0x80;
            set16(base + 0x00, 0x4000u | (1u << 9) | (2u << 7) | (sa >> 16)); /* ADPCM, looped */
            set16(base + 0x04, sa & 0xFFFF);
            set16(base + 0x08, 100);
            set16(base + 0x0C, 60000);
            set16(base + 0x14, 0);                                               /* RR 0: the release stands */
            set16(base + 0x18, 0);                                               /* OCT 0, FNS 0: a nibble a sample */
            set16(base + 0x24, (15u << 8) | 16u);
            Chan *ch = &g_ch[c];
            ch->active = 1;
            ch->pos = pos0;
            ch->adpcm_s = 1234;
            ch->adpcm_step = 300;
            ch->loop_s = -77;
            ch->loop_step = 500;
            ch->loop_saved = 1;
            ch->sgc = 3;
            ch->eg = 0x100;
            g_active = 1ull << c;
            g_env[c].lvl = ENV_SILENT;
            g_env[c].phase = ENV_OFF;
            aica_set_quiet(m);
            u32 o = 0;
            for (u32 i = 0; i < m1; i++) {
                mix_sample();
                s16 f[2] = {0, 0};
                aica_pop_audio(f, 1);
                o = o * 31u + (u16)f[0] * 7u + (u16)f[1];
            }
            if (m == 3 && (!(g_lz_on >> c & 1) || g_lz[c].n != ch->pos - pos0)) {
                printf("directed case %d: the slot is not lazy as planned (n %u)\n", k, g_lz[c].n);
                free(ram0);
                return bad + 1;
            }
            const u32 lo = sa + (pos0 >> 1), hi = sa + ((ch->pos - 1) >> 1);
            const u32 at[8] = {lo - 1, lo, hi, hi + 1, lo - 4, lo - 3, hi, hi + 1};
            const u8 val[4] = {(u8)(0x5A ^ k), (u8)(0xC3 + k), 0x96, 0x2D};
            if (var < 4) aram_store(at[var], (u32)(g_aram[at[var]] ^ val[0] ^ 0x80u), 1); /* the byte changes */
            else if (var < 8) aram_store_bulk(at[var], val, 4);
            else { /* aica_load_driver: a driver image over sound RAM up to the last owed byte, every byte changed */
                const u32 dn = 0x20 + hi + 1;
                u8 *drv = malloc(dn);
                if (!drv) { free(ram0); return bad + 1; }
                memset(drv, 0, 0x20);
                memcpy(drv, "SDRV", 4);
                for (u32 i = 0; i <= hi; i++) drv[0x20 + i] = (u8)(g_aram[i] ^ 0x5A);
                aica_load_driver(drv, dn);
                free(drv);
            }
            o = o * 31u + aica_state_hash(); /* at once (the predictor could clamp back later) */
            for (u32 i = 0; i < m2; i++) {
                mix_sample();
                s16 f[2] = {0, 0};
                aica_pop_audio(f, 1);
                o = o * 31u + (u16)f[0] * 7u + (u16)f[1];
            }
            u32 h = aica_state_hash();
            if (m == 0) { outs0[0] = o; outs0[1] = h; snap_take(&st); }
            else {
                outs[0] = o;
                outs[1] = h;
                if (outs[0] != outs0[0] || outs[1] != outs0[1] || st.ch[c].adpcm_s != ch->adpcm_s ||
                    st.ch[c].adpcm_step != ch->adpcm_step || st.ch[c].last != ch->last) {
                    printf("directed case %d (%s at %s): mode 3 differs from mode 0 (hash %08X/%08X)\n", k,
                           var < 4 ? "store" : var < 8 ? "DMA" : "driver load",
                           var < 8 ? (const char *[]){"lo-1", "lo", "hi", "hi+1"}[var & 3] : "0..hi", outs0[1],
                           outs[1]);
                    bad++;
                }
            }
        }
        free(ram0);
        (*ncases)++;
    }
    return bad;
}

/* The sound driver's register traffic in a kart ride (counted: 1,470 reads of 0x2810 and 470 of 0x2814 a second, a
 * dozen writes that change a playing slot, half a dozen KYONEX), per sample */
static u32 s_tick, s_seen;
static void driver_traffic(void) {
    s_tick++;
    if (s_tick % 30 == 0) { wr_sized(0x280C, ((s_tick / 30) & 63) << 8, 2); s_seen += rd_sized(0x2810, 2); }
    if (s_tick % 94 == 0) { wr_sized(0x280C, ((s_tick / 94) & 63) << 8, 2); s_seen += rd_sized(0x2814, 2); }
    if (s_tick % 3675 == 0) wr_sized(((s_tick / 3675) & 63) * 0x80 + 0x28, (s_tick / 3675 & 7) << 8, 2);
    if (s_tick % 7350 == 0) wr_sized(0, slot_r0(0) | 0x8000u, 2);
}
static double seconds(void) { return (double)clock() / CLOCKS_PER_SEC; }

/* 50 copies of one ADPCM sound at once for a second of the real-time clock, the mixer as aica_reset leaves it */
static int load_part(void) {
    const int dflt = AICA_QUIET_DEFAULT;
    double best[2] = {1e9, 1e9};
    u32 h[2] = {0, 0};
    double len = 0;
    for (int rep = 0; rep < 6; rep++)
        for (int w = 0; w < 2; w++) {
            memset(g_regs, 0, sizeof g_regs); memset(g_ch, 0, sizeof g_ch); memset(g_env, 0, sizeof g_env);
            memset(g_lz, 0, sizeof g_lz); memset(&g_stats, 0, sizeof g_stats); memset(g_rg, 0, sizeof g_rg);
            memset(g_rg_cur, 0, sizeof g_rg_cur); memset(g_rg_mute, 0, sizeof g_rg_mute);
            memset(g_rg_ring, 0, sizeof g_rg_ring); memset(g_rg_lap, 0, sizeof g_rg_lap);
            memset(g_rg_fed, 0, sizeof g_rg_fed); memset(g_rg_fed0, 0, sizeof g_rg_fed0);
            g_lz_on = 0; g_active = 0; g_ring_r = g_ring_w = 0; g_mix_hash = 2166136261u; s_tick = 0;
            for (int c = 0; c < 64; c++) { g_ch[c].eg = EG_MAX; g_ch[c].sgc = 3; g_rg_gain[c] = 64; }
            for (u32 c = 0; c < 50; c++) {
                const u32 b = c * 0x80;
                set16(b + 0x00, 0x4000u | (2u << 7) | (c < 6 ? 1u << 9 : 0) | 6u);
                set16(b + 0x04, 0xE0EC); set16(b + 0x08, 0); set16(b + 0x0C, 50000);
                set16(b + 0x10, 31); set16(b + 0x14, 31); set16(b + 0x18, (15u << 11) | (c * 20));
                set16(b + 0x24, 0x0F00 | (c & 31)); set16(b + 0x28, (c & 15) << 8);
            }
            g_aica_rt = 1; g_aica_mix = 1; g_state_extra = 1;
            aica_set_quiet(w ? dflt : 3);
            wr_sized(0, slot_r0(0) | 0x8000u, 2);
            s_driver = driver_traffic;
            static s16 o[2048 * 2];
            const double t0 = seconds();
            for (u32 i = 0; i < 44100; i += 1024) aica_pop_audio(o, aica_rt_produce(1024));
            const double dt = seconds() - t0;
            s_driver = NULL;
            if (dt < best[w]) best[w] = dt;
            h[w] = aica_state_hash();
            if (w) len = g_stats.runs ? (double)g_stats.channel_samples / (double)g_stats.runs : 1.0;
        }
    g_state_extra = 0;
    const int bad = h[0] != h[1] || len < 40.0;
    printf("load: 50 heard channels, the driver's own monitor reads: %.1f samples a stretch (at least 40 wanted), %.0f"
           " ms a second against %.0f sample by sample, %s output and state\n", len, best[1] * 1000, best[0] * 1000,
           h[0] == h[1] ? "equal" : "DIFFERENT");
    return bad;
}

/* Directed: a voice taken again, as SA's driver does it. It writes 0 to the playing slot's 0x00 first, so that for the next
 * samples the slot reads the driver's own memory (sound RAM below 0x10000), into which the driver (the ARM7, no store the
 * mixer hears of) writes at that very moment; 2 to 4 samples later the slot starts anew. The one place where the runs may
 * give another sample than sample by sample: only there, and the start ends it. Six voices, each taken every 97 to 131
 * samples; s_taken marks the samples between a voice's 0 and its new start (and the one after: the interpolation). */
#define TAKE_N 44100u
static u8 s_taken[TAKE_N + 64];
static u32 s_take_at[6], s_take_go[6];
static void take_traffic(void) {
    const u32 now = s_tick++;
    for (u32 v = 0; v < 6; v++) {
        const u32 b = v * 0x80;
        if (now == s_take_at[v]) {
            wr_sized(b, 0, 2);
            s_take_go[v] = now + 2 + now % 3;
            s_take_at[v] = now + 97 + v * 6 + now % 5;
        }
        if (now <= s_take_go[v] && s_take_go[v]) {
            if (now < TAKE_N) s_taken[now] = s_taken[now + 1] = s_taken[now + 2] = 1;
            const u32 lo = ch_reg((int)v, 0x04); /* the driver's workspace, all of it that the slot can reach */
            for (u32 i = 0; i < 400; i++) g_aram[lo + i] = (u8)(now * 31u + i * 7u);
        }
        if (now == s_take_go[v]) {
            set16(b + 0x04, 0x4000 + v * 0x800);
            wr_sized(b, 0x4000u | 1u << 9 | (v & 1) << 7 | 4u, 2);
            wr_sized(b, 0xC000u | 1u << 9 | (v & 1) << 7 | 4u, 2);
        }
    }
}
static int take_part(void) {
    static s16 o[2][TAKE_N * 2];
    u32 h[2], in = 0, out = 0, taken = 0;
    for (int w = 0; w < 2; w++) {
        memset(g_regs, 0, sizeof g_regs); memset(g_ch, 0, sizeof g_ch); memset(g_env, 0, sizeof g_env);
        memset(g_lz, 0, sizeof g_lz); memset(&g_stats, 0, sizeof g_stats); memset(g_rg, 0, sizeof g_rg);
        memset(g_rg_ring, 0, sizeof g_rg_ring);
        memset(g_rg_mute, 0, sizeof g_rg_mute);
        g_lz_on = 0; g_active = 0; g_ring_r = g_ring_w = 0; g_mix_hash = 2166136261u; s_tick = 0;
        for (int c = 0; c < 64; c++) { g_ch[c].eg = EG_MAX; g_ch[c].sgc = 3; g_rg_gain[c] = 64; }
        for (u32 i = 0; i < 0x10000; i++) g_aram[i] = (u8)(i * 13u >> 3);
        for (u32 v = 0; v < 6; v++) {
            const u32 b = v * 0x80;
            s_take_at[v] = 200 + v * 17; s_take_go[v] = 0;
            set16(b + 0x00, 0x4000u | 1u << 9 | (v & 1) << 7 | 4u);
            set16(b + 0x04, 0x4000 + v * 0x800); set16(b + 0x08, 0); set16(b + 0x0C, 400);
            set16(b + 0x10, 31); set16(b + 0x14, 31); set16(b + 0x18, v * 40);
            set16(b + 0x24, 0x0F00 | (v & 1 ? 0x0F : 0x1F));
        }
        g_aica_rt = 1; g_aica_mix = 1; g_state_extra = 1;
        aica_set_quiet(w ? 4 : 3);
        wr_sized(0, slot_r0(0) | 0x8000u, 2);
        s_driver = take_traffic;
        memset(s_taken, 0, sizeof s_taken);
        for (u32 i = 0; i < TAKE_N; i += 441) aica_pop_audio(o[w] + i * 2, aica_rt_produce(441));
        s_driver = NULL;
        g_mix_hash = 0; /* (the output's own hash: compared sample for sample below) */
        g_state_extra = 0;
        h[w] = aica_state_hash();
        g_state_extra = 1;
    }
    g_state_extra = 0;
    for (u32 i = 0; i < TAKE_N; i++) {
        const int d = o[0][i * 2] != o[1][i * 2] || o[0][i * 2 + 1] != o[1][i * 2 + 1];
        taken += s_taken[i];
        if (d && s_taken[i]) in++;
        if (d && !s_taken[i] && !out++) printf("a voice taken again: sample %u differs, outside the takings\n", i);
    }
    printf("voices taken again while the ARM7 writes where they read: %u samples between, %u of them another in the runs, %u"
           " elsewhere, %s end state\n", taken, in, out, h[0] == h[1] ? "equal" : "DIFFERENT");
    return out || h[0] != h[1] || !in;
}

int main(int argc, char **argv) {
    int cases = argc > 1 ? atoi(argv[1]) : 3000;
    unsigned long long seed = argc > 2 ? strtoull(argv[2], NULL, 0) : 20261118ull;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_aram = calloc(1, ARAM_SIZE + 4);
    s_aram_start = malloc(ARAM_SIZE);
    s_aram_ref = malloc(ARAM_SIZE);
    if (!g_aram || !s_aram_start || !s_aram_ref) return 2;
    g_rng = seed * 2654435761ull + 1;
    for (u32 i = 0; i < ARAM_SIZE; i++) g_aram[i] = (u8)rnd();
    int bad = 0, modes = AICA_QUIET_MAX;
    unsigned n_made = 0;
    unsigned long long checked = 0;
    for (int k = 0; k < cases && !bad; k++) {
        g_rng = seed + (unsigned long long)k * 0x9E3779B97F4A7C15ull;
        if (!g_rng) g_rng = 1;
        forge();
        u32 n = 64 + rn(rn(4) ? 400 : 2000);
        unsigned long long pseed = g_rng ^ 0x5DEECE66Dull;
        u32 hash_every = rn(3) ? 0 : 1 + rn(800);
        snap_take(&s_start);
        memcpy(s_aram_start, g_aram, ARAM_SIZE);
        run(0, n, pseed, s_out_ref, 0, hash_every, s_hash_ref);
        u32 h_ref = aica_state_hash();
        const u32 mon_ref = s_mon;
        snap_take(&s_ref);
        memcpy(s_aram_ref, g_aram, ARAM_SIZE);
        for (int m = 1; m <= modes && !bad; m++) {
            snap_put(&s_start);
            memcpy(g_aram, s_aram_start, ARAM_SIZE);
            run(m, n, pseed, s_out, m == 3, hash_every, s_hash);
            if (m == 3) s_st3 = g_stats;
            s_made = m == 4 && s_own < 0 && (s_ref.rg_next != s_start.rg_next || g_rg_next != s_start.rg_next);
            n_made += s_made;
            if (m == 4 && (s_st3.quiet_samples != g_stats.quiet_samples || s_st3.lazy_samples != g_stats.lazy_samples ||
                           s_st3.active_channels != g_stats.active_channels || s_st3.key_ons != g_stats.key_ons)) {
                printf("case %d: mode 4 counts %llu quiet, %llu lazy, %u active, %u key-ons; mode 3 %llu, %llu, %u, %u\n", k,
                       (unsigned long long)g_stats.quiet_samples, (unsigned long long)g_stats.lazy_samples,
                       g_stats.active_channels, g_stats.key_ons, (unsigned long long)s_st3.quiet_samples,
                       (unsigned long long)s_st3.lazy_samples, s_st3.active_channels, s_st3.key_ons);
                bad = 1;
            }
            if (s_mon != mon_ref) { printf("case %d mode %d: the slot monitor's values differ\n", k, m); bad = 1; }
            for (u32 i = 0; i < n; i++)
                if (s_hash_ref[i] != s_hash[i]) {
                    printf("case %d mode %d: the state hash before sample %u differs\n", k, m, i);
                    bad = 1;
                    break;
                }
            u32 h = aica_state_hash();
            for (u32 i = 0; i < n * 2; i++)
                if (s_out_ref[i] != s_out[i]) {
                    printf("case %d mode %d: sample %u (%s) %d, reference %d\n", k, m, i / 2, i & 1 ? "R" : "L",
                           s_out[i],
                           s_out_ref[i]);
                    bad = 1;
                    break;
                }
            if (!bad && !same_state(&s_ref, s_aram_ref, h_ref, h, m)) {
                printf("case %d mode %d: the state after %u samples differs\n", k, m, n);
                bad = 1;
            }
            checked += n;
        }
        /* the next case starts from this sound RAM (stores accumulate) */
    }
    if (!bad) {
        int nd = 0, db = directed_stores(&nd);
        printf("directed: %d cases of a store, DMA or driver load at or beside the owed bytes, %d differ\n",
               nd, db);
        if (db || nd != 72) bad = 1;
        if (modes >= 4 && (load_part() || take_part())) bad = 1;
    }
    printf("pieces: %llu, %llu channel-samples in %llu stretches, %llu monitor reads; %u cases made a stream by themselves\n",
           n_pieces, n_runch, n_runs, n_mon, n_made);
    printf("modes 1-%d against 0: %d cases, %llu samples; mode %d: %llu quiet / %llu full channel-samples, formats"
           " %llu %llu %llu %llu, phases off %llu attack %llu decay1 %llu decay2 %llu, release %llu, at the gain"
           " boundary %llu, near LEA %llu, ended %llu, real-time clock %llu, mixer off %llu samples, %llu writes"
           " (%llu key), %llu stores, %llu lazy channel-samples, %llu nibbles paid, %llu mid-run state hashes%s\n",
           modes, cases, checked, 3, n_quiet, n_full, n_fmt[0], n_fmt[1], n_fmt[2], n_fmt[3], n_phase[0],
           n_phase[1],
           n_phase[2], n_phase[3], n_rel, n_bound, n_wraps, n_ends, n_rt, n_mixoff, n_writes, n_keyons, n_stores,
           n_lazy, n_paid, n_hashes,
           g_plant ? " (planted fault)" : "");
    if (!bad) {
        /* the coverage this check claims */
        if (!n_quiet || !n_full || !n_bound || !n_rt || !n_mixoff || !n_ends || !n_fmt[0] || !n_fmt[1] || !n_fmt[2] ||
            !n_fmt[3] || !n_phase[0] || !n_phase[1] || !n_phase[2] || !n_phase[3] || !n_rel ||
            (modes >= 3 && (!n_lazy || !n_paid || !n_hashes)) || (modes >= 4 && (!n_pieces || !n_mon))) {
            printf("FAIL: coverage incomplete\n");
            return 1;
        }
        printf("OK: every output sample and the state after each case equal to mode 0\n");
    } else printf("FAIL: mismatch%s\n", g_plant ? " (the planted fault was found)" : "");
    return bad;
}
