#pragma once
/* The searches in closed form (game_native.h g_walkcf_on; docs/design/natives.md, "The searches in closed form"): the
 * hooks a search's closed form calls for the host's proof instruments and counters
 * (platform/host/walkcheck.c: the oracle SA_WALK_ORACLE=1, the forged test SA_WALK_FUZZ=n, the planted faults
 * SA_WALK_PLANT=k, the counters SA_GAME_NATIVE_STATS=1). On the 3DS every hook is empty and WCF_PLANT is 0, so the
 * apps' code is the closed form alone.
 *
 * In a search's native (c the CPU, the attempt made once a run at its entry, before anything is charged):
 *   WCX(stmt)                         a host-only statement (counters)
 *   WCF_ENTRY();                      the oracle's copy of the CPU at the attempt (declares wcf_in_)
 *   WCF_DECL(w, e, why);              a declined attempt (why: WCF_D_*); the oracle checks that it left every byte
 *   WCF_REF(cost);                    before an answer is written: the interpreter on a copy (declares wcf_ref_)
 *   WCF_CMP(w, cell, pc, left, cost); after it: the answer's PC and slice and the whole CPU against the copy
 *   WCF_PLANT(k)                      planted fault k is on (1 the fit test skipped, 2 a snapshot word wrong,
 *                                     3 the cost one too high, 4 a register the loop leaves not written, 5 one the
 *                                     instructions after the loop write not written: for g2_walk a word of its
 *                                     epilogue, 6 the records g2_walk keeps from piece to piece one off) */
#include <string.h>

#include "core/hw/mem.h"
#include "core/natives/game_native.h"

/* The searches (the counters' and cells' index), the decline causes and the cells: search w, entry e (0 the head or loop
 * A, 1 the other entry or loop B), ending x (the list and item searches: 0 found, 1 the end; g2_walk: 0 the list's end,
 * 1 the bound, 2 the exact test; gn_keys: 0 the first stream, 1 the second; gn_bsearch: 0), m class (0, 1 to 4, 5 and
 * more backward branches). */
enum { WCF_W_LISTC, WCF_W_LISTE, WCF_W_LISTD, WCF_W_WALK, WCF_W_KEYS, WCF_W_BSEARCH, WCF_NW };
enum { WCF_D_SWITCH, WCF_D_MEMORY, WCF_D_CAP, WCF_D_SLICE, WCF_D_DETECTOR, WCF_ND };
#define WCF_CELL(w, e, x, m) ((((w) * 2 + (e)) * 3 + (x)) * 3 + ((m) == 0 ? 0 : (m) <= 4u ? 1 : 2))
#define WCF_NCELL (WCF_NW * 18)

/* A word of the data at any alignment, as mem_read32 reads it in main RAM (the 3DS: one ldr). */
static inline u32 wcf_rd(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }

/* Where a loop is left: the compiler keeps what the way out needs (its moves, its additions) out of the loop's own path. */
#define WCF_LEAVE() __asm__ volatile("")

/* A list's node is read directly below this offset in its mirror (one immediate for the compare; the last 64 KB of main RAM
 * go the way of the loop itself). */
#define WCF_LIST_TOP (RAM_SIZE - 0x10000u)

/* A census build (-DSA_CENSUS) hooks idle_check's passes one by one: no closed form there. */
#ifdef SA_CENSUS
#define WCF_ALLOWED 0
#else
#define WCF_ALLOWED 1
#endif

#ifndef __3DS__
#include "platform/host/walkcheck.h"
#define WCX(...) __VA_ARGS__
#define WCF_PLANT(k) (g_wcf_plant == (k))
#define WCF_ENTRY() Sh4 wcf_in_; if (g_wcf_oracle) memcpy(&wcf_in_, c, sizeof wcf_in_)
#define WCF_DECL(w, e, why) wcf_decline((w), (e), (why), c, g_wcf_oracle ? &wcf_in_ : NULL)
#define WCF_REF(cost) Sh4 wcf_ref_; if (g_wcf_oracle) wcf_ref(&wcf_ref_, c, (cost))
#define WCF_CMP(w, cell, pc, left, cost) \
    do { if (g_wcf_oracle) wcf_cmp((w), (cell), c, &wcf_ref_, (cost), (pc), (left)); } while (0)
#else
#define WCX(...)
#define WCF_PLANT(k) 0
#define WCF_ENTRY() ((void)0)
#define WCF_DECL(w, e, why) ((void)(why))
#define WCF_REF(cost) ((void)0)
#define WCF_CMP(w, cell, pc, left, cost) ((void)0)
#endif
