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

u32 sa_start_row(int ch, int lv, int act) {
    static const struct { u8 ch; u32 tab; } k_tab[] = {
        {SA_CHAR_SONIC, SA_STARTS}, {SA_CHAR_TAILS, 0x8C19C9D8u}, {SA_CHAR_KNUCKLES, 0x8C19CD0Cu},
        {SA_CHAR_BIG, 0x8C19D018u}, {SA_CHAR_AMY, 0x8C19D2D4u}, {SA_CHAR_GAMMA, 0x8C19D608u},
    };
    for (size_t i = 0; i < sizeof k_tab / sizeof k_tab[0]; i++) {
        if (k_tab[i].ch != ch) continue;
        for (u32 a = k_tab[i].tab; a < SA_STARTS_END; a += SA_START_ROW) {
            const s32 l = (s16)sa_rd16(a);
            if (l < 0 || l >= 43) return 0;
            if (l == lv && (s16)sa_rd16(a + 2) == act) return a;
        }
    }
    return 0;
}

static int control_on(void) { return sa_rd8(SA_V_CTRL) && sa_rd8(SA_V_CTRL_P1); }

int sa_free_play(void) {
    u32 mode = sa_rd32(SA_V_GAMEMODE);
    return (mode == 4 || mode == 5) && sa_rd16(SA_V_LSTATE) == 0xF && control_on() &&
           (s32)sa_rd32(SA_V_EVENT) == -1 && sa_rd16(SA_V_EXIT_REQ) == 0;
}

int sa_game_exit_pending(void) { return sa_rd16(SA_V_EXIT_REQ) == 3 && sa_rd16(SA_V_LSTATE) == 0xF; }
