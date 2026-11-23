/* Sonic Adventure (DC PAL v1.003) warp primitives (sawarp.h). */
#include "core/game/sawarp.h"
#include "core/idle_skip.h"

void sa_write(u32 a, int size, u32 v) {
    u32 off = a & (RAM_SIZE - 1);
    if (UNLIKELY(g_code_line[off >> 5])) mem_code_write(a); /* never for the game variables (data lines) */
    if (size == 1) g_ram[off] = (u8)v;
    else if (size == 2) { u16 x = (u16)v; memcpy(g_ram + off, &x, 2); }
    else { memcpy(g_ram + off, &v, 4); }
    idle_skip_reset(); /* forget idle-pass certificates: guest RAM changed between fields */
}

static int control_on(void) { return sa_rd8(SA_V_CTRL) && sa_rd8(SA_V_CTRL_P1); }

int sa_free_play(void) {
    u32 mode = sa_rd32(SA_V_GAMEMODE);
    return (mode == 4 || mode == 5) && sa_rd16(SA_V_LSTATE) == 0xF && control_on() &&
           (s32)sa_rd32(SA_V_EVENT) == -1 && sa_rd16(SA_V_EXIT_REQ) == 0;
}

int sa_game_exit_pending(void) { return sa_rd16(SA_V_EXIT_REQ) == 3 && sa_rd16(SA_V_LSTATE) == 0xF; }
