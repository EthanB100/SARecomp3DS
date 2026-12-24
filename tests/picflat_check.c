/* The flat-picture rule (core/video/pvr_picflat.h). "One depth": equal values, rounding apart (the values measured in
 * Speed Highway act 1), a real tilt, signs, zero, NaN, and the bound itself. A level setting left over from the last
 * model (pvr_pic_tsp): which words change and how; and the level the console's chip then takes an item box's picture
 * from, on every target of the top screen, worked out with the renderer's own functions from the words the game sends
 * (seen blurred on a console). The bias of every other polygon (config texsharp, pvr_sharp_bias): its steps on every
 * target, and what the last one gives a floor. That the renderer calls them is held by tests/s3d_src_check.c. */
#include <math.h>
#include <stdio.h>
#include "core/video/pvr_picflat.h"

static int g_n, g_bad;
#define CHECK(c, ...) do { g_n++; if (!(c)) { g_bad++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* ---- the level a picture is taken from ---------------------------------------------------------------------------- */
/* The six targets a picture is drawn on (the 640x480 frame's size there): 400 and 800 dots, 4:3 of both, Supersampling
 * and its 4:3. A 3D picture is drawn on two eyes of the first or the second kind. */
static const struct { const char *name; float w, h; } k_tg[] = {
    {"400x240", 400, 240}, {"4:3, 320x240", 320, 240}, {"800x240", 800, 240},
    {"4:3, 640x240", 640, 240}, {"800x480", 800, 480}, {"4:3, 640x480", 640, 480}};
#define N_TG (int)(sizeof k_tg / sizeof *k_tg)

/* The PICA's level value for a picture `side` frame pixels wide and high that shows `texels` of its texture each way: the
 * larger of its two steps, plus the LOD word's bias. The chip takes the nearest level (measured in a console's own
 * screenshots). */
static float level_value(float texels, float side, int tg, u32 lod) {
    const float dx = texels / (side * k_tg[tg].w / 640.0f), dy = texels / (side * k_tg[tg].h / 480.0f);
    s32 bias = (s32)(lod & 0x1FFFu);
    if (bias & 0x1000) bias -= 0x2000;
    return log2f(dx > dy ? dx : dy) + (float)bias / 256.0f;
}
static int nearest(float v, int levels) {
    const int n = (int)floorf(v + 0.5f);
    return n < 0 ? 0 : n > levels ? levels : n;
}

