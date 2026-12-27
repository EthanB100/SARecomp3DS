/* The table of the drawing work that a step which is not drawn leaves out (hidden_table.h). tools/recomp/hiddentab.py
 * makes it from the game's code (tools/make_set.sh runs it), so it is never committed. A build without it has no rows,
 * and hidden_code_ok says no: nothing is left out, and the game's own code runs in every step. */
#include "core/natives/hidden_table.h"

#if defined(__has_include)
#if __has_include("recomp/hidden_table.inc")
#include "recomp/hidden_table.inc"
#define HID_MADE 1
#ifndef HID_MADE_ABI
#define HID_MADE_ABI 1 /* a table from before the number was written into it has the first form */
#endif
#if HID_MADE_ABI != HID_TABLE_ABI
#error "source/recomp/hidden_table.inc has another form than hidden_table.h: make it again with tools/recomp/hiddentab.py make (tools/make_set.sh does it by itself)"
#endif
#endif
#endif

#ifndef HID_MADE
const u32 g_hid_k[1] = {0}, g_hid_ops[1] = {HID_END};
const HidRow g_hid_rows[1] = {{0}};
const HidGroup g_hid_groups[1] = {{0}};
const u16 g_hid_members[1] = {0};
const HidCode g_hid_code[1] = {{0}}, g_hid_main[1] = {{0}};
const u32 g_hid_nrows = 0, g_hid_nmain = 0;
u32 g_hid_epoch[1], g_hid_main_epoch[1];
u8 g_hid_ok[1], g_hid_main_ok[1];
#endif
