/* The controller bus's list (source/core/hw/maple.h) with the memory card's own code (vmu.c): lists as the game's
 * library makes them, a question for the card, fillers, the controller's question, the other ports. Every question must
 * be answered at its own address with the very words it gets in a list of its own, and nothing else may be written.
 *
 * usage: maple_check [lists] [seed] [old]
 *   old: the list read as until 0.5.0 (g_busword 0). The run must then fail: the controller's question behind the
 *        card's goes without an answer. tests/run.sh runs it too, as the proof that this check sees the fault. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/types.h"
#include "core/hw/dc_hw.h"
#include "../source/core/hw/vmu.c"

/* ---- what maple.h needs of dc_hw.c ---- */
static DcInput g_input, g_pad_polled;
void (*g_maple_pad_hook)(DcInput *in);
static int g_cold_maple;
int g_busword = 1;
#undef CS
#define CS(x) ((void)0)
#define WORDS (4u * 1024u * 1024u) /* main RAM, 0x0C000000 */
static u32 *g_mem, *g_first;       /* now, and before the list */
static u32 g_wrote, g_strange, g_reads;
static u32 mem_read32(u32 a) {
    g_reads++;
    return (a & 0x1C000000u) == 0x0C000000u ? g_mem[(a >> 2) & (WORDS - 1)] : 0x5A5A5A5Au;
}
static void mem_write32(u32 a, u32 v) {
    g_wrote++;
    if ((a & 0x1C000000u) == 0x0C000000u) g_mem[(a >> 2) & (WORDS - 1)] = v;
    else g_strange++;
}
u32 aica_read(u32 a, int size) { (void)size; return a & 4 ? 0x2345u : 0x9ABCu; }
void dc_log(const char *f, ...) { (void)f; }

#include "core/hw/maple.h"

/* ---- the lists ---- */
#define LIST 0x0C6885E0u  /* where the game has its own, and the answers' room behind it */
#define ANSWERS 0x0C700000u
#define ROOM 0x400u       /* bytes an answer has, as the game's */
#define AT(a) g_mem[((a) & 0xFFFFFFu) >> 2] /* the word of main RAM at a */
#define MAXQ 24
static u64 g_rng = 1;
static u32 rnd(void) { g_rng = g_rng * 6364136223846793005ull + 1442695040888963407ull; return (u32)(g_rng >> 33); }
static u32 below(u32 n) { return rnd() % n; }

typedef struct Q { u32 port, unit, cmd, len, data[40]; } Q; /* unit: 0x20 the controller, 0x01 the card in its slot */
static u32 g_at;             /* the next word of the list */
static u32 g_entry;          /* the last entry's first word (the end mark goes there) */
static void put(u32 v) { AT(g_at) = v; g_at += 4; }
static void list_new(void) { g_at = g_entry = LIST; }
static void entry(u32 w0) { g_entry = g_at; put(w0); }
static void fillers(u32 n) { while (n--) entry(0x700u); }
static u32 answer_at(u32 i) { return ANSWERS + i * ROOM; }
static void question(const Q *q, u32 recv) {
    entry(q->len | q->port << 16);
    put(recv);
    put(q->cmd | (q->port << 6 | q->unit) << 8 | q->port << 22 | q->len << 24);
    for (u32 i = 0; i < q->len; i++) put(q->data[i]);
}
static void list_end(void) { AT(g_entry) |= 0x80000000u; }

static Q pad_question(u32 port) { Q q = {port, 0x20, 9, 1, {0x01000000u}}; return q; }
static Q find_question(u32 port) { Q q = {port, 0x20, 1, 0, {0}}; return q; }
static Q card_question(void) {
    Q q = {0, 0x01, 1, 0, {0}};
    const u32 loc = below(256) << 24;
    switch (below(6)) {
    case 0: break;                                                                    /* who are you */
    case 1: q.cmd = 10; q.len = 2; q.data[0] = 0x02000000u; q.data[1] = 0; break;      /* the card's sizes */
    case 2: q.cmd = 11; q.len = 2; q.data[0] = 0x02000000u; q.data[1] = loc; break;    /* read a block */
    case 3:                                                                           /* write a quarter of one */
        q.cmd = 12; q.len = 34; q.data[0] = 0x02000000u; q.data[1] = loc | below(4) << 8;
        for (int i = 2; i < 34; i++) q.data[i] = rnd();
        break;
    case 4: q.cmd = 13; q.len = 2; q.data[0] = 0x02000000u; q.data[1] = loc | 4 << 8; break; /* the write is over */
    default: q.cmd = 11; q.len = 2; q.data[0] = 0x08000000u; q.data[1] = 0; break;     /* the clock */
    }
    return q;
}