static void check_leftover(void) {
    const f32 item = u2f(0x3DCCCCCCu); /* 1/w of every item picture: 1 / 10.0 as the SH-4 rounds it */
    /* which words change: only a sprite routine's (28), point or bilinear, above normal; only the D adjust; to normal */
    for (u32 low = 0; low < 128; low++)
        for (u32 w = 0; w < 4 * 16 * 8; w++) {
            const u32 pcw = 0x828C0000u | low, d = w & 15u, filter = w >> 4 & 3u;
            const u32 tsp = 0x941000DBu | (w >> 6) << 15 | filter << 13 | d << 8, got = pvr_pic_tsp(pcw, tsp, item);
            const u32 want = low == 0x28u && filter < 2 && d > 4 ? (tsp & ~0xF00u) | 0x400u : tsp;
            CHECK(got == want, "pcw %08X tsp %08X: %08X, wanted %08X", pcw, tsp, got, want);
            CHECK(pvr_dadj_bias(got) <= pvr_dadj_bias(tsp), "pcw %08X tsp %08X is softer", pcw, tsp);
            CHECK(pvr_pic_tsp(pcw, got, item) == got, "pcw %08X tsp %08X: not the same twice", pcw, tsp);
        }
    /* the words of Speed Highway act 1: the blurred pictures', a sharp one's, and the same bits on a model */
    CHECK(pvr_pic_tsp(0x828C0028u, 0x9414AFDBu, item) == 0x9414A4DBu, "the blurred pictures' word");
    CHECK(pvr_pic_tsp(0x828C0028u, 0x9410A4DBu, item) == 0x9410A4DBu, "a sharp picture's word");
    CHECK(pvr_pic_tsp(0x828C000Eu, 0x9414AFDBu, item) == 0x9414AFDBu, "a model's word");
    CHECK(pvr_pic_tsp(0x828C0028u, 0x9414AFDBu, 0.1f) == 0x9414A4DBu, "the item pictures' depth rounded to nearest");
    /* the world keeps its words: the lights of Speed Highway, sprites that face the screen with the same header and the
     * same leftover (word, nearest and farthest 1/w), and a patch of light that lies on the road of act 2 (four corners) */
    static const struct { u32 tsp; f32 z[4]; } world[] = {
        {0x8494AFC9u, {0.00118962f, 0.0124017f}}, {0x8490AFC9u, {0.00567592f, 0.231832f}},
        {0x8491A6C9u, {0.00957683f, 0.0115194f}}, {0x8491AFC9u, {0.0146868f, 0.016916f}},
        {0x8411AFD2u, {0.0130026788f, 0.0357967615f, 0.00848062523f, 0.0145045072f}}};
    for (int i = 0; i < (int)(sizeof world / sizeof *world); i++)
        for (int k = 0; k < 4 && world[i].z[k] != 0.0f; k++)
            CHECK(pvr_pic_tsp(0x828C0028u, world[i].tsp, world[i].z[k]) == world[i].tsp, "a light in the world at 1/w %g",
                  world[i].z[k]);
    static const f32 near[] = {0.09999f, 0.10001f, 0.111111104f, 0.2f, 0.5f, 1.0f, 0.0f, -0.1f, NAN};
    for (int i = 0; i < (int)(sizeof near / sizeof *near); i++)
        CHECK(pvr_pic_tsp(0x828C0028u, 0x9414AFDBu, near[i]) == 0x9414AFDBu, "another depth, 1/w %g", near[i]);
}

static void check_levels(void) {
    /* D adjust as a bias: log2(n / 4) in 1/256; none in the trilinear modes */
    for (u32 d = 1; d < 16; d++) {
        const s32 want = (s32)lroundf(256.0f * log2f((float)d / 4.0f));
        const s32 got = pvr_dadj_bias(0x2000u | d << 8);
        CHECK(got == want, "D adjust %u: %d, wanted %d", d, (int)got, (int)want);
        CHECK(pvr_dadj_bias(0x4000u | d << 8) == 0 && pvr_dadj_bias(0x6000u | d << 8) == 0, "D adjust %u, trilinear", d);
    }
    CHECK(pvr_lod_word(3, 0x9414AFDBu, -256) == 0x000300E8u && pvr_lod_word(3, 0x9410A4DBu, -256) == 0x00031F00u &&
          pvr_lod_word(0, 0x9414AFDBu, -256) == 0, "the PICA's words of a blurred and a sharp picture, and without levels");
    static const s32 k_bias[N_TG] = {-256, -256, -256, -256, 0, 0};
    for (int t = 0; t < N_TG; t++) {
        const s32 flat = pvr_pic_flat_bias(640, 480, k_tg[t].w, k_tg[t].h);
        CHECK(flat == k_bias[t], "%s: the flat pictures' bias %d, wanted %d", k_tg[t].name, (int)flat, (int)k_bias[t]);
        /* A picked-up picture: a 64x64 texture (levels 32, 16 and 8), 255/256 of it over 64 frame pixels. At rest the
         * chip has nothing to choose: the value is 0 or less, the full picture however it rounds. */
        const u32 raw = 0x9414AFDBu, tsp = pvr_pic_tsp(0x828C0028u, raw, 0.1f);
        const float rest = level_value(63.75f, 64, t, pvr_lod_word(3, tsp, flat));
        CHECK(rest <= 0.0f, "%s: at rest the value is %.3f: not always the full picture", k_tg[t].name, rest);
        /* what the game's own word gives there: the 16x16 copy (what was seen on the console) */
        const float old = level_value(63.75f, 64, t, pvr_lod_word(3, raw, flat));
        CHECK(nearest(old, 3) == 2, "%s: the game's word: the value is %.3f, level %d", k_tg[t].name, old, nearest(old, 3));
        /* while it shrinks away (64 to 2 pixels) every leftover gives the value a Dreamcast has for a picture without one */
        for (int side = 64; side >= 2; side--)
            for (u32 d = 5; d < 16; d++) {
                const u32 w = (raw & ~0xF00u) | d << 8;
                const float v = level_value(63.75f, (float)side, t, pvr_lod_word(3, pvr_pic_tsp(0x828C0028u, w, 0.1f), flat));
                CHECK(fabsf(v - log2f(63.75f / (float)side)) < 1.0f / 256.0f, "%s, %d pixels, D adjust %u: the value is %.3f",
                      k_tg[t].name, side, d, v);
            }
    }
    CHECK(pvr_pic_flat_bias(320, 240, 800, 480) == 0, "a frame smaller than the target keeps the chip's choice");
}

