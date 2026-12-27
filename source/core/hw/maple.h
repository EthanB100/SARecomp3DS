/* The Maple bus: the list the game sends to it once a field, and the answers of controller A and of the memory card
 * in it (vmu.c). Included by dc_hw.c alone, which holds the DMA's registers, the pad (g_input) and the two switches
 * g_busword and g_cold_maple; tests/maple_check.c includes it with names of its own for them.
 *
 * The list is made of 32-bit words. Bit 31 of an entry's first word marks the last entry, bits 16-17 are the port, bits
 * 8-10 the pattern:
 *   0         a question: a second word with the address for the answer, the frame's own first word (command,
 *             recipient, sender, length) and as many data words as bits 0-7 of the first word say
 *   7         a filler: this one word and nothing else. The bus only lets time pass
 *   2, 4      the light gun has the port, gives it back: this one word
 *   3         a reset of the port: this one word
 * The game's library writes the last four so: each puts one word down and moves its pointer on by one (0x8C65F70C the
 * fillers, 0x8C65FC0C and 0x8C65FC54 the gun, 0x8C65FBD2 the reset). In play it sends questions and fillers alone:
 * five fillers (its default) between two questions to the same port, so that the devices there have time to turn
 * round. Every list with a command for the memory card has them, as the controller's question follows the card's. The
 * gun's two have no caller in the game's main program; the reset has one, which play did not reach in any run.
 *
 * Until 0.5.0 every entry with a pattern was read as two words. Behind five fillers that lands beside the controller's
 * question, which was then never answered: for as long as the game used the card, in every second field, it kept the
 * buttons and the stick of an earlier one. g_busword 0 is that reading, for the recordings made with it (dc_hw.h). */
#pragma once

#include "core/types.h"

static void maple_write_devinfo(u32 dst, u32 addr_byte, u32 sender) {
    /* Response header: DEVICE_STATUS (5), 28 words. */
    u32 hdr = 5u | (sender << 8) | (addr_byte << 16) | (28u << 24);
    mem_write32(dst, hdr);
    u8 info[112];
    memset(info, 0, sizeof(info));
    u32 func = 0x01000000u; /* controller, big-endian function mask */
    memcpy(info + 0, &func, 4);
    u32 fd0 = 0xFE060F00u;  /* standard controller capabilities (big-endian) */
    memcpy(info + 4, &fd0, 4);
    info[16] = 0xFF;        /* area code: all regions */
    info[17] = 0;           /* connector direction */
    const char *name = "Dreamcast Controller         ";
    memcpy(info + 18, name, 30);
    if (g_cold_maple) info[18 + 29] = ' '; /* the cold boot: the name padded with spaces to all 30 bytes */
    const char *lic = "Produced By or Under License From SEGA ENTERPRISES,LTD.     ";
    memcpy(info + 48, lic, 60);
    info[108] = 0xAE; info[109] = 0x01; /* standby power 430 (0x01AE) */
    info[110] = 0xF4; info[111] = 0x01; /* max power 500 */
    for (int i = 0; i < 112; i += 4) { u32 w; memcpy(&w, info + i, 4); mem_write32(dst + 4 + i, w); }
}

static void maple_write_condition(u32 dst, u32 addr_byte, u32 sender) {
    u32 hdr = 8u | (sender << 8) | (addr_byte << 16) | (3u << 24);
    mem_write32(dst, hdr);
    mem_write32(dst + 4, 0x01000000u);
#ifndef __3DS__
    if (g_maple_pad_hook) g_maple_pad_hook(&g_input); /* host stepx.c: the poll log and the lock by poll index */
#endif
    u16 btn = (u16)~g_input.buttons;
    u32 w1 = (u32)btn | ((u32)g_input.rtrig << 16) | ((u32)g_input.ltrig << 24);
    u32 jx = (u32)(u8)(g_input.joyx + 128), jy = (u32)(u8)(g_input.joyy + 128);
    u32 w2 = jx | (jy << 8) | (0x80u << 16) | (0x80u << 24);
    if (g_cold_maple) w2 &= 0x00FFFFFFu; /* the cold boot: the fourth axis byte 0, as in the installer's snapshot */
    mem_write32(dst + 8, w1);
    mem_write32(dst + 12, w2);
#ifndef __3DS__
    g_pad_polled = g_input;
#endif
}