static u32 g_bad, g_lists, g_questions, g_pads, g_pads_behind_card;
static void bad(const char *what, u32 list, u32 i) {
    if (++g_bad <= 8) printf("maple_check: list %u question %u: %s\n", list, i, what);
}

/* One list of nq questions, `gap` fillers between two of the same port (the game's rule), `lead` before the first. */
static void run_list(const Q *q, u32 nq, u32 gap, u32 lead, u32 no) {
    static u8 card[VMU_SIZE];
    static u32 alone[MAXQ][ROOM / 4];
    memcpy(card, vmu_image(), VMU_SIZE);
    const int rule = g_busword;
    g_busword = 1;
    for (u32 i = 0; i < nq; i++) { /* each question in a list of its own, no filler: the same with either reading */
        memset(&AT(ANSWERS), 0xEE, ROOM);
        list_new();
        question(&q[i], ANSWERS);
        list_end();
        maple_list(LIST);
        memcpy(alone[i], &AT(ANSWERS), ROOM);
    }
    g_busword = rule;
    static u8 after[VMU_SIZE];
    memcpy(after, vmu_image(), VMU_SIZE);
    vmu_set_image(card);
    memset(&AT(ANSWERS), 0xEE, nq * ROOM);
    list_new();
    fillers(lead);
    for (u32 i = 0; i < nq; i++) {
        if (i && q[i].port == q[i - 1].port) fillers(gap);
        question(&q[i], answer_at(i));
    }
    list_end();
    memcpy(g_first, g_mem, WORDS / 4 * 4); /* the part below 0x0C400000: no list or answer lies there */
    maple_list(LIST);
    g_lists++;
    for (u32 i = 0; i < nq; i++) {
        const u32 *a = &AT(answer_at(i));
        const int pad = q[i].port == 0 && q[i].cmd == 9;
        g_questions++;
        g_pads += pad;
        g_pads_behind_card += pad && i && q[i - 1].unit == 1;
        if (a[0] == 0xEEEEEEEEu) bad(pad ? "the controller was not answered" : "not answered", no, i);
        else if (memcmp(a, alone[i], ROOM)) bad("another answer than in a list of its own", no, i);
        if (q[i].port && a[0] != 0xFFFFFFFFu) bad("an answer from a port with nothing in it", no, i);
        if (pad) {
            const u32 want = (u32)(u16)~g_input.buttons | (u32)g_input.rtrig << 16 | (u32)g_input.ltrig << 24;
            const u32 axes = (u32)(u8)(g_input.joyx + 128) | (u32)(u8)(g_input.joyy + 128) << 8 | 0x80800000u;
            if (a[2] != want || a[3] != axes) bad("the controller's answer is not the pad", no, i);
            if ((a[0] >> 16 & 1) != (u32)vmu_plugged()) bad("the controller names the wrong slots", no, i);
        }
        if (q[i].unit == 1 && !vmu_plugged() && a[0] != 0xFFFFFFFFu)
            bad("an answer from a card that is not there", no, i);
    }
    if (memcmp(vmu_image(), after, VMU_SIZE)) bad("the card holds something else than after single questions", no, 0);
    if (memcmp(g_first, g_mem, WORDS / 4 * 4)) bad("written where no question asked for it", no, 0);
}

static void new_pad(void) {
    g_input.buttons = (u16)(rnd() & 0x7FF);
    g_input.ltrig = (u8)rnd(); g_input.rtrig = (u8)rnd();
    g_input.joyx = (s8)rnd(); g_input.joyy = (s8)rnd();
}

static void check(const char *what, int ok) { if (!ok) { g_bad++; printf("maple_check: %s\n", what); } }