/* config texsharp: 0 to 4 quarters of the way from the chip's choice to the Dreamcast's */
static void check_sharp(void) {
    for (int t = 0; t < N_TG; t++) {
        const s32 full = pvr_pic_flat_bias(640, 480, k_tg[t].w, k_tg[t].h);
        for (int q = 0; q <= 4; q++) {
            const s32 b = pvr_sharp_bias(full, PVR_SHARP_STEP * q), want = k_tg[t].h < 480 ? -64 * q : 0;
            CHECK(b == want, "%s, step %d: bias %d, wanted %d", k_tg[t].name, q, (int)b, (int)want);
            /* every word the game can send: the bias on top of its own level setting, whole in the chip's 13 bits, and the
             * number of levels untouched; step 0 is the word of a game without the key */
            for (u32 d = 0; d < 16; d++)
                for (u32 f = 0; f < 4; f++)
                    for (u32 n = 0; n <= 7; n++) {
                        const u32 tsp = f << 13 | d << 8, w = pvr_lod_word(n, tsp, b);
                        s32 got = (s32)(w & 0x1FFFu);
                        if (got & 0x1000) got -= 0x2000;
                        CHECK(n ? got == pvr_dadj_bias(tsp) + b && w >> 16 == n && !(w & 0xE000u) : !w,
                              "%s, step %d, D adjust %u, filter %u, %u levels: word %08X", k_tg[t].name, q, d, f, n, w);
                        if (!q) CHECK(w == pvr_lod_word(n, tsp, 0), "step 0 changes the word");
                    }
        }
        /* a floor: its texture is pressed together down the screen, so the rows decide. `deep` texels a row of the
         * Dreamcast's picture, a quarter of that across: with the last step the chip's value is the Dreamcast's */
        for (float deep = 0.5f; deep < 40.0f; deep *= 1.07f) {
            const float dy = deep * 480.0f / k_tg[t].h, dx = deep * 0.25f * 640.0f / k_tg[t].w;
            const float v = log2f(dx > dy ? dx : dy), dc = log2f(deep);
            CHECK(fabsf(v + (float)pvr_sharp_bias(full, 256) / 256.0f - dc) < 1e-3f, "%s: a floor of %.2f texels a row: %.3f, "
                  "the Dreamcast's %.3f", k_tg[t].name, deep, v + (float)pvr_sharp_bias(full, 256) / 256.0f, dc);
        }
        for (int s = 0; s <= 256; s++) /* on the way every 256th is one of the chip's units */
            CHECK(pvr_sharp_bias(full, s) == (k_tg[t].h < 480 ? -s : 0), "%s, %d: %d", k_tg[t].name, s, (int)pvr_sharp_bias(full, s));
    }
    CHECK(pvr_sharp_bias(pvr_pic_flat_bias(320, 240, 800, 480), 256) == 0, "a frame smaller than the target");
}

