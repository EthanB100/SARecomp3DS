/* Check of 3D's strength lines in the source text (host only, no game data). The 3DS render code
 * (source/platform/3ds/pvr_c3d.c) cannot be compiled on the PC, and the helpers it calls are checked by
 * tests/s3d_check.c; this check holds the CALLS: that the post, the strength sample (the slider) and the
 * present use the helpers of core/video/pvr_s3d.h, and that the PC picture models (the host runner's stereo_soft.c,
 * tools/research/s3d_render.c) use the same effective pop-out, so that a PC picture is what the console shows at
 * every strength. The same for the calls of the flat pictures' rule (check_pictures; tests/picflat_check.c holds its
 * arithmetic). Each wanted line is looked for with every space, tab and line end removed (a
 * reformatting does not fail it; a changed call does).
 * usage: s3d_src_check [ROOT]   ROOT: the checkout (default: the current folder). Exit code: 1 if any check failed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#else
#include <dirent.h>
#endif

static int g_fail, g_checks;

/* the slider down costs nothing of 3D: the function's body begins with the armed test (text: the function's head, squeezed) */
static void armed_first(const char *file, const char *text, const char *head) {
    char pat[512];
    snprintf(pat, sizeof pat, "%s{if(!g_s3d_armed)return", head);
    char sq[512];
    size_t k = 0;
    for (const char *p = pat; *p && k + 1 < sizeof sq; p++)
        if (*p != ' ' && *p != '\t') sq[k++] = *p;
    sq[k] = 0;
    g_checks++;
    if (!strstr(text, sq)) {
        g_fail++;
        printf("FAIL: %s: %s does not begin with the armed test (if (!g_s3d_armed) return)\n", file, head);
    }
}

/* the file's text without spaces, tabs and line ends (malloc'd), or NULL */
static char *squeeze_file(const char *root, const char *rel) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *s = (char *)malloc((size_t)n + 1);
    if (!s) { fclose(f); return NULL; }
    size_t got = fread(s, 1, (size_t)n, f);
    fclose(f);
    size_t k = 0;
    for (size_t i = 0; i < got; i++)
        if (s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n') s[k++] = s[i];
    s[k] = 0;
    return s;
}

static void squeeze(const char *in, char *out, size_t cap) {
    size_t k = 0;
    for (; *in && k + 1 < cap; in++)
        if (*in != ' ' && *in != '\t' && *in != '\r' && *in != '\n') out[k++] = *in;
    out[k] = 0;
}

static int count(const char *text, const char *line) {
    char pat[512];
    squeeze(line, pat, sizeof pat);
    int c = 0;
    for (const char *p = text; (p = strstr(p, pat)) != NULL; p += strlen(pat)) c++;
    return c;
}

/* text without its comments and string or character literals (in place; a literal becomes ""), so that a word in a
 * comment, a log line or a #pragma's string is not taken for a call */
static void strip_comments(char *s) {
    char *o = s;
    for (const char *p = s; *p;) {
        if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n') p++;
        } else if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) p++;
            if (*p) p += 2;
        } else if (*p == '"' || *p == '\'') {
            const char q = *p++;
            while (*p && *p != q) p += p[0] == '\\' && p[1] ? 2 : 1;
            if (*p) p++;
            *o++ = q, *o++ = q;
        } else *o++ = *p++;
    }
    *o = 0;
}

/* the file holds the line exactly want times (want -1: at least once) */
static void need(const char *file, const char *text, const char *line, int want, const char *why) {
    int c = count(text, line);
    g_checks++;
    if (want < 0 ? c < 1 : c != want) {
        g_fail++;
        printf("FAIL: %s: \"%s\" found %d times, wanted %s%d: %s\n", file, line, c, want < 0 ? "at least " : "",
               want < 0 ? 1 : want, why);
    }
}

/* ---- the wiring of the one program's decisions, over the comment-free source ---- */
/* The body of the function whose squeezed head is head (from its "{" to the matching "}"), malloc'd, or NULL. */
static char *body_of(const char *text, const char *head) {
    char sq[512];
    squeeze(head, sq, sizeof sq);
    const char *h = strstr(text, sq);
    if (!h) return NULL;
    const char *b = strchr(h + strlen(sq) - 1, '{');
    if (!b) return NULL;
    int depth = 0;
    const char *e = b;
    for (; *e; e++) {
        if (*e == '{') depth++;
        else if (*e == '}' && --depth == 0) break;
    }
    if (!*e) return NULL;
    char *r = (char *)malloc((size_t)(e - b) + 2);
    if (!r) return NULL;
    memcpy(r, b, (size_t)(e - b) + 1);
    r[e - b + 1] = 0;
    return r;
}

/* The whole body of the function with this head, as wanted (both squeezed; the text without comments): any change of
 * a pinned body fails (a rule held as a whole, not by a line of it) */
static void need_body(const char *file, const char *text, const char *head, const char *want, const char *why) {
    char *b = body_of(text, head);
    char w[2048];
    squeeze(want, w, sizeof w);
    g_checks++;
    if (!b || strcmp(b, w)) {
        g_fail++;
        printf("FAIL: %s: the body of %s is not the pinned one: %s\n  found:  %s\n  wanted: %s\n", file, head, why,
               b ? b : "(none)", w);
    }
    free(b);
}

/* the body of the function with this head (with its "{" where the file also declares it) holds these lines, one after the
 * other */
static void need_order(const char *file, const char *text, const char *head, const char *const *line, int n, const char *why) {
    char *b = body_of(text, head);
    const char *p = b;
    int i = 0;
    for (; p && i < n; i++) {
        char pat[512];
        squeeze(line[i], pat, sizeof pat);
        p = strstr(p, pat);
        if (!p) break;
        p += strlen(pat);
    }
    g_checks++;
    if (!p) {
        g_fail++;
        printf("FAIL: %s: %s does not have \"%s\" at its place: %s\n", file, head, b ? line[i] : "(the function)", why);
    }
    free(b);
}

/* how often text assigns to name ("name=" not followed by "="; squeezed text) */
static int assigns(const char *text, const char *name) {
    char pat[128];
    snprintf(pat, sizeof pat, "%s=", name);
    int c = 0;
    for (const char *p = text; (p = strstr(p, pat)) != NULL; p += strlen(pat))
        if (p[strlen(pat)] != '=' && (p == text || (p[-1] != '.' && p[-1] != '_' && p[-1] != '>'))) c++;
    return c;
}

/* every .c and .h file under root/rel (not the generated source/recomp*), comment-free and squeezed: calls of
 * libctru's display-mode functions, and of the one setter, counted */
