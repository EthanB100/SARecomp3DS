#pragma once
/* The table of the drawing work that a step which is not drawn leaves out (hidden.h; docs/design/natives.md, "The work
 * of the step that is not drawn"). tools/recomp/hiddentab.py makes it from the game's code: source/recomp/
 * hidden_table.inc, never committed, which hidden_table.c takes in when it is there; hidden.c works a row out. One row
 * for every way through a piece; the rows of a place follow each other. */
#include "core/types.h"

/* The number of the table's form: of all that stands below. The tool writes its own (TABLE_ABI in hiddentab.py) into the
 * table, and hidden_table.c refuses a table with another one, so that an old table never runs by new rules. Whoever
 * changes the form raises both; tests/run.sh hidden_table knows each number's form and says so when it was forgotten. */
#define HID_TABLE_ABI 1

typedef struct HidRow {
    u32 ret;        /* the place: what its matrix push returns to */
    u32 go;         /* where the game goes on after the matching pop; below 256: the stack offset that holds it */
    u16 ops;        /* the row's first operation in g_hid_ops */
    u16 group;      /* the code of its stage that must be there: g_hid_groups; 0: none but the main program's */
    u8 pop;         /* words that the piece takes off the stack */
    u8 levels;      /* matrix stack levels it uses; HID_MORE: another row of the place follows */
    s8 lo, hi;      /* the stack words it writes itself lie from r15 + 4 lo to r15 + 4 hi (a tree's lie below) */
} HidRow;
#define HID_MORE 64u

typedef struct HidGroup { u16 first, count; } HidGroup;     /* in g_hid_members */
typedef struct HidCode { u32 lo, bytes, hash; } HidCode;    /* FNV-1a of code in main RAM */

/* An operation: what it does in bits 0-5, a in 6-10, d (signed) in 11-17, k (signed) in 18-31.
 *
 * What it does, below HID_END: a move, source + 8 * destination. R[a]: r0-r15, 16-31 fr0-fr15; T: the row's temporary
 * values; K: g_hid_k; [x]: the word at address x. */
enum { HID_K, HID_R, HID_LR, HID_T, HID_LT, HID_LK };           /* K[k]; R[a] + k; [R[a] + k]; T[a] + k; [T[a] + k]; [K[k]] */
enum { HID_STACK, HID_REG, HID_TREE, HID_TEMP, HID_WORD };      /* [r15 + 4 d]; R[d], 33 MACH, 34 MACL; the walk's
                                                                 * register d (r8-r14, pr); T[d]; HID_WORD0/1 */
#define HID_MOVE(src, dst) ((src) | (dst) << 3)
enum {
    HID_END = 48,
    HID_CHECK_R, HID_CHECK_T,       /* may words around the address R[a], T[a] be loaded? k: its bits that must be 0 */
    HID_IF,                         /* T[a] against T[d]; k: condition (HID_EQ ...) * 2 + what it must be */
    HID_IFEQ,                       /* is T[a] == K[k]? it must be d */
    HID_LDB_R, HID_LDB_T,           /* T[d] = the byte at R[a] + k, T[a] + k, its sign extended */
    HID_LDW_R, HID_LDW_T,           /* the same with a half word */
    HID_ALU,                        /* T[d] = function k & 63 of T[a] and T[k >> 6] */
    HID_WALK,                       /* the words of an object tree's walk: root T[a], r15 there = r15 + 4 d, k matrix
                                     * levels in use before it */
    HID_WALKREGS,                   /* the walk's registers r8-r14 = the CPU's */
    HID_CTX,                        /* the words of saving the library's drawing context; T[d] = its sixth */
    HID_GUARD                       /* R[a] must be K[k] */
};
enum { HID_EQ, HID_GE, HID_GT, HID_HS, HID_HI, HID_FEQ, HID_FGT };
enum {
    HID_ADD, HID_SUB, HID_AND, HID_OR, HID_XOR, HID_MUL, HID_MULUW, HID_MULSW, HID_FADD, HID_FSUB, HID_FMUL, HID_FDIV,
    HID_NEG, HID_NOT, HID_EXTUB, HID_EXTUW, HID_EXTSB, HID_EXTSW, HID_SHL1, HID_SHL2, HID_SHL8, HID_SHL16, HID_SHR1,
    HID_SHR2, HID_SHR8, HID_SHR16, HID_SAR1, HID_FNEG, HID_FABS, HID_FLOAT, HID_FTRC
};
#define HID_NTEMP 24
#define HID_WORD0 0x8C6733C0u       /* the two words of the main program that pieces write */
#define HID_WORD1 0x8C7AC048u

extern const u32 g_hid_k[], g_hid_ops[];
extern const HidRow g_hid_rows[];   /* by ret */
extern const u32 g_hid_nrows;
extern const HidGroup g_hid_groups[];
extern const u16 g_hid_members[];
extern const HidCode g_hid_code[];
extern const HidCode g_hid_main[];  /* the main program's code behind any row, and what hidden.c describes itself */
extern const u32 g_hid_nmain;       /* 0: this build has no table */
extern u32 g_hid_epoch[], g_hid_main_epoch[];   /* recomp_code_ok's kept answers, one for each range */
extern u8 g_hid_ok[], g_hid_main_ok[];