/* what is in force of texsharp (pvr_sharp_room), in 1/256 level */
static void check_room(void) {
    const float at30 = PVR_SHARP_PIC_MS, full = at30 - PVR_SHARP_FULL_LEFT, room = at30 - PVR_SHARP_ROOM_LEFT;
    for (int step = 0; step <= 4; step++) {
        const int want = step * PVR_SHARP_STEP;
        SharpRoom r = { want, 0.0f };
        /* a calm GPU: the wanted number for ever, however fast the pictures come and whatever the waits for short ones */
        for (int k = 0; k < 600; k++) {
            CHECK(!pvr_sharp_room(&r, want, 0, (float)(k % 24), k % 2 ? 16.7f : at30) && r.now == want, "%d, room, picture %d: %d", want, k, r.now);
            CHECK(!pvr_sharp_room(&r, want, 1, k % 2 ? PVR_SHARP_BUSY_MS : 0.0f, 16.7f) && r.now == want, "%d, loading, picture %d: %d", want, k, r.now);
        }
        /* judged against the time the picture had: 31 ms of 41 take nothing, of 35 they do */
        for (int k = 0; k < 300; k++) CHECK(!pvr_sharp_room(&r, want, 0, 31.0f, 41.0f) && r.now == want, "%d, 31 of 41 ms: %d", want, r.now);
        for (int how = 0; how < 2; how++) {
            const int less = how ? PVR_SHARP_WAIT : PVR_SHARP_DOWN;
            for (int k = 1; k <= 40; k++) { /* down to none, `less` a picture */
                const int lack = pvr_sharp_room(&r, want, how, how ? PVR_SHARP_BUSY_MS + 0.1f : k % 2 ? full + 0.1f : 31.0f, k % 2 ? at30 : 35.0f);
                CHECK(lack == 1 + how && r.now == (want > k * less ? want - k * less : 0), "%d, %d times no room: %d", want, k, r.now);
            }
            for (int k = 0; k < 300; k++) pvr_sharp_room(&r, want, 0, k % 2 ? full - 0.1f : room + 0.1f, at30);
            CHECK(r.now == 0, "%d, between the bounds nothing comes back: %d", want, r.now);
            /* back after the calm, by the time and not by the number of pictures, and gliding */
            const float pic = how ? 50.0f : 16.7f;
            float t = 0.0f;
            for (int k = 0; k < 600; k++) {
                const int before = r.now;
                pvr_sharp_room(&r, want, 0, 5.0f, pic);
                if (t < PVR_SHARP_CALM_MS) CHECK(r.now == 0, "%d, back after %.0f ms: %d", want, t, r.now);
                else CHECK(r.now == (before + PVR_SHARP_UP < want ? before + PVR_SHARP_UP : want), "%d, on the way: %d to %d", want, before, r.now);
                t += pic;
            }
            CHECK(r.now == want, "%d, all of it is back: %d", want, r.now);
            for (int k = 0; k < 300; k++) pvr_sharp_room(&r, want, 0, full - 0.1f, at30);
            CHECK(r.now == want, "%d, between the bounds nothing is lost: %d", want, r.now);
        }
        /* one picture without room starts the calm anew */
        for (int k = 0; k < 40; k++) pvr_sharp_room(&r, want, 0, 40.0f, at30);
        for (int k = 0; k < 1000; k++) pvr_sharp_room(&r, want, 0, k % 140 == 139 ? 40.0f : 5.0f, at30);
        CHECK(r.now == 0, "%d, one long picture in every 4.7 s: %d", want, r.now);
        /* a gap: a level has loaded; nobody sees a difference to the picture before */
        CHECK(!pvr_sharp_room(&r, want, 1, 40.0f, PVR_SHARP_GAP_MS + 1.0f) && r.now == want, "%d, after a gap: %d", want, r.now);
    }
    /* it comes to rest: for every work of the chip without it (`base`) and every price of the whole level up to 20 ms, once
     * down at the most, never up again, and at rest there is room or nothing in force */
    for (float base = 15.0f; base < 40.0f; base += 0.25f)
        for (float price = 0.25f; price <= 20.0f; price *= 1.3f) {
            SharpRoom r = { 256, 0.0f };
            int ups = 0, last = 0;
            for (int k = 0; k < 1500; k++) {
                const int before = r.now;
                pvr_sharp_room(&r, 256, 0, base + price * (float)before / 256.0f, at30);
                ups += r.now > before;
                if (r.now != before) last = k;
            }
            CHECK(!ups && last < 40, "%.2f ms and %.2f for a level: %d times up, the last change at picture %d", base, price, ups, last);
            CHECK(!r.now || base + price * (float)r.now / 256.0f <= full + 0.01f, "%.2f ms and %.2f for a level: rests at %d", base, price, r.now);
        }
    /* whatever comes: never faster than that, never out of range */
    SharpRoom r = { 128, 0.0f };
    u32 s = 1;
    for (int k = 0; k < 300000; k++) {
        const int before = r.now, w = (s = s * 1664525u + 1013904223u) >> 28 == 0;
        const float gpu = (float)((s = s * 1664525u + 1013904223u) >> 16) / (k / 20000 % 3 ? 2600.0f : 1500.0f);
        const float pic = 10.0f + (float)((s = s * 1664525u + 1013904223u) >> 16) / (k % 97 ? 1300.0f : 200.0f);
        const int lack = pvr_sharp_room(&r, 128, w, gpu, pic);
        CHECK(r.now >= 0 && r.now <= 128 && (pic > PVR_SHARP_GAP_MS || (r.now - before <= PVR_SHARP_UP && before - r.now <=
              (lack == 2 ? PVR_SHARP_WAIT : lack ? PVR_SHARP_DOWN : 0))), "picture %d (%.1f of %.1f ms, wait %d): %d to %d", k, gpu, pic, w, before, r.now);
    }
}