static int g_mode_calls, g_setter_calls, g_files;
static void scan_text(char *t) {
    static const char *const fns[] = {"gfxSet3D(", "gfxSetWide(", "gfxSetMode("};
    for (int i = 0; i < 3; i++) g_mode_calls += count(t, fns[i]);
    g_setter_calls += count(t, "pvr_c3d_top_mode(") - count(t, "voidpvr_c3d_top_mode(intm)");
}
static void scan_file(const char *root, const char *rel) {
    size_t n = strlen(rel);
    if (n < 2 || (strcmp(rel + n - 2, ".c") && strcmp(rel + n - 2, ".h"))) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *s = (char *)malloc((size_t)len + 1);
    if (!s) { fclose(f); return; }
    s[fread(s, 1, (size_t)len, f)] = 0;
    fclose(f);
    strip_comments(s);
    size_t k = 0;
    for (size_t i = 0; s[i]; i++)
        if (s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n') s[k++] = s[i];
    s[k] = 0;
    scan_text(s);
    g_files++;
    free(s);
}
static void scan_dir(const char *root, const char *rel) {
    if (!strncmp(rel, "source/recomp", 13)) return; /* generated code (and the PC's ignored copies) */
    char sub[1024];
#ifdef _WIN32
    char pat[1100];
    snprintf(pat, sizeof pat, "%s/%s/*", root, rel);
    struct _finddata_t d;
    intptr_t h = _findfirst(pat, &d);
    if (h == -1) return;
    do {
        if (!strcmp(d.name, ".") || !strcmp(d.name, "..")) continue;
        snprintf(sub, sizeof sub, "%s/%s", rel, d.name);
        if (d.attrib & _A_SUBDIR) scan_dir(root, sub);
        else scan_file(root, sub);
    } while (_findnext(h, &d) == 0);
    _findclose(h);
#else
    char path[1100];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    DIR *dir = opendir(path);
    if (!dir) return;
    struct dirent *e;
    while ((e = readdir(dir)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(sub, sizeof sub, "%s/%s", rel, e->d_name);
        char full[1200];
        snprintf(full, sizeof full, "%s/%s", root, sub);
        DIR *t = opendir(full);
        if (t) { closedir(t); scan_dir(root, sub); }
        else scan_file(root, sub);
    }
    closedir(dir);
#endif
}

/* the file without comments and literals, squeezed (malloc'd), or NULL */
static char *stripped_file(const char *root, const char *rel) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *t = (char *)malloc((size_t)n + 1);
    if (!t) { fclose(f); return NULL; }
    t[fread(t, 1, (size_t)n, f)] = 0;
    fclose(f);
    strip_comments(t);
    size_t k = 0;
    for (size_t i = 0; t[i]; i++)
        if (t[i] != ' ' && t[i] != '\t' && t[i] != '\r' && t[i] != '\n') t[k++] = t[i];
    t[k] = 0;
    return t;
}

/* The screen's mode, the target and its scale go with each picture (s3d_plan.h s3d_show; tests/s3d_plan_check.c holds
 * the rule and a model of the screen): t is pvr_c3d.c's text, without comments and literals. */
static void check_modes(const char *c3d, const char *t) {
    /* the byte is written where the rule allows: with a top picture inside its frame (the present, the picture taken back
     * from 3D) or, for one drawn before its turn, before its copies when it is shown; for the console after an empty
     * frame, at init with both buffers black, at the exit */
    need_body(c3d, t, "static void top_pic_mode(int mode, const char *why)",
              "{ if (!g_s3d_armed) return; int *const last = top_back_pic(); "
              "if (s3d_lcd_wait(*last, mode) && gspIsPresentPending(GSP_SCREEN_TOP)) { const u64 t0 = svcGetSystemTick(); "
              "S3X_ADD(lcdwait); while (gspIsPresentPending(GSP_SCREEN_TOP) && (svcGetSystemTick() - t0) / TICKS_PER_MS < "
              "LCD_WAIT_MS) svcSleepThread(250000); g_c3d_wait_ticks += svcGetSystemTick() - t0; } *last = mode; "
              "top_mode_change(mode, why); }",
              "a picture's mode: the wait for a buffer of the other width still read, the record, the byte");
    need(c3d, t, "#define LCD_WAIT_MS 50.0 static void top_pic_mode(", 1, "the wait may last a whole vertical blank (17 ms)");
    need_body(c3d, t, "static int *top_back_pic(void)",
              "{ const u8 *fb = (const u8 *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL); "
              "const int i = !g_fb_pic[0].fb || g_fb_pic[0].fb == fb ? 0 : 1; if (g_fb_pic[i].fb != fb) { "
              "g_fb_pic[i].fb = fb; g_fb_pic[i].mode = g_top800 ? TOP_MODE_WIDE : TOP_MODE_PLAIN; } return &g_fb_pic[i].mode; }",
              "the record of the two buffers");
    need_body(c3d, t, "void pvr_c3d_stereo_off(void)",
              "{ if (!g_s3d_armed) return; gpu_frame_begin(); gpu_idle(); "
              "top_mode_change(s3d_still_mode(*top_back_pic()), \"\"); "
              "gpu_frame_end(g_c3d_frameend_flush ? GX_CMDLIST_FLUSH : 0); g_s3d_pair_shown = 0; g_shown_fb_r = NULL; "
              "g_s3d_lcd = 0; }",
              "the console: the last picture presented first, then the mode of the buffer that its swap shows");
    need_body(c3d, t, "static void top_fb_lost(void)", "{ if (!g_s3d_armed) return; if (g_top800) top_fb_black(1); }",
              "a buffer nobody knows goes black, in the frame just begun");
    need(c3d, t, "if (kicked) top_fb_lost();", 1, "after the GPU wait's recovery");
    need_body(c3d, t, "static void top_fb_black(int in_frame)",
              "{ const u32 bytes = 240u * 800u * gspGetBytesPerPixel(gfxGetScreenFormat(GFX_TOP)); "
              "u8 *fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL); if (fbvram_is(fb)) { if (in_frame) "
              "C3D_SyncMemoryFill((u32 *)fb, 0, (u32 *)(fb + bytes), GX_FILL_TRIGGER | GX_FILL_32BIT_DEPTH, NULL, 0, NULL, 0); "
              "return; } memset(fb, 0, bytes); GSPGPU_FlushDataCache(fb, bytes); }",
              "black over all 800 columns, in video memory by the chip and in a frame only");
    need_body(c3d, t, "static void top800_mode_on(void)",
              "{ for (int db = 1; db >= 0; db--) { gfxSetDoubleBuffering(GFX_TOP, db); top_fb_black(0); } "
              "gfxSetDoubleBuffering(GFX_TOP, true); pvr_c3d_top_mode(TOP_MODE_WIDE); }",
              "the start at 800 dots: both buffers black, then the mode");
    need(c3d, t, "top_mode_change(", 3, "top_mode_change: defined, a picture's call, the console's");
    need(c3d, t, "top_pic_mode(", 4, "top_pic_mode: defined, the present's call, the call for a picture drawn before its turn when it "
         "is shown, the call for a picture taken back from 3D");
    /* ... inside the frame: after its C3D_FrameBegin and before its C3D_FrameEnd */
    static const char *const fr[][2] = {
        {"static int present_draw(int use_fb, int fresh, int unpair_held, int early) {", "gpu_frame_begin();"},
        {"static int present_bottom_only(int capture) {", "C3D_FrameBegin(C3D_FRAME_NONBLOCK)"}};
    for (int i = 0; i < 2; i++) {
        char *b = body_of(t, fr[i][0]);
        const char *x = b ? strstr(b, fr[i][1]) : NULL, *m = b ? strstr(b, "top_pic_mode(") : NULL;
        const char *e = b ? strstr(b, "gpu_frame_end(") : NULL;
        g_checks++;
        if (!x || !m || !e || m < x || e < m || count(b, "gpu_frame_end(") != 1) {
            g_fail++;
            printf("FAIL: %s: %s does not set the mode between the frame's begin and its one end\n", c3d, fr[i][0]);
        }
        free(b);
    }
    /* what each picture is shown as: asked once, for the picture about to be drawn, and used for all of it */
    need_body(c3d, t, "static inline S3dTop top_kinds(void)",
              "{ const S3dTop t = {g_ssaa, g_top800, g_target_eye != NULL, g_s3d_armed}; return t; }", "what this start has");
    need(c3d, t, "const S3dTop top = top_kinds(); const S3dShow w = s3d_show(&top, use_fb, g_s3d_job, px > 0.0f); "
         "const int in3d = pair || (g_top800 && w.mode == TOP_MODE_3D); "
         "C3D_RenderTarget *target = w.on_eye ? g_target_eye : g_target; S3dScale sc = w.sc;", 1,
         "the present's target, scale and mode, and whether it is taken back when the slider goes down");
    need(c3d, t, "if (g_ab.knob == AB_SSAA_OFF && target == g_target) { target = g_target_lo; sc = s3d_scale(0, g_top800, 0); }",
         1, "the knob's target instead of the flat one, with its own scale");
    /* the link comes after the gpu_ab knob's choice of target and before the frame's
     * command hash, so the target drawn is the target linked (the knob's B windows included); the mode beside it */
    need(c3d, t, "if (g_ab.knob == AB_CLEAR_ALL) clear_bits = C3D_CLEAR_ALL; #endif const TopPic pic = {w.mode, "
         "pair ? \"\" : use_fb ? \"\" : !g_s3d_job ? \"\" : w.mode == TOP_MODE_3D ? \"\" : \"\", (u8)pair, (u8)in3d, (u8)hud, "
         "(u8)use_fb}; top_left_link(target); if (!early) top_pic_mode(pic.mode, pic.why); TOPCMD_BEGIN();", 1,
         "the present's link and mode after the knob's target and before the command hash; a picture drawn before its turn "
         "leaves the mode alone");
    /* a picture drawn before its turn (tests/early_pic_check.c runs these functions): nothing of it is copied by the frame
     * that drew it, and the mode is set when it is shown, before its copies */
    need_body(c3d, t, "static void early_hold(C3D_RenderTarget *target, const TopPic *p)",
              "{ g_early.pic = *p; g_early.left = target; g_early.right = p->pair ? g_target_r : NULL; target->used = false; "
              "if (g_early.right) g_early.right->used = false; g_early.bottom = bottom_c3d_hold(); g_early.lost = 0; "
              "g_early.on = 1; }", "a picture drawn before its turn: its targets are not copied at the frame's end");
    need(c3d, t, "if (early) early_hold(target, &pic); else { top_shown(&pic); g_frame_t0 = g_in_flip ? g_flip_t0 : 0; } "
         "gpu_frame_end(", 1, "... decided right before the frame's end");
    need(c3d, t, "top_pic_mode(p->mode, p->why); if (LIKELY(!own)) { top_shown(p); early_copy(g_c3dq, g_early.left, g_early.right, "
         "g_early.bottom, t0);", 1, "... and its mode when it is shown, before its copies");
    need(c3d, t, "C3D_SetScissor(GPU_SCISSOR_NORMAL, 0, g_top_x0 * sc.sx, 240 * sc.sy, (g_top_x0 + g_top_w) * sc.sx);", 1,
         "the present's scissor in the target's pixels");
    need(c3d, t, "if (UNLIKELY(in3d)) { g_s3e.shown_renders = g_renders; g_s3d_shown_verts = g_frame_verts; "
         "g_s3d_touched = vert_deferred(g_frame_verts); }", 1, "a picture in 3D remembered for the redraw");
    need(c3d, t, "if (!in3d) g_s3d_shown_verts = NULL;", 1, "... else there is nothing to take back");
    need(c3d, t, "g_last_fb_path = p->use_fb; g_s3d_pair_shown = p->in3d;", 1, "... and that it is on the screen, once it is shown");
    /* the slider down with a render held for the game's flip: that render is shown at once, with one eye */
    need(c3d, t, "int unpair_held = 0; if (UNLIKELY(g_s3d_pair_shown) && g_pending && !fresh && !use_fb && g_cfg.stereo_redraw && "
         "!(s3d_sample() > 0.0f)) { fresh = 1; unpair_held = 1; }", 1, "the held render shown when the slider goes down");
    /* the picture taken back from 3D when the slider goes down while nothing new is rendered */
    need(c3d, t, "const int again = g_cfg.stereo_redraw && g_renders == g_s3e.shown_renders && !g_pending && !g_rj_open && "
         "g_frame_verts == g_s3d_shown_verts && !g_s3d_touched && g_nbatches > 1;", 1, "whether it can be drawn again");
    need(c3d, t, "const S3dShow w = again ? s3d_show(&top, 0, 1, 0) : s3d_show_left(&top); "
         "C3D_RenderTarget *const target = w.on_eye ? g_target_eye : g_target; top_left_link(target); "
         "top_pic_mode(w.mode, again ? \"\" : \"\"); if (again) { TOPCMD_BEGIN(); "
         "C3D_RenderTargetClear(target, (C3D_ClearBits)PVR_CLEAR_BITS, 0x000000FFu, 0); C3D_FrameDrawOn(target); "
         "C3D_SetScissor(GPU_SCISSOR_NORMAL, 0, g_top_x0 * w.sc.sx, 240 * w.sc.sy, (g_top_x0 + g_top_w) * w.sc.sx);", 1,
         "its target, link, mode and scissor");
    /* it is drawn from its own buffers (the present flipped them) and is in flight again */
    need(c3d, t, "g_build ^= 1; draw_frame_flat(); TOPCMD_END(); g_build ^= 1; g_flight_verts = g_frame_verts;", 1,
         "the picture taken back: its own buffers, in flight again");
    need(c3d, t, "} else C3D_FrameDrawOn(target);", 1, "the left eye's picture kept: its target presented again");
    need(c3d, t, "if (unpair) { g_s3d_pair_shown = 0; g_shown_fb_r = NULL; s3d_log_state(0.0f); }", 1,
         "a picture taken back is no picture in 3D any more");
    need(c3d, t, "s3d_show(", 2, "s3d_show asked at the present and for the picture taken back");
    need(c3d, t, "C3D_SetScissor(", 3, "three scissors: the pair's, the present's, the picture taken back");
    /* the screenshots take the width of the picture that was shown */
    need(c3d, t, "g_shown_dots = p->mode == TOP_MODE_WIDE ? 2 : 1;", 1, "the shown picture's dots");
    need(c3d, t, "g_shown_dots = w.mode == TOP_MODE_WIDE ? 2 : 1;", 1, "... and those of the picture taken back");
    need(c3d, t, "g_shot_dots = g_shown_dots; shot_write(fb, bmp, g_shot_dots);", 1, "the shot at the shown picture's width");
    need(c3d, t, "shot_write(g_shown_fb_r, shot_bmp_r(), 1);", 1, "a right eye is 400 dots");
    need(c3d, t, "*size = shot_bytes(g_shot_dots);", 1, "the shot's own size");
    need(c3d, t, "g_shot_buf = (u8 *)malloc(shot_bytes(g_top800 ? 2 : 1));", 1, "room for the largest shot of the start");
    /* the targets: made at the start only, and what a start has never changes while the game runs */
    need(c3d, t, "C3D_RenderTargetCreate(", 6, "the top screen's targets: three flat ones, the two eyes, the knob's");
    /* how wide the flat pictures are: s3d_plan.h s3d_top800 decides, from what this start found and the config's line */
    need(c3d, t, "const S3dTop800In in = {R_SUCCEEDED(g_sys_model_rc) && g_sys_model != 0xFF, g_sys_model, g_is_new3ds, "
         "g_is_emu, HWTEST, g_cfg.top800}; const int rule = s3d_top800(&in), want = s3d_top800_on(rule); "
         "const char *why = s3d_top800_name(rule); g_top800 = 0;", 1, "the 800 dots from the one decision, each input as it must be read");
    need(c3d, t, "g_cfg.top800", 2, "the config's line read by that decision and named in the log, nowhere else");
    need(c3d, t, "(unsigned long)g_sys_model_rc, why,", 1, "the log names the rule that decided");
    need(c3d, t, "g_top800 = want && g_target != NULL;", 1, "800 dots only with their target");
    /* what each flat target is and how it reaches the screen's 240 rows: 800 columns averaged down the rows only */
    need(c3d, t, "if (ssaa) { g_target = C3D_RenderTargetCreate(480, 800,", 1, "the supersampled flat target's size");
    need(c3d, t, "if (want && !g_target) { g_target = C3D_RenderTargetCreate(240, 800,", 1, "the 800-dot flat target's size");
    need(c3d, t, "if (!g_target) g_target = C3D_RenderTargetCreate(240, 400,", 1, "the 400-dot flat target's size");
    need(c3d, t, "#define DISPLAY_TRANSFER_FLAGS DISPLAY_TRANSFER_FLAGS_SCALE(GX_TRANSFER_SCALE_NO)", 1, "a plain copy");
    need(c3d, t, "#define DISPLAY_TRANSFER_FLAGS_SSAA DISPLAY_TRANSFER_FLAGS_SCALE(GX_TRANSFER_SCALE_XY)", 1, "2x2 to one");
    need(c3d, t, "#define DISPLAY_TRANSFER_FLAGS_SSAA_X DISPLAY_TRANSFER_FLAGS_SCALE(GX_TRANSFER_SCALE_X)", 1, "two rows to one");
    need_body(c3d, t, "static u32 top_transfer_flags(void)",
              "{ return g_ssaa ? (g_top800 ? DISPLAY_TRANSFER_FLAGS_SSAA_X : DISPLAY_TRANSFER_FLAGS_SSAA) : "
              "DISPLAY_TRANSFER_FLAGS; }", "the flat target's transfer goes with its size");
    g_checks++;
    if (assigns(t, "g_top800") != 3 || assigns(t, "g_ssaa") != 1) {
        g_fail++;
        printf("FAIL: %s: g_top800 is assigned %d times, g_ssaa %d, wanted 3 (the start's two, the exit's) and 1\n", c3d,
               assigns(t, "g_top800"), assigns(t, "g_ssaa"));
    }
    /* the strength: none unarmed, after a stop of the guard or in a level without 3D (Sky Chase); then the test key, the
     * forced one or the slider's, each through the hold at the bottom end */
    char *sm = body_of(t, "static float s3d_sample(void) {"); /* with its brace: it is declared before */
    need(c3d, sm ? sm : "", "{ if (!g_s3d_armed) return 0.0f; S3X_ADD(sample); g_s3d_ask = 0.0f; float sl = osGet3DSliderState(); "
         "if (!(sl >= 0.0f)) sl = 0.0f; if (sl > 1.0f) sl = 1.0f; g_s3d_slider = sl; if (g_s3d_state != S3D_OK) return 0.0f;", 1,
         "no 3D goes on after the guard's stop");
    free(sm);
    need_body(c3d, t, "static float s3d_held(float px)",
              "{ if (!g_top800) return px; if (s3d_dwell(&g_s3d_dwell, px > 0.0f, (unsigned)(u64)(svcGetSystemTick() / "
              "TICKS_PER_MS))) return px; if (px > 0.0f) S3X_ADD(dwell); return 0.0f; }",
              "the hold at the slider's bottom end, at 800 dots only");
    need(c3d, t, "if (s3d_flat_here()) return s3d_held(pvr_s3d_filter(&g_s3d_filter, 0.0f, g_s3d_full.now)); if (g_cfg.top_switch > 0 ||", 1,
         "a level without 3D: strength 0, before every way to have one");
    need_body(c3d, t, "static int s3d_flat_here(void)",
              "{ return pvr_s3d_flat_place(sa_rd32(SA_V_GAMEMODE), sa_rd16(SA_V_LEVEL)); }", "the level asked of the game");
    need(c3d, t, "if (g_cfg.top_switch > 0 || (g_cfg.stereo_force > 0 && (g_is_emu || sl > 0.1f))) { "
         "g_s3d_ask = g_cfg.stereo_force > 0 ? (float)g_cfg.stereo_force : PVR_S3D_S_MAX; "
         "if (g_cfg.top_switch > 0) return (g_renders / (u32)g_cfg.top_switch) & 1u ? s3d_full_px() : 0.0f; "
         "return s3d_held(s3d_full_px()); }", 1,
         "the test keys' strengths");
    need(c3d, t, "return s3d_held(pvr_s3d_filter(&g_s3d_filter, g_s3d_ask, g_s3d_full.now));", 1, "the slider's strength");
    need(c3d, t, "s3d_held(", 4, "s3d_held: defined, a level without 3D, the forced strength's call, the slider's");
}

static void check_wiring(const char *root) {
    const char *c3d = "source/platform/3ds/pvr_c3d.c", *wm = "source/platform/3ds/warpmenu.c";
    /* t, ws: without comments and literals; w: the warp menu's text with its literals (squeezed) */
    char *t = stripped_file(root, c3d), *w = squeeze_file(root, wm), *ws = stripped_file(root, wm);
    if (!t || !w || !ws) {
        g_checks++, g_fail++;
        printf("FAIL: cannot read %s or %s\n", c3d, wm);
        free(t), free(w), free(ws);
        return;
    }
    /* 1. libctru's display mode: four calls in all of source/, all inside the one setter's body; the setter called from
     *    exactly the four places that may (800 dots at init, a change with a picture or for the console, and the exit's
     *    two: a pair's last swap in 2D, plain once the last picture was presented) */
    g_mode_calls = g_setter_calls = g_files = 0;
    scan_dir(root, "source");
    char *set = body_of(t, "void pvr_c3d_top_mode(int m)");
    int in_set = set ? count(set, "gfxSet3D(") + count(set, "gfxSetWide(") + count(set, "gfxSetMode(") : -1;
    g_checks++;
    if (g_files < 50 || in_set != 4 || g_mode_calls != 4) {
        g_fail++;
        printf("FAIL: libctru's display-mode calls: %d in source/ (%d files), %d inside pvr_c3d_top_mode: wanted 4, all "
               "inside the one setter\n", g_mode_calls, g_files, in_set);
    }
    g_checks++;
    if (g_setter_calls != 4) {
        g_fail++;
        printf("FAIL: pvr_c3d_top_mode is called %d times in source/, wanted 4 (the lines below)\n", g_setter_calls);
    }
    need(c3d, t, "pvr_c3d_top_mode(TOP_MODE_WIDE);", 1, "800 dots: once, at init");
    need(c3d, t, "if (mode == from) return; pvr_c3d_top_mode(mode);", 1, "after the start: only where the mode changes");
    need(c3d, t, "if (g_top_mode == TOP_MODE_3D) pvr_c3d_top_mode(TOP_MODE_PLAIN);", 1, "the exit: a pair's last swap in 2D");
    need(c3d, t, "C3D_Fini(); pvr_c3d_top_mode(TOP_MODE_PLAIN);", 1, "plain at the exit, the last picture presented");
    check_modes(c3d, t);
    /* the text console: opened at the start, before the renderer, and at the end only after the screen's mode was made
     * right for the picture its swap shows (pvr_c3d_stereo_off) */
    const char *mc = "source/platform/3ds/main.c";
    char *mt = stripped_file(root, mc);
    need_body(mc, mt ? mt : "", "static void console_restore(void)",
              "{ pvr_c3d_early_undo(); pvr_c3d_stereo_off(); if (g_con_mode == CON_HUD) pvr_c3d_release_bottom_screen(); "
              "console_open(); g_con_mode = CON_BOOT; }", "the console opened again only after the mode's care");
    need(mc, mt ? mt : "", "consoleInit(", 1, "libctru's console opened at one place (console_open)");
    need(mc, mt ? mt : "", "console_open()", 3, "console_open: at the start, there again when the hardware test's run file "
         "moved the top buffers, and in console_restore");
    need(mc, mt ? mt : "", "fbvram_gfx_init(); console_open();", 2, "the screens made before each of the start's two");
    free(mt);
    /* top buffers in video memory are black before libctru has the first of them, as top_fb_black leaves them alone at init */
    const char *fc = "source/platform/3ds/fbvram.c";
    char *ft = stripped_file(root, fc);
    need(fc, ft ? ft : "", "fbv_black(); } return g_fbv[g_fbv_given++];", 1, "both made black, then given out");
    need(fc, ft ? ft : "", "for (int i = 0; i < 2; i++) { u32 *a = (u32 *)g_fbv[i];", 1, "one fill for each of the two buffers");
    need(fc, ft ? ft : "", "GX_MemoryFill(a, 0, a + FB_TOP_BYTES / 4u, GX_FILL_TRIGGER | GX_FILL_32BIT_DEPTH, NULL, 0, NULL, 0);",
         1, "the chip's fill covers the whole buffer");
    free(ft);
    /* 2. the start's decision: each input assigned once, from the place it must come from; the guard's file read only
     *    when the decision asks for it; 3D made only on yes */
    char *arm = body_of(t, "static void s3d_arm(void)");
    const char *a = arm ? arm : "";
    static const char *const ins[][2] = {
        {"in.model_read", "in.model_read = R_SUCCEEDED(g_sys_model_rc) && g_sys_model != 0xFF;"},
        {"in.model", "in.model = g_sys_model;"},
        {"in.ssaa", "in.ssaa = g_ssaa;"},
        {"in.ssaa3d", "in.ssaa3d = g_cfg.ssaa3d;"},
        {"in.raw_cmds", "in.raw_cmds = PVR_RAW_CMDS;"},
        {"in.stereo", "in.stereo = g_cfg.stereo;"},
        {"in.force", "in.force = g_cfg.stereo_force > 0;"},
    };
    for (size_t i = 0; i < sizeof ins / sizeof *ins; i++) {
        need(c3d, a, ins[i][1], 1, "the decision's input as it must be read");
        g_checks++;
        if (assigns(a, ins[i][0]) != 1) {
            g_fail++;
            printf("FAIL: %s: %s is assigned %d times in s3d_arm, wanted once\n", c3d, ins[i][0], assigns(a, ins[i][0]));
        }
    }
    need(c3d, a, "in.guard = S3D_GUARD_UNREAD; int p = s3d_plan(&in); const char *bad = NULL; "
         "if (p == S3D_PLAN_ASK_GUARD) { bad = s3d_make(); if (!bad) { s3d_guard_start();", 1,
         "the guard's file is read only when the decision asks, and only after everything arming needs was made");
    need(c3d, t, "s3d_make()", 1, "what arming needs is made at one place (before the guard)");
    need(c3d, a, "s3d_unmake(bad ? S3D_NO_TARGET : st[p]);", 1, "on any no, nothing of 3D is left made");
    /* a failed s3d_make is remembered, and the texts' rule (pvr_c3d_console_3d,
     * pinned whole below) then speaks of no slider */
    need(c3d, a, "s3d_unmake(bad ? S3D_NO_TARGET : st[p]); g_s3d_make_failed = bad != NULL;", 1,
         "a failed make remembered for the help texts");
    need(c3d, t, "g_s3d_make_failed =", 1, "the failed make set at one place (the start's decision)");
    /* the name pinned to exactly its uses (the declaration, the one
     * assignment, the one read), so a ++, -- or compound assignment anywhere else fails too */
    need(c3d, t, "g_s3d_make_failed", 3, "the failed make: declared, set at one place, read at one place");
    /* the take-back, whole: every part freed and its pointer cleared, so nothing of 3D is left made or
     * pointed at (the gpu_ab knob takes g_target_eye for its plain target; the entries line reads it) */
    need_body(c3d, t, "static void s3d_unmake(int state)",
              "{ if (g_target_r) C3D_RenderTargetDelete(g_target_r); if (g_target_eye) C3D_RenderTargetDelete(g_target_eye); "
              "g_target_r = g_target_eye = NULL; if (g_prog3d_init) shaderProgramFree(&g_prog3d); g_prog3d_init = 0; "
              "if (g_dvlb3d) DVLB_Free(g_dvlb3d); g_dvlb3d = NULL; free(g_s3d_cls); g_s3d_cls = NULL; g_s3d_armed = 0; "
              "g_s3d_state = state; }",
              "the take-back frees and clears every part");
    char *unm = body_of(t, "static void s3d_unmake(int state)");
    need(c3d, unm ? unm : "", "if (g_prog3d_init) shaderProgramFree(&g_prog3d);", 1, "the 3D program freed on its bad path");
    need(c3d, unm ? unm : "", "if (g_dvlb3d) DVLB_Free(g_dvlb3d);", 1, "the 3D program's file freed on its bad path");
    need(c3d, unm ? unm : "", "if (g_target_eye) C3D_RenderTargetDelete(g_target_eye);", 1, "the plain eye freed");
    need(c3d, unm ? unm : "", "if (g_target_r) C3D_RenderTargetDelete(g_target_r);", 1, "the right eye freed");
    need(c3d, unm ? unm : "", "g_s3d_armed = 0;", 1, "not armed after the take-back");
    free(unm);
    char *mk = body_of(t, "static const char *s3d_make(void)");
    need(c3d, mk ? mk : "", "if (s3d_need_eye(g_ssaa, g_top800) && !(g_target_eye = C3D_RenderTargetCreate(240, 400,", 1,
         "the plain eye made beside a flat target that is no plain one");
    need(c3d, mk ? mk : "", "g_dvlb3d = DVLB_ParseFile(", 1, "the 3D program made with the rest, before the guard");
    free(mk);
    /* s3d_arm after the 2D program's uniforms (the 3D program's are checked against them) */
    char *ini = body_of(t, "int pvr_c3d_init(void)");
    const char *iu = ini ? strstr(ini, "g_unif_fogt<0") : NULL, *ia = ini ? strstr(ini, "s3d_arm();") : NULL;
    g_checks++;
    if (!iu || !ia || ia < iu) {
        g_fail++;
        printf("FAIL: %s: s3d_arm is not called after the 2D program's uniforms are found\n", c3d);
    }
    free(ini);
    need(c3d, t, "s3d_guard_start();", 1, "the guard's file read at one place");
    need(c3d, a, "if (p == S3D_PLAN_YES) {", 1, "3D armed only on yes");
    need(c3d, a, "S3D_PLAN_SSAA", 0, "no arming on a no");
    need(c3d, t, "g_target_r = C3D_RenderTargetCreate(", 1, "the right eye's target made at one place");
    need(c3d, t, "g_target_eye = C3D_RenderTargetCreate(", 1, "the plain eye made at one place");
    char *yes = strstr(a, "if(p==S3D_PLAN_YES){");
    need(c3d, yes ? yes : "", "C3D_RenderTargetSetOutput(g_target_r, GFX_TOP, GFX_RIGHT, DISPLAY_TRANSFER_FLAGS);", 1,
         "the right eye linked only on yes");
    need(c3d, t, "g_s3d_armed = 1;", 1, "armed at one place");
    need(c3d, yes ? yes : "", "g_s3d_armed = 1;", 1, "armed only on yes");
    /* 3. the texts: the 2DS rule of the player's texts is s3d_model_3d of the model read, and the texts that name 3D
     *    or the slider are reached only through it (the help) or through a guard that was read (the notice page) */
    /* the texts' rule is the decision's (s3d_can3d); a stop of the guard counts whether this
     * start read the file (its session state) or not (the next start's boot of the file as it is, read only, and only
     * where the rest says yes: never on a 2DS or an unread model) */
    need_body(c3d, t, "int pvr_c3d_console_3d(void)",
              "{ const int mr = R_SUCCEEDED(g_sys_model_rc) && g_sys_model != 0xFF; if (g_s3d_make_failed || !s3d_can3d(mr, g_sys_model, "
              "PVR_RAW_CMDS, g_cfg.stereo, g_cfg.stereo_force > 0, 0)) return 0; const int stop = g_s3d_guard_read ? "
              "g_s3d_state == S3D_STOPPED && s3d_guard_stop_lasts(&g_s3e.guard) : s3d_guard_peek_stops(); return "
              "s3d_can3d(mr, g_sys_model, PVR_RAW_CMDS, g_cfg.stereo, g_cfg.stereo_force > 0, stop); }",
              "the texts' rule");
    char *pk = body_of(t, "static int s3d_guard_peek_stops(void)");
    need(c3d, pk ? pk : "", "stops = s3d_guard_boot_stops(g_build_id, found, found == 1 ? &f : NULL, g_cfg.stereo_retry, "
         "g_cfg.stereo_drill);", 1, "the peek answers as the next start's boot");
    need(c3d, pk ? pk : "", "if (done) return stops; done = 1;", 1, "the file read once a start");
    need(c3d, pk ? pk : "", "s3d_guard_do(", 0, "the peek writes nothing");
    need(c3d, pk ? pk : "", "s3d_sd_write(", 0, "the peek writes nothing");
    need(c3d, pk ? pk : "", "s3d_sd_delete(", 0, "the peek writes nothing");
    need(c3d, pk ? pk : "", "s3d_guard_boot(", 0, "the peek changes no session state");
    free(pk);
    need(c3d, t, "s3d_guard_peek_stops()", 1, "the peek asked only by the texts' rule");
    need(c3d, t, "static void s3d_guard_start(void) { g_s3d_guard_read = 1;", 1, "a start that reads the file says so");
    g_checks++;
    if (assigns(t, "g_s3d_guard_read") != 1) {
        g_fail++;
        printf("FAIL: %s: g_s3d_guard_read is assigned %d times, wanted once (s3d_guard_start)\n", c3d,
               assigns(t, "g_s3d_guard_read"));
    }
    need(c3d, t, "int pvr_c3d_ssaa3d(void) { return g_cfg.ssaa3d; }", 1, "the texts read the decision's ssaa3d");
    /* the release default of ssaa3d is one constant, 1 (3D beside supersampling) */
    char *hs = stripped_file(root, "source/platform/3ds/hwsys.c");
    need("source/platform/3ds/hwsys.c", hs ? hs : "", "g_cfg.ssaa3d = 1;", 1, "ssaa3d's default: 1");
    need("source/platform/3ds/hwsys.c", hs ? hs : "", "if (!strcmp(v, \"0\") || !strcmp(v, \"1\")) g_cfg.ssaa3d = x;", 0,
         "(in the stripped text the literals are empty)");
    need("source/platform/3ds/hwsys.c", hs ? hs : "", "g_cfg.ssaa3d =", 2, "ssaa3d: the default and the key's parse only");
    /* top800: no line is -1, and s3d_plan.h s3d_top800 decides (tests/s3d_plan_check.c); what it asks of the console: an
     * emulator answers this call with success and its own number, a console with an error or Luma3DS's code */
    need("source/platform/3ds/hwsys.c", hs ? hs : "", "g_cfg.top800 = -1;", 1, "top800 without a line: the decision's own rule");
    need("source/platform/3ds/hwsys.c", hs ? hs : "", "g_cfg.top800 =", 2, "top800: the default and the key's parse only");
    need("source/platform/3ds/hwsys.c", hs ? hs : "", "g_env_rc = svcGetSystemInfo(&g_env_out, 0x20000, 0); g_is_luma = g_env_rc == 1; "
         "g_is_emu = g_env_rc == 0 && g_env_out != 0;", 1, "how an emulator is told from a console");
    need("source/platform/3ds/hwsys.c", hs ? hs : "", "g_is_emu =", 1, "... and only there");
    /* top_switch (the pictures' kind changed by itself) is a test key: off by default, refused in the play app */
    need("source/platform/3ds/hwsys.c", hs ? hs : "", "if (!LOG_ALWAYS && g_cfg.top_switch) { cfg_ignored(\"\"); "
         "g_cfg.top_switch = 0; }", 1, "top_switch refused in the play app");
    need("source/platform/3ds/hwsys.c", hs ? hs : "", "g_cfg.top_switch = 0;", 2, "top_switch: the default 0, and the refusal");
    free(hs);
    /* the Supersampling row's sentence: chosen by s3d_help_ssaa from the decision's own inputs, each sentence once in
     * the table in the order of the S3D_HELP_* values */
    need(wm, ws, "static const char *const k3[] = {k_next_start, k_ssaa_3d, k_no3d};", 1,
         "the 3D sentences in the order of S3D_HELP_*");
    need(wm, ws, "when = k3[s3d_help_ssaa(pvr_c3d_console_3d(), pvr_c3d_ssaa3d())];", 1, "the sentence from the rule");
    need(wm, ws, "pvr_c3d_console_3d()", 1, "the 3D rule asked at one place of the Menu: Supersampling's sentence");
    /* there is no 3D setting: 0.5.1's row Stronger 3D is gone, its strength is the slider's own line */
    need(wm, w, "Stronger", 0, "no row Stronger 3D");
    need(wm, ws, "SK_STEREO", 0, "no 3D key in the Menu");
    need(wm, w, "static const char k_ssaa_3d[] = \" Pictures rendered while the 3D slider is up are drawn without it. Applies at the next start.\";", 1,
         "Supersampling beside 3D: the sentence");
    need(wm, w, "static const char k_no3d[] = \" While it is on, the 3D slider does nothing. Applies at the next start.\";", 1,
         "Supersampling with ssaa3d=0: the sentence");
    need(wm, w, "static const char k_next_start[] = \" Applies at the next start.\";", 1, "no 3D: the sentence");
    for (const char *const *k = (const char *const[]){"k_ssaa_3d", "k_no3d", "k_next_start", NULL}; *k; k++)
        need(wm, ws, *k, 2, "each 3D sentence defined and used once");
    /* the 800-dot picture is no setting (it follows the slider): no row, no key, no word of it in the Menu */
    char *st = squeeze_file(root, "source/platform/3ds/settings.c"), *sh = squeeze_file(root, "source/platform/3ds/settings.h");
    need(wm, w, "800", 0, "the 800-dot picture is no setting: nothing of it in the Menu");
    need("source/platform/3ds/settings.c", st ? st : "top800", "top800", 0, "no key for the 800 dots in settings.txt");
    need("source/platform/3ds/settings.h", sh ? sh : "SK_TOP800", "SK_TOP800", 0, "no key for the 800 dots in settings.txt");
    free(st), free(sh);
    need(wm, ws, "!pvr_c3d_stereo_notice_due()) return -1;", 1, "the notice page only when the guard asks for it");
    need(wm, ws, "k_s3d1", 4, "the notice's first paragraph and its other-version form: defined, used once each");
    need(wm, w, "draw_paras(pvr_c3d_stereo_stop_lasts() ? k_s3d1 : k_s3d1o, pvr_c3d_stereo_stop_lasts() ? k_s3d2 : k_s3d2o,", 1,
         "the notice page says whether the stop lasts (s3d_guard_stop_lasts)");
    /* the one app reads only its own line of the update notice, as the one title */
    char *u = stripped_file(root, "source/platform/3ds/update.c");
    need("source/platform/3ds/update.c", u ? u : "", "#define UPD_FLAVOUR UPD_FL_NORMAL", 1, "the one update name");
    need("source/platform/3ds/update.c", u ? u : "", "#define UPD_TID 0x000400000FF35E00ULL", 1, "the one title");
    free(u);
    /* 4. the slider down: the post reads nothing of the look or the game's view unless the frame is a pair */
    need(c3d, t, "g_s3p.have = 0; return; } S3X_ADD(postrun);", 1, "the post's look only in a pair");
    /* the whole slider-down branch of the post: the scene reader kept current, nothing of the look read */
    need(c3d, t, "if (!j->s3d) { if (!g_s3p.sc_init) { scene_ctx_init(&g_s3p.sc); g_s3p.sc_init = 1; } SceneInfo si0; "
         "scene_read(&g_s3p.sc, &si0); g_s3p.have = 0; return; }", 1, "the post's slider-down branch, whole");
    char *post = body_of(t, "static void s3d_post(RjJob *j)");
    const char *pj = post ? strstr(post, "if(!j->s3d){") : NULL;
    const char *pr = post ? strstr(post, "pvr_s3d_post_read(") : NULL;
    g_checks++;
    if (!pj || !pr || pr < pj) {
        g_fail++;
        printf("FAIL: %s: s3d_post reads the game's view before its pair test\n", c3d);
    }
    /* 5. each picture on the target of its kind (s3d_plan.h; tests/s3d_plan_check.c holds the rule). The slider down:
     *    the build for the flat target and the picture on it with its transfer, so the command words are those of a
     *    start without 3D; a render built for 3D at a plain eye's scale, so a pair (or one eye) sends the words of a
     *    start with a plain flat target. Without the eye nothing changes. */
    need(c3d, t, "j->flat_lod = pic_flat_lod(j->frame_w, j->frame_h, s3d_scale(g_ssaa, g_top800, j->s3d));", 1,
         "the build's level bias for the target of its kind, after the 3D block set j->s3d");
    char *rj = body_of(t, "static void rj_render(const PvrFrame *f) {");
    const char *r3 = rj ? strstr(rj, "s3d_post(j);") : NULL, *rl = rj ? strstr(rj, "j->flat_lod=pic_flat_lod(") : NULL;
    g_checks++;
    if (!r3 || !rl || rl < r3) {
        g_fail++;
        printf("FAIL: %s: rj_render sets the level bias before the post decides the build's kind\n", c3d);
    }
    free(rj);
    need(c3d, t, "pic_flat_lod(", 3, "pic_flat_lod: defined, the build's and the log line's");
    need(c3d, t, "const int sx = sc.sx, sy = sc.sy;", 1, "the bias from the build's target");
    need(c3d, t, "s3d_scale(", 9, "s3d_scale: the build's three biases, the log lines' five, the knob's (the pictures' own come with s3d_show)");
    need(c3d, t, "top_left_link(target);", 2, "the present and the picture taken back link their targets (inside the frame)");
    /* the link is called at exactly two places (the present, the unpair), so a
     * stray extra link (after TOPCMD_BEGIN, outside the hashed commands, say) fails */
    need(c3d, t, "top_left_link(", 3, "top_left_link: defined, the present's call and the unpair's call");
    /* the left output's bookkeeping, whole: it moves only when the target differs from the one linked now,
     * and remembers the new one (else a slider-down picture after a 3D one is drawn unlinked: a stale top screen) */
    need_body(c3d, t, "static void top_left_link(C3D_RenderTarget *t)",
              "{ if (t == g_left_out) return; if (g_target_eye && (t == g_target_eye || g_left_out == g_target_eye)) "
              "g_left_relinks++; C3D_RenderTargetSetOutput(t, GFX_TOP, GFX_LEFT, t == g_target ? top_transfer_flags() "
              ": DISPLAY_TRANSFER_FLAGS); g_left_out = t; }",
              "the left output follows the target drawn on");
    need(c3d, t, "g_left_out =", -1, "g_left_out written (init and top_left_link)");
    g_checks++;
    if (assigns(t, "g_left_out") != 2) {
        g_fail++;
        printf("FAIL: %s: g_left_out is assigned %d times, wanted 2 (init's link, top_left_link)\n", c3d,
               assigns(t, "g_left_out"));
    }
    need(c3d, t, "C3D_RenderTargetSetOutput(g_target, GFX_TOP, GFX_LEFT, top_transfer_flags()); g_left_out = g_target;", 1,
         "init links g_target and says so");
    /* the guard's combo carries the target path, so an "ok" of plain 3D covers neither 3D beside supersampling nor
     * 3D beside the 800 dots */
    need(c3d, t, "unsigned combo = s3d_guard_combo(0, 100, g_cfg.stereo_glow, g_cfg.stereo_edge, g_cfg.stereo_list, "
         "PVR_S3D_LOOK_K, g_cfg.stereo_split && g_s3d_split_ok, g_ssaa, g_top800);", 1,
         "the guard's combo names the target path of the pair");
    need(c3d, t, "C3D_RenderTarget *const left = s3d_left();", 1, "the pair uses the left eye's target");
    need(c3d, t, "C3D_RenderTarget *tg = eye ? g_target_r : left;", 1, "the pair's left eye on s3d_left()");
    need(c3d, t, "C3D_FrameDrawOn(g_target)", 0, "a draw on g_target that does not follow the picture's kind");
    need(c3d, t, "C3D_RenderTargetClear(g_target,", 0, "a clear of g_target that does not follow the picture's kind");
    need(c3d, t, "static inline C3D_RenderTarget *s3d_left(void) { return g_target_eye ? g_target_eye : g_target; }", 1,
         "the left eye's target");
    need(c3d, t, "C3D_RenderTargetSetOutput(", 3, "outputs linked at three places: init, top_left_link, the right eye on yes");
    need(c3d, t, "C3D_RenderTargetSetOutput(t, GFX_TOP, GFX_LEFT, t == g_target ? top_transfer_flags() : DISPLAY_TRANSFER_FLAGS);",
         1, "the left output: g_target with its own transfer, the plain ones with a plain copy");
    need(c3d, t, "g_target_lo = g_target_eye && !g_top800 ? g_target_eye : C3D_RenderTargetCreate(240, g_top800 ? 800 : 400,", 1,
         "the knob's plain target: the eye where that is one, else a flat one of this start's columns");
    need(c3d, t, "if (g_target_lo && g_target_lo != g_target_eye) C3D_RenderTargetDelete(g_target_lo);", 1,
         "the knob never frees the eye");
    need(c3d, t, "TOP_SX", 0, "a target size that does not follow the build's kind");
    free(set), free(arm), free(post), free(t), free(w), free(ws);
}

/* The flat pictures' rule (config mipflat): core/video/pvr_picflat.h has the arithmetic, tests/picflat_check.c its
 * check; this holds the calls in the renderer and in its PC copy: the rule as a whole, that a batch is joined by and
 * drawn with the word the rule gives, that the rule acts on every target of the top screen (the leftover part also
 * where the level bias is 0, on the supersampled one) and not at all with mipflat=0 or mips=0. */
static void check_pictures(const char *root) {
    const char *c3d = "source/platform/3ds/pvr_c3d.c", *rjc = "source/platform/host/rjcheck.c";
    const char *sys = "source/platform/3ds/hwsys.c";
    char *t = stripped_file(root, c3d), *h = stripped_file(root, rjc), *y = stripped_file(root, sys);
    if (!t || !h || !y) {
        g_checks++, g_fail++;
        printf("FAIL: cannot read %s, %s or %s\n", c3d, rjc, sys);
        free(t), free(h), free(y);
        return;
    }
    need_body(c3d, t, "static __attribute__((noinline)) void poly_pic(const RjJob *j, RjResult *r, const PvrPoly *pp, u32 pi, "
              "u32 tr, s16 *flat, u32 *tsp, u8 *cut)",
              "{ if (!((pp->isp >> 25) & 1)) return; const int mip = pp->list == PVR_LIST_TRANS && (pp->tcw >> 31); "
              "const u32 own = mip && j->flat_tsp ? pvr_pic_tsp(pp->pcw, pp->tsp, j->f->verts[tr * 3].z) : pp->tsp; "
              "const int want_flat = mip && (j->flat_lod || own != pp->tsp); const int want_cut = j->tcut ? poly_cut_hdr(pp) : 0; "
              "if (!want_flat && !want_cut) return; r->pic_tests++; "
              "const u32 need = (want_flat ? PIC_FLAT : 0u) | (want_cut == 2 ? PIC_OPAQUE : 0u); "
              "const u32 v = need ? poly_vtx(j, r, pi, tr, need) : 0; "
              "if (want_flat && (v & PIC_FLAT)) { *flat = j->flat_lod; *tsp = own; } "
              "if (want_cut == 1 || (want_cut == 2 && (v & PIC_OPAQUE))) *cut = 1; }",
              "the flat pictures' rule");
    need_body(rjc, h, "static void poly_pic(RjOut *o, const PvrFrame *f, const PvrPoly *pp, u32 pi, u32 tr, s16 *flat, u32 *tsp, "
              "u8 *cut)",
              "{ if (!((pp->isp >> 25) & 1)) return; const int mip = pp->list == PVR_LIST_TRANS && (pp->tcw >> 31); "
              "const u32 own = mip && g_flat_tsp ? pvr_pic_tsp(pp->pcw, pp->tsp, f->verts[tr * 3].z) : pp->tsp; "
              "const int want_flat = mip && (g_flat_lod || own != pp->tsp); const int want_cut = g_tcut ? poly_cut_hdr(pp) : 0; "
              "if (!want_flat && !want_cut) return; o->pic_tests++; "
              "const u32 need = (want_flat ? PIC_FLAT : 0u) | (want_cut == 2 ? PIC_OPAQUE : 0u); "
              "const u32 v = need ? poly_vtx(o, f, pi, tr, need) : 0; "
              "if (want_flat && (v & PIC_FLAT)) { *flat = (s16)g_flat_lod; *tsp = own; } "
              "if (want_cut == 1 || (want_cut == 2 && (v & PIC_OPAQUE))) *cut = 1; }",
              "the flat pictures' rule, the PC copy (the same but for the names)");
    char *pb = body_of(t, "static __attribute__((noinline)) Batch *poly_batch("), *hb = body_of(h, "static RjBatch *poly_batch(");
    need(c3d, pb ? pb : "", "u32 tsp = pp->tsp; if (j->flat_lod | j->flat_tsp | j->tcut) poly_pic(j, r, pp, pi, tr, &flat, &tsp, &cut);",
         1, "each polygon asked, whichever of the rules is on");
    need(rjc, hb ? hb : "", "u32 tsp = pp->tsp; if (g_flat_lod | g_flat_tsp | g_tcut) poly_pic(o, f, pp, pi, tr, &flat, &tsp, &cut);",
         1, "each polygon asked, whichever of the rules is on");
    const char *const f2[2] = {c3d, rjc}, *const b2[2] = {pb ? pb : "", hb ? hb : ""};
    for (int i = 0; i < 2; i++) {
        need(f2[i], b2[i], "tsp == b->tsp", 1, "a batch is joined by the rule's word");
        need(f2[i], b2[i], "pp->tsp == b->tsp", 0, "a batch is joined by the rule's word, not the game's");
        need(f2[i], b2[i], "b->tsp = tsp;", 1, "a batch is drawn with the rule's word");
        need(f2[i], b2[i], "pic_dadj += tsp != pp->tsp;", 1, "the words set back are counted");
        need(f2[i], b2[i], "b->flat_lod == flat", 1, "a batch is joined by its level bias");
        need(f2[i], b2[i], "b->flat_lod = flat;", 1, "a batch is drawn with its level bias");
    }
    /* every other polygon's bias (config texsharp): what poly_pic leaves alone; from the settings at the post, for the
     * same target as the flat pictures' */
    need(c3d, pb ? pb : "", "s16 flat = j->sharp_lod;", 1, "no flat picture: the job's bias");
    need(rjc, hb ? hb : "", "s16 flat = (s16)g_sharp_lod;", 1, "no flat picture: the job's bias, the PC copy");
    need_body(c3d, t, "static s16 pic_sharp_lod(u32 w, u32 h, S3dScale sc, int sharp)",
              "{ if (!sharp || !g_cfg.mips || !w || !h) return 0; "
              "return (s16)pvr_sharp_bias(pvr_pic_flat_bias((float)w, (float)h, (float)(g_top_w * sc.sx), (float)(240 * sc.sy)), "
              "sharp); }", "none without the key or without levels");
    need(c3d, t, "j->flat_lod = pic_flat_lod(j->frame_w, j->frame_h, s3d_scale(g_ssaa, g_top800, j->s3d));"
                 "j->sharp_lod = pic_sharp_lod(j->frame_w, j->frame_h, s3d_scale(g_ssaa, g_top800, j->s3d), g_sharp.now);", 1,
         "both biases for the target of this picture, the second by what is in force");
    /* never at the game's expense: the wait for the chip and the chip's time at each new picture decide what is in force */
    need(c3d, t, "gpu_frame_begin(); tw = svcGetSystemTick() - tw; g_c3d_wait_ticks += tw;", 1, "the wait is measured");
    need(c3d, t, "sharp_room(tw); gpu_idle();", 1, "after the sample of the GPU's time, before the picture is drawn");
    need(c3d, t, "sharp_room(", 3, "its body, the one call and the rule it asks (pvr_sharp_room)");
    need(c3d, t, "if (d > g_sharp_ms) g_sharp_ms = d;", 1, "every sample counts, a bottom-only present's too");
    need(c3d, t, "g_sharp.now = SHARP_WANT;", 1, "the start's");
    need(c3d, t, "#define SHARP_WANT (g_cfg.texsharp * PVR_SHARP_STEP)", 1, "a step of the key is a quarter of the way");
    need(c3d, t, "(float)((at - g_sharp_at) / TICKS_PER_MS)); g_sharp_at = at;", 1, "judged against the time since the last new picture");
    need(sys, y, "if (!LOG_ALWAYS && g_cfg.texsharp_drill) { cfg_ignored(\"\"); g_cfg.texsharp_drill = 0; }", 1,
         "the acted-out busy chip: the hardware test's only");
    need(c3d, t, "sharp_lod =", 1, "set at the post only");
    free(pb), free(hb);
    need(c3d, t, "j->flat_tsp = g_cfg.mipflat && g_cfg.mips;", 1, "on every target; off with mipflat=0 or mips=0");
    need(c3d, t, "flat_tsp =", 1, "set at the post only");
    need(c3d, t, "if (j->flat_lod | j->flat_tsp | j->tcut | j->made) {", 1, "the vertex verdicts of each render start unknown");
    need(rjc, h, "if (g_flat_lod | g_flat_tsp | g_tcut | g_made) memset(o->memo, 0, o->npolys);", 1, "the same in the PC copy");
    need_body(c3d, t, "static inline u32 tex_lod(Tex *t, u32 tsp, s32 flat_lod, int mk)",
              "{ if (LIKELY(!mk)) return pvr_lod_word(t->tex.maxLevel, tsp, flat_lod); t->made.want = 1; "
              "return g_made_hide ? 0 : pvr_made_word(t->made.n, flat_lod); }",
              "the chip's level word; made levels only for a batch that asks for them");
    need(c3d, t, "lod = tex_lod(b->tex, b->tsp, b->flat_lod, b->mk);", 4,
         "each way of drawing (plain, by index, a cut's parents, an eye) takes it from the batch's words");
    need(c3d, t, "return (s16)pvr_pic_flat_bias((float)w, (float)h, (float)(g_top_w * sx), (float)(240 * sy));", 1,
         "the bias from the picture's size on the target");
    need(sys, y, "g_cfg.mipflat = 1;", 1, "mipflat's default: 1");
    need(sys, y, "g_cfg.texsharp = 0;", 1, "texsharp's default: 0, the GPU's own level");
    /* made levels (config mipmake): core/video/pvr_mipmake.h has the arithmetic, tests/mipmake_check.c its check;
     * tests/mipmake_run_check.c runs the renderer's functions. Here is where they are called. Off,
     * nothing asks for them: no batch, no lookup. On, never a flat picture nor one whose light they do not give; in a frame
     * drawn by index the same, without a look at vertices that are not there */
    need_body(c3d, t, "static __attribute__((noinline)) int poly_made(const RjJob *j, RjResult *r, const PvrPoly *pp, u32 pi, u32 tr)",
              "{ if (!((pp->isp >> 25) & 1) || !pvr_made_levels(pp->tcw, pp->tsp) || !pvr_made_fits(pp->list, pp->tcw, pp->tsp)) return 0; "
              "if (r->by_index && pp->list == PVR_LIST_OPAQUE) return !poly_flat_idx(j, r, pi, tr); "
              "return !(poly_vtx(j, r, pi, tr, PIC_FLAT) & PIC_FLAT); }",
              "which polygons ask for made levels");
    need_body(rjc, h, "static int poly_made(RjOut *o, const PvrFrame *f, const PvrPoly *pp, u32 pi, u32 tr)",
              "{ if (!((pp->isp >> 25) & 1) || !pvr_made_levels(pp->tcw, pp->tsp) || !pvr_made_fits(pp->list, pp->tcw, pp->tsp)) return 0; "
              "if (o->by_index && pp->list == PVR_LIST_OPAQUE) return !poly_flat_idx(o, f, pi, tr); "
              "return !(poly_vtx(o, f, pi, tr, PIC_FLAT) & PIC_FLAT); }",
              "which polygons ask for made levels, the PC copy");
    need(c3d, t, "const u8 mk = j->made && made_again(j, r, pp, pi, tr); if (mk) flat = j->made_lod;", 1, "with mipmake=0 nobody is asked");
    need(rjc, h, "const u8 mk = g_made && poly_made(o, f, pp, pi, tr);", 1, "the same in the PC copy");
    for (int i = 0; i < 2; i++) {
        const char *const src[2] = {t, h};
        need(f2[i], src[i], "b->flat_lod == flat && b->mk == mk", 1, "a batch is joined by what it asks for");
        need(f2[i], src[i], "b->mk = mk;", 1, "a batch keeps what it asks for");
    }
    need(c3d, t, "j->made = g_cfg.mipmake && g_cfg.mips;", 1, "off with mipmake=0 and with mips=0");
    need(c3d, t, "j->made =", 1, "set at the post only");
    need(c3d, t, "if (g_cfg.mipmake && pvr_made_due(&slot->made)) tex_make(slot, pvr_made_levels(tcw, tsp), prev_used);", 1,
         "made at a lookup that finds the texture unchanged, only with mipmake");
    need(c3d, t, "tex_make(", 2, "tex_make: its body and that one call");
    need(c3d, t, "nt.maxLevel = 0;", 1, "whoever does not ask for the levels draws the full picture, as without them");
    need(c3d, t, "pvr_made_changed(&slot->made);", 1, "new contents: the levels of the old ones are gone");
    need(c3d, t, "slot->made.room = 0;", 1, "new memory has no room for levels");
    /* What tests/mipmake_run_check.c cannot see, as it runs these pieces out of their places: the chip gets every changed
     * word, the post's lines come before the lookups they are for, and mipmake_ab's before and after the drawing that they
     * are about; a time goes to the side of the picture that took it */
    need(c3d, t, "if (b->tex != s.tex || p != s.tparam || lod != s.tlod) { cmd_tex0(b->tex, p, lod); s.tex = b->tex; s.tparam = p; "
                 "s.tlod = lod; }", 4, "each way of drawing tells the chip when the level word changes, the texture being the same");
    need_body(c3d, t, "static inline void cmd_tex0(const Tex *t, u32 param, u32 lod)",
              "{ u32 v[5] = {t->tex.border, t->tex.dim, param, lod, t->pa3}; cmd_w5(GPUREG_TEXUNIT0_BORDER_COLOR, v); "
              "cmd_w(GPUREG_TEXUNIT0_TYPE, 0xF, (u32)t->tex.fmt & 0xF); cmd_w(GPUREG_TEXUNIT_CONFIG, 0x4, 0x10000); }",
              "the address and the level word are this texture's");
    static const char *const k_post[] = {"s3d_post(j);", "j->sharp_lod = ", "j->made = ", "j->made_lod = ", "g_made_left = MADE_BUDGET;",
                                         "rj_lookup_all(j)", "rj_shadow_run(j);", "rj_build(j, &j->tgt, &j->res);"};
    need_order(c3d, t, "static void rj_render(const PvrFrame *f) {", k_post, 8, "the kind of picture, its bias, the budget, then the lookups");
    need(c3d, t, "g_made_left =", 1, "the budget is given at the post only");
    static const char *const k_show[] = {"gpu_frame_begin();", "top_time_sample();", "gpu_idle();", "g_made_hide = ", "s3d_draw_pair(",
                                         "draw_frame_flat();", "gpu_frame_end(", "g_made_ab.sub = "};
    need_order(c3d, t, "static int present_draw(int use_fb, int fresh, int unpair_held, int early) {", k_show, 8,
               "the time of the picture before, then this one with or without the levels, then its side");
    static const char *const k_low[] = {"gpu_time_sample();", "gpu_idle();", "g_made_ab.sub = 0;"};
    need_order(c3d, t, "static int present_bottom_only(int capture) {", k_low, 3, "the time of the picture before, then no side");
    /* config colofs: whose rule a picture is drawn by, chosen once and before its words, and its program: the two are one */
    static const char *const k_ofs[] = {"gpu_frame_begin();", "g_ofs_rgb = g_rgb_ok;", "g_ofs_rgb = g_rgb_ok && ", "s3d_draw_pair(", "draw_frame_flat();",
                                        "gpu_frame_end(", "g_ofs_ab.sub = "};
    need_order(c3d, t, "static int present_draw(int use_fb, int fresh, int unpair_held, int early) {", k_ofs, 7, "a picture's offset colours");
    need(c3d, t, "g_ofs_rgb = ", 3, "at the start of a present, by colofs_ab, and 0 where the programs are freed");
    need_body(c3d, t, "static void draw_frame_flat(void)",
              "{ if (g_ofs_rgb) C3D_BindProgram(&g_prog_rgb[0]); draw_frame_gpu(); if (g_ofs_rgb) C3D_BindProgram(&g_prog); }",
              "a picture with one eye: its program, and the 2D one again");
    need(c3d, t, "draw_frame_gpu();", 2, "called there and for the two eyes of a pair");
    need(c3d, t, "C3D_BindProgram(g_ofs_rgb ? &g_prog_rgb[1] : &g_prog3d);", 1, "a pair's program");
    need(c3d, t, "C3D_TexBind(1, g_ofs_rgb ? &g_ramp_b : &g_ramp);", 1, "unit 1's ramp");
    static const char *const k_pair[] = {"C3D_BindProgram(g_ofs_rgb ? &g_prog_rgb[1] : &g_prog3d);", "draw_frame_gpu();", "g_s3d_eye = 0; C3D_BindProgram(&g_prog);"};
    need_order(c3d, t, "static void s3d_draw_pair(float px, u32 share) {", k_pair, 3, "a pair's program, and the 2D one again after it");
    need(c3d, t, "const char *const why = g_cfg.colofs ? ofs_rgb_make() : \"\"; if (why) ofs_rgb_free(); g_rgb_ok = !why;", 1,
         "a refusal is heeded, and what was made is taken back");
    need(c3d, t, "g_rgb_ok =", 2, "there and where it is taken back (with g_ofs_rgb) only");
    char *hud = body_of(t, "static void hud_pass_state(const PvrVert *v) {");
    need(c3d, hud ? hud : "", "if (g_ramp_ok) { C3D_TexBind(1, &g_ramp); C3D_TexBind(0, &g_ramp); }", 1, "the bottom screen's HUD has the grey ramp again");
    free(hud);
    char *ed = stripped_file(root, "source/platform/3ds/earlydepth.h");
    need("source/platform/3ds/earlydepth.h", ed ? ed : "", "C3D_BindProgram(&g_prog); g_ofs_rgb = 0;", 1, "the early depth probe draws by the words of colofs=0");
    free(ed);
    /* ... and colofs_ab: which side is which, from the picture to the words of the log's line */
    need(c3d, t, "g_ofs_ab.sub =", 2, "a picture's side in colofs_ab, and none for the bottom screen's frame");
    need(c3d, t, "g_ofs_ab.sub = (u8)(!g_cfg.colofs_ab || !g_rgb_ok || use_fb ? 0 : 2 - g_ofs_rgb);", 1, "side 1 is the picture with its colours, 2 the one without");
    need_body(c3d, t, "static void ofs_ab_sample(float d)",
              "{ if (!g_ofs_ab.sub) return; g_ofs_ab.n[g_ofs_ab.sub - 1]++; g_ofs_ab.ms[g_ofs_ab.sub - 1] += d; }", "a time goes to its picture's side");
    char *raw = squeeze_file(root, c3d), *keys = squeeze_file(root, sys); /* with the literals */
    need(c3d, raw ? raw : "", "colofs_ab: with %lu pictures gpu %.2f ms, without %lu gpu %.2f ms\\n\", (unsigned long long)frame, "
         "(unsigned long)g_ofs_ab.n[0], (double)(g_ofs_ab.n[0] ? g_ofs_ab.ms[0] / (float)g_ofs_ab.n[0] : 0.0f), "
         "(unsigned long)g_ofs_ab.n[1], (double)(g_ofs_ab.n[1] ? g_ofs_ab.ms[1] / (float)g_ofs_ab.n[1] : 0.0f));", 1, "with: side 1, without: side 2");
    /* the keys of config.txt: each read by its name, and taken as it stands there */
    need(sys, keys ? keys : "", "else if (!strcasecmp(k, \"backdrop\")) { if (!strcmp(v, \"0\") || !strcmp(v, \"1\")) g_cfg.backdrop = x; else cfg_unknown(k, v); }",
         1, "config backdrop");
    need(sys, keys ? keys : "", "else if (!strcasecmp(k, \"colofs\")) { if (!strcmp(v, \"0\") || !strcmp(v, \"1\")) g_cfg.colofs = x; else cfg_unknown(k, v); }",
         1, "config colofs");
    need(sys, keys ? keys : "", "else if (!strcasecmp(k, \"colofs_ab\")) { if (v[0] >= '0' && v[0] <= '9' && strlen(v) <= 4 && x >= 0) g_cfg.colofs_ab = x;",
         1, "config colofs_ab");
    free(raw), free(keys);
    need(c3d, t, "g_made_hide =", 1, "set for a picture that is about to be drawn only");
    need(c3d, t, "g_made_ab.sub =", 2, "a picture's side, and none for the bottom screen's frame");
    static const char *const k_time[] = {"if (!g_gpu_busy) return 0.0f;", "float d = C3D_GetDrawingTime();", "made_ab_sample(d);", "ofs_ab_sample(d);", "return d;"};
    need_order(c3d, t, "static float gpu_time_sample(void) {", k_time, 5, "every time measured once");
    need(c3d, t, "static void top_time_sample(void) { float d = gpu_time_sample();", 1, "... at a new top picture through this one");
    char *mt = stripped_file(root, "source/platform/3ds/main.c");
    need("source/platform/3ds/main.c", mt ? mt : "", "pvr_c3d_made_line(s->frames);", 1, "the log's line of each second");
    need("source/platform/3ds/main.c", mt ? mt : "", "pvr_c3d_ofs_line(s->frames);", 1, "... and colofs_ab's");
    free(mt);
    need(sys, y, "g_cfg.mipmake = 1;", 1, "mipmake's default: 1");
    need(rjc, h, "g_made = getenv(\"\") ? atoi(getenv(\"\")) : 1;", 1, "... and the PC copy's, as the apps have it");
    need(sys, y, "if (!LOG_ALWAYS && g_cfg.mipmake_ab) { cfg_ignored(\"\"); g_cfg.mipmake_ab = 0; }", 1,
         "the measuring key: the hardware test's only");
    need(sys, y, "g_cfg.colofs = 1;", 1, "colofs's default: 1");
    need(sys, y, "g_cfg.backdrop = 1;", 1, "backdrop's default: 1");
    need(sys, y, "if (!LOG_ALWAYS && g_cfg.colofs_ab) { cfg_ignored(\"\"); g_cfg.colofs_ab = 0; }", 1, "... and its measuring key");
    free(t), free(h), free(y);
}

int main(int argc, char **argv) {
    const char *root = argc > 1 ? argv[1] : ".";
    static const char *const files[3] = {"source/platform/3ds/pvr_c3d.c", "source/platform/host/stereo_soft.c",
                                         "tools/research/s3d_render.c"};
    char *t[3];
    for (int i = 0; i < 3; i++)
        if (!(t[i] = squeeze_file(root, files[i]))) {
            printf("FAIL: cannot read %s/%s\n", root, files[i]);
            return 1;
        }
    const char *c3d = files[0];
    /* the post: the near limit and the job's pop-out from the full strength (s3d_full_px) */
    need(c3d, t[0], "j->s3d_zn = pvr_s3d_zn_eff(cpop, j->s3d_sfull, czc);", 1, "the class rule's near limit");
    need(c3d, t[0], "j->s3d_pop = pvr_s3d_pop_eff(cpop, j->s3d_sfull);", 1, "the job's pop-out without a look");
    need(c3d, t[0], "j->s3d_pop = pvr_s3d_pop_eff(lk.pop, j->s3d_sfull);", 1, "the job's pop-out with the look");
    need(c3d, t[0], "pvr_s3d_zn(", 0, "the old near limit of the configured pop-out");
    /* the menus: right after the basic rule's loop, in a picture of the menus only, on the PC as on the 3DS */
    need(c3d, t[0], "PVR_S3D_SCREEN : c); } } if (j->s3d_menus) pvr_s3d_menu_picture(&j->s3d_sel, f->verts, tri_poly, f->ntris, "
                    "f->polys, np, (float)j->frame_w, (float)j->frame_h, t->s3d_cls); if (j->s3d_focus", 1, "the menus: one page with layers, else flat");
    need(c3d, t[0], "pvr_s3d_menu_picture(", 1, "... in one place");
    need(c3d, t[0], "pvr_s3d_menu_classes(", 0, "... and never the layers without the page");
    need(c3d, t[0], "PVR_S3D_M_", 0, "their classes only from the rule");
    /* ... and the one page: the game's state when the picture was posted, in the game's own menus only, none before it is asked */
    need(c3d, t[0], "j->s3d_sel = (PvrS3dSel){0.0f, 0}; j->s3d_sun = 0;", 1, "no page with depth before the game is asked");
    need(c3d, t[0], "if (pvr_hud_menus()) j->s3d_sel = pvr_s3d_sel_read(g_ram, RAM_SIZE);", 1, "the character select, by the game's state");
    need(c3d, t[0], "s3d_sel = ", 2, "... and nothing else sets it");
    /* ... and which picture is one of the menus: the game's own flag and its game mode when the picture was posted, handed
     * on with the job to the loop that keeps the words for the layers' placement */
    need(c3d, t[0], "p.menus = pvr_s3d_menus(pvr_hud_menus(), p.mode);", 1, "a picture of the menus: from the game's flag and mode");
    need(c3d, t[0], "; p.menus =", 1, "... at one place");
    need(c3d, t[0], "const PvrS3dLook lk = pvr_s3d_look(&cfg, &p, &g_s3p.st); j->s3d_menus = p.menus;", 1, "... for the job");
    need(c3d, t[0], "j->s3d_menus = 0;", 1, "... which has none before it is asked");
    need(c3d, t[0], "s3d_menus = ", 2, "... and nothing else sets it");
    need(c3d, t[0], "s3d_menus_job = ", 2, "the present's: the job's, or 0 with a dropped picture");
    need(c3d, t[0], "g_s3d_job = j->s3d; g_s3d_menus_job = j->s3d_menus;", 1, "the present's from the job");
    need(c3d, t[0], "const u32 room_end = (g_s3d_menus_job ? 8 + 16 : 8) + (g_ofs_rgb ? 8 : 0);", 1, "the loop's room from the present's");
    /* which eye is which: the vectors are the right eye's, the sign is the eye's, the second target the right screen's */
    need(c3d, t[0], "pvr_s3d_vectors(px, +1, g_s3d_zc_job,", 1, "the vectors of the right eye");
    need(c3d, t[0], "C3D_RenderTarget *tg = eye ? g_target_r : left;", 1, "the second eye into the right target");
    need(c3d, t[0], "C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_eye, s3d_eye_sign(eye), 0.0f, 0.0f, 0.0f);", 1, "the eye's sign");
    need(c3d, t[0], "C3D_RenderTargetSetOutput(g_target_r, GFX_TOP, GFX_RIGHT, DISPLAY_TRANSFER_FLAGS);", 1, "the right target is the right eye's");
    need(files[1], t[1], "if (ci.menus) {", 1, "the PC's menus, in the menus only");
    need(files[1], t[1], "const PvrS3dSel sel = g_menus ? pvr_s3d_sel_read(g_ram, RAM_SIZE) : (PvrS3dSel){0.0f, 0};", 1, "the PC's character select");
    need(files[1], t[1], "pvr_s3d_menu_picture(&sel, f->verts, f->tri_poly, f->ntris, f->polys, np, fw,", 1, "the PC's menus as the 3DS's");
    /* the strength sample: the slider (6.3 px just above its bottom to 21 at its top), held to the full strength in force;
     * at a STARTRENDER the sample first, then the full strength follows what it asked for (s3d_plan.h s3d_full_step) */
    need(c3d, t[0], "if (g_cfg.stereo) g_s3d_ask = pvr_s3d_slider_px(sl, &g_s3d_slider_on);", 1, "the slider's strength");
    need(c3d, t[0], "g_s3d_ask = ", 3, "what is asked for: none, the test keys', the slider's");
    need(c3d, t[0], "s3d_full_step(&g_s3d_full, s3d_full_want())", 1, "the full strength changes at one place");
    need(c3d, t[0], "g_s3d_post_px = s3d_sample(); g_s3d_post_have = 1; const float full0 = g_s3d_full.now;", 1, "... after the sample");
    need(c3d, t[0], "g_off_wide = s3d_full_wide(&g_s3d_full, PVR_S3D_S_NARROW);", 1, "... with the sides of what the game leaves out");
    need(c3d, t[0], "g_off_wide =", 1, "the wide sides: at a STARTRENDER only");
    need(c3d, t[0], "static S3dFull g_s3d_full = {PVR_S3D_S_NARROW, PVR_S3D_S_NARROW, 0};", 1, "the start: the narrow sides");
    need(c3d, t[0], "static float s3d_full_want(void) { return pvr_s3d_full(g_s3d_ask, g_s3d_full.want); }", 1,
         "the step that what is asked for needs");
    need(c3d, t[0], "stereo_strong", 0, "0.5.1's setting");
    need(c3d, t[0], "pvr_s3d_cull_pad(s3d_full_px(),", 1, "the draw order's margin from the same strength");
    need(c3d, t[0], "stereo_depth", 0, "the Depth step of earlier versions");
    /* the game's fixed 3D choices (the slider alone, by scene, no pop-out, no frame in front, cut for the top) */
    need(c3d, t[0], "const float cpop = 0.0f,", 1, "no pop-out");
    need(c3d, t[0], "j->s3d_front = 0;", 2, "FRONT polygons on the glass, with and without a look");
    need(c3d, t[0], "j->s3d_front = 1", 0, "a frame in front");
    need(c3d, t[0], "cfg.look = PVR_S3D_LOOK_K;", 1, "the look is by scene");
    need(c3d, t[0], "PVR_S3D_LOOK_E", 0, "the look that follows the character");
    need(c3d, t[0], "cfg.pop = cpop;", 1, "the look's pop-out is none");
    need(c3d, t[0], "const float full = g_s3d_full.now; return g_cfg.stereo_force > 0 && "
         "(float)g_cfg.stereo_force < full ? (float)g_cfg.stereo_force : full; }", 1,
         "the cut strength is the slider's top, or a forced one below it");
    need(c3d, t[0], "j->s3d_sfull = s3d_full_px();", 1, "every picture is cut for it");
    /* the present: the full strength handed over with the job, the shown strength held under it (the pair, and the
     * log lines and the s3d statistics) */
    need(c3d, t[0], "g_s3d_sfull_job = j->s3d_sfull;", 1, "the hand-over of the job's full strength");
    need(c3d, t[0], "px = pvr_s3d_present_px(px, g_s3d_sfull_job);", 2, "the pair's strength (s3d_draw_pair, and the present before the log)");
    need(c3d, t[0], "if (pair) px = pvr_s3d_present_px(px, g_s3d_sfull_job);", 1, "the logged strength is the shown one");
    /* the one program: every 3D entry point begins with the armed test, so that a start that is not armed runs
     * the 2D program's code; the post's 3D block runs only when armed; libctru's mode byte has one setter */
    static const char *const heads[] = {
        "static void s3d_post(RjJob *j)", "static f32 s3d_cull_xpad(f32 w)", "void pvr_c3d_s3d_menu_closed(void)",
        "static float s3d_sample(void)", "static void s3d_copy_left(void)",
        "int pvr_c3d_take_shot_right(const u8 **bmp, u32 *size)", "void pvr_c3d_stereo_off(void)",
        "static void top_pic_mode(int mode, const char *why)", "static void top_fb_lost(void)",
        "static void s3d_guard_pair_finished(void)",
        "static int s3d_guard_before_pair(void)", "static void s3d_guard_stuck(u32 ms)",
        "static void s3d_draw_pair(float px, u32 share)", "void pvr_c3d_stereo_withdraw(void)"};
    for (size_t i = 0; i < sizeof heads / sizeof *heads; i++) armed_first(c3d, t[0], heads[i]);
    need(c3d, t[0], "if (g_s3d_armed) { const float px = g_s3d_post_have ? g_s3d_post_px : s3d_sample();", 1,
         "the post's 3D block only when armed");
    need(c3d, t[0], "if (g_s3d_armed) g_ta_cull_xpad = s3d_cull_xpad;", 1, "the cull hook only when armed");
    need(c3d, t[0], "int split = g_s3d_armed &&", 1, "the cut's buffers only when armed");
    need(c3d, t[0], "g_dvlb3d = DVLB_ParseFile(", 1, "the 3D program made at one place (s3d_make, only for an armed start)");
    need(c3d, t[0], "int p = s3d_plan(&in);", 1, "the start's one decision");
    check_wiring(root);
    check_pictures(root);
    need(c3d, t[0], "gfxSet3D(true);", 1, "libctru's 3D mode only in pvr_c3d_top_mode");
    need(c3d, t[0], "gfxSet3D(false);", 1, "libctru's 2D mode only in pvr_c3d_top_mode");
    need(c3d, t[0], "gfxSetWide(true);", 1, "libctru's wide mode only in pvr_c3d_top_mode");
    need(c3d, t[0], "gfxSetWide(false);", 1, "libctru's wide mode only in pvr_c3d_top_mode");
    need(c3d, t[0], "SA_3D", 0, "a 3D build switch in the one program");
    /* the PC models */
    need(files[1], t[1], "f32 zn = pvr_s3d_zn_eff(g_pop, g_sfull, g_zc);", 1, "the model's near limit");
    need(files[1], t[1], "pop = pvr_s3d_pop_eff(g_pop, g_sfull);", 1, "the model's pop-out");
    need(files[1], t[1], "pop = pvr_s3d_pop_eff(g_cur.pop, g_sfull)", 1, "the model's pop-out with the look");
    need(files[1], t[1], "g_look.pop = pvr_s3d_pop_max(g_pop);", 1, "the look's configured pop-out, as the post's");
    need(files[1], t[1], "pvr_s3d_zn(", 0, "the old near limit");
    need(files[2], t[2], "f32 zn = pvr_s3d_zn_eff(cls_pop, sfull, cls_zc);", 1, "the tool's near limit");
    need(files[2], t[2], "const f32 pope = pvr_s3d_pop_eff(pop, sfull);", 1, "the tool's pop-out");
    need(files[2], t[2], "pvr_s3d_vectors(ss[k], e, zc, pope,", 1, "the tool's shader vectors");
    need(files[2], t[2], "pvr_s3d_cut_setup(&cp, sfull, pvr_s3d_zc_at(zc, menus), pope,", 1, "the tool's cut");
    for (int i = 0; i < 3; i++) free(t[i]);
    printf("s3d_src: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