int main(int argc, char **argv) {
    const u32 n = argc > 1 ? (u32)atoi(argv[1]) : 4000;
    if (argc > 2) g_rng = (u64)atoll(argv[2]) * 2 + 1;
    const int old = argc > 3 && !strcmp(argv[3], "old");
    g_mem = (u32 *)calloc(WORDS, 4);
    g_first = (u32 *)calloc(WORDS, 4);
    if (!g_mem || !g_first) { printf("maple_check: out of memory\n"); return 2; }
    for (u32 i = 0; i < WORDS / 4; i++) g_mem[i] = rnd();
    vmu_set_image(NULL);
    g_busword = !old;

    /* the game's own list while it saves: the card, five fillers, the controller, a look into the three other ports */
    for (u32 k = 0; k < n; k++) {
        Q q[5] = {card_question(), pad_question(0), find_question(1), find_question(2), find_question(3)};
        vmu_plug(k % 5 != 4); /* every fifth list without a card in the slot */
        new_pad();
        run_list(q, 5, 5, 0, k);
    }
    /* any list the library can make: other numbers of fillers, more questions, a second controller asked after */
    for (u32 k = 0; k < n; k++) {
        Q q[MAXQ];
        const u32 nq = 1 + below(MAXQ - 1);
        for (u32 i = 0; i < nq; i++) {
            const u32 r = below(8);
            q[i] = r < 3 ? card_question() : r < 5 ? pad_question(0) : r < 6 ? pad_question(1)
                                                                       : find_question(below(4));
        }
        vmu_plug(below(5) != 0);
        new_pad();
        run_list(q, nq, below(11), below(6), n + k);
    }
    const u32 lost = g_bad;
    if (!old) {
        /* the entries that ask nothing are one word each, whichever they are, and their end mark ends the list */
        static const u32 one[4] = {0x700u, 0x200u, 0x300u, 0x400u};
        const Q pad = pad_question(0), look = find_question(0);
        vmu_plug(1);
        for (int k = 0; k < 4; k++)
            for (u32 many = 1; many <= 4; many++) {
                list_new();
                for (u32 i = 0; i < many; i++) entry(one[k]);
                question(&pad, answer_at(0));
                question(&look, answer_at(1));
                list_end();
                AT(answer_at(0)) = AT(answer_at(1)) = 0;
                maple_list(LIST);
                check("a question behind entries of one word was not answered",
                      (AT(answer_at(0)) & 0xFF) == 8 && (AT(answer_at(1)) & 0xFF) == 5);
                list_new();
                question(&pad, answer_at(0));
                entry(one[k]);
                list_end();
                question(&look, answer_at(1));
                AT(answer_at(0)) = AT(answer_at(1)) = 0;
                maple_list(LIST);
                check("the end mark on an entry of one word did not end the list",
                      (AT(answer_at(0)) & 0xFF) == 8 && !AT(answer_at(1)));
            }
        /* the preparation from the disc reads so whatever the switch says */
        g_busword = 0; g_cold_maple = 1;
        list_new(); fillers(5); question(&pad, answer_at(0)); list_end();
        AT(answer_at(0)) = 0;
        maple_list(LIST);
        check("the preparation from the disc lost the controller", (AT(answer_at(0)) & 0xFF) == 8);
        g_busword = 1; g_cold_maple = 0;
        /* broken lists: none ends the program, all end; an answer goes to main RAM or nowhere */
        for (u32 i = 0; i < WORDS; i++) g_mem[i] = 0x700u; /* fillers for ever */
        g_reads = g_wrote = 0;
        maple_list(LIST);
        check("a list without an end was read on and on", g_reads == MAPLE_ENTRIES && !g_wrote);
        g_strange = 0;
        for (u32 k = 0; k < n; k++) {
            for (u32 i = 0; i < 4096; i++) /* most words without an end mark, half of them without a pattern */
                AT(LIST + 4 * i) = rnd() & (below(3) ? ~0x80000000u : ~0u) & (below(2) ? ~0x700u : ~0u);
            g_reads = 0;
            maple_list(LIST);
            check("a list of random words was read too long", g_reads <= MAPLE_ENTRIES * (3u + 255u));
        }
        check("an answer went to something else than main RAM", !g_strange);
    }
    printf("maple_check: %s: %u lists, %u questions, %u for the controller, %u of them right behind the card's; "
           "%u wrong%s\n",
           g_bad ? "FAIL" : "OK", g_lists, g_questions, g_pads, g_pads_behind_card, old ? lost : g_bad,
           old ? " with the reading of until 0.5.0" : "; one-word entries, end marks, broken lists right");
    return g_bad ? 1 : 0;
}