int main(void) {
    check_leftover();
    check_levels();
    check_sharp();
    check_room();
    CHECK(pvr_pic_one_depth(0.5f, 0.5f), "equal");
    CHECK(pvr_pic_one_depth(0.0f, 0.0f), "zero");
    CHECK(pvr_pic_one_depth(0.00270747743f, 0.00270747766f), "a measured Speed Highway polygon, 1 ulp apart");
    CHECK(pvr_pic_one_depth(0.00270747766f, 0.00270747743f), "the same, the other order");
    CHECK(pvr_pic_one_depth(0.0036575149f, 0.0036575154f), "1.3e-7 apart (the same texture, another frame)");
    CHECK(!pvr_pic_one_depth(0.0176202971f, 0.0176203474f), "2.9e-6 apart is not (a slight tilt)");
    CHECK(!pvr_pic_one_depth(0.0112539148f, 0.0117808077f), "a tilted picture (4.7e-2) is not");
    CHECK(!pvr_pic_one_depth(0.0167503301f, 0.0195512082f), "a 3D model is not");
    CHECK(!pvr_pic_one_depth(0.5f, 0.5f * (1.0f + 1e-4f)), "1e-4 apart is not");
    CHECK(!pvr_pic_one_depth(1.0f, -1.0f), "signs");
    CHECK(!pvr_pic_one_depth(0.0f, 1e-30f), "zero against a tiny value");
    CHECK(!pvr_pic_one_depth(NAN, 0.5f) && !pvr_pic_one_depth(0.5f, NAN) && !pvr_pic_one_depth(NAN, NAN), "NaN");
    /* the bound: k ulps of 1.0 (ulp 2^-23 above 1) */
    for (int k = 0; k <= 16; k++) {
        const float b = 1.0f + (float)k * ldexpf(1.0f, -23);
        CHECK(pvr_pic_one_depth(1.0f, b) == (k <= 8), "1.0 against %d ulps", k);
    }
    /* symmetric, and scale-free over the range the game's 1/w takes */
    unsigned s = 1;
    for (int i = 0; i < 200000; i++) {
        s = s * 1103515245u + 12345u;
        const float a = ldexpf(1.0f + (float)(s >> 9) / 8388608.0f, -(int)(s % 24));
        s = s * 1103515245u + 12345u;
        const float d = a * ((float)(s >> 8) / 16777216.0f) * 4e-6f;
        const float b = a + d;
        CHECK(pvr_pic_one_depth(a, b) == pvr_pic_one_depth(b, a), "symmetric at %g %g", a, b);
        CHECK(pvr_pic_one_depth(a, b) == pvr_pic_one_depth(a * 1024.0f, b * 1024.0f), "scale-free at %g %g", a, b);
    }
    printf("picflat_check: %d checks, %d failed\n", g_n, g_bad);
    return g_bad != 0;
}