/* Frame addressed to the VMU in controller A's slot 1 (vmu.c). */
static void maple_vmu(u32 p, u32 len, u32 recv, u32 cmd, u32 sender) {
    static u32 in[256], out[256];
    u32 nout = 0;
    for (u32 i = 0; i < len; i++) in[i] = mem_read32(p + 12 + 4 * i);
    /* The VMU's clock is the console's RTC (seconds since 1950, following
     * emulated AICA time in every video mode): both halves of one instant. */
    u32 rtc = (aica_read(0x00710000u, 4) << 16) | aica_read(0x00710004u, 4);
    u32 code = vmu_maple(cmd, in, len, out, &nout, rtc);
    mem_write32(recv, (code & 0xFFu) | (sender << 8) | (0x01u << 16) | (nout << 24));
    for (u32 i = 0; i < nout; i++) mem_write32(recv + 4 + 4 * i, out[i]);
}

/* A question's answer goes to main RAM, as the bus's own address check has it (the game opens no other area to it). */
static int maple_answer_ok(u32 recv) { return (recv & 0x1C000000u) == 0x0C000000u; }

/* The list at p. One that never ends (none of the game's does: its longest, 24 devices with fillers before each, would
 * have 144 entries) is left after MAPLE_ENTRIES of them and the DMA ends as usual, so that the game goes on. */
#define MAPLE_ENTRIES 256
static void maple_list(u32 p) {
    const int word = g_busword || g_cold_maple;
    for (int guard = 0; guard < (word ? MAPLE_ENTRIES : 64); guard++) {
        u32 w0 = mem_read32(p);
        int last = (w0 >> 31) & 1;
        if ((w0 >> 8) & 7) { /* a filler, the light gun's or a reset: no question */
            p += word ? 4 : 8;
            if (last) break;
            continue;
        }
        u32 recv = mem_read32(p + 4);
        u32 len = w0 & 0xFF;
        u32 port = (w0 >> 16) & 3;
        u32 frame = mem_read32(p + 8);
        CS(cs_dma(CS_DMA_MAPLE, recv, p, 12 + len * 4));   /* receive buffer = destination, command list = source */
        u32 cmd = frame & 0xFF;
        u32 recipient = (frame >> 8) & 0xFF;
        u32 sender = (frame >> 16) & 0xFF;
        int is_main = (recipient & 0x20) != 0;
        if (word && !maple_answer_ok(recv)) {
            /* a list gone wrong: nothing is written */
        } else if (port == 0 && is_main) {
            /* The main device's address in every reply also flags the
             * expansion devices present: bit 0 = slot 1 (the VMU). */
            u32 addr_byte = (port << 6) | 0x20 | (vmu_plugged() ? 0x01u : 0u);
            switch (cmd) {
            case 1: /* DEVICE_REQUEST */
            case 2: /* ALL_STATUS_REQUEST */
                maple_write_devinfo(recv, addr_byte, sender);
                break;
            case 9: /* GET_CONDITION */
                maple_write_condition(recv, addr_byte, sender);
                break;
            case 3: /* RESET */
            case 4: /* SHUTDOWN */
            default:
                /* Acknowledge (7 = COMMAND_ACK). */
                mem_write32(recv, 7u | (sender << 8) | (addr_byte << 16));
                break;
            }
        } else if (port == 0 && (recipient & 0x3F) == 0x01 && vmu_plugged()) {
            maple_vmu(p, len, recv, cmd, sender);
        } else {
            mem_write32(recv, 0xFFFFFFFFu); /* no device */
        }
        p += 12 + len * 4;
        if (last) break;
    }
}
