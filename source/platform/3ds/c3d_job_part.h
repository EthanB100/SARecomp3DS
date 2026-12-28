/* The renderer's job part (pvr_c3d.c, docs/design/fast-apps.md "Render job"): include this file where it begins and
 * again where it ends (no include guard: the second inclusion is the end), as core/video/job_part.h does for ta.c.
 *
 * Between the two inclusions the names of what only the emulation thread may touch are macros that expand to an
 * undeclared identifier, so using one is a compile error that names it: the texture cache and its lookups, the
 * renderer's E-owned state (the pending frame, the use counters, the HUD mode and the bottom renderer's state, the
 * stereo state: the strength, the eye, the eyes' targets and the left output's link, the screen's mode),
 * citro3d and the GPU, the log, the statistics, and the buffers the job writes through RjTarget / RjResult only
 * (not by their globals). core/video/job_part.h's list (the guest's memory, the registers, the settings E snapshots)
 * is switched on and off with it.
 *
 * The job part reaches the E-side world through three things: the RjJob it is given (frame, snapshot, texture
 * callbacks), the RjTarget and RjResult, and rj_flush (defined before the part). The names are all statics or
 * globals of pvr_c3d.c; a name this file does not list but the part must not use is a review item.
 * The push, undef/define and pop lists are the same names (generated once; keep them identical when editing). */
#ifndef C3D_JOB_PART_OPEN
#define C3D_JOB_PART_OPEN
#include "core/video/job_part.h"
#pragma push_macro("get_tex")
#pragma push_macro("get_tex_whole")
#pragma push_macro("get_tex_body")
#pragma push_macro("tex_evict_old")
#pragma push_macro("yuv_decode")
#pragma push_macro("frame_clobbered")
#pragma push_macro("g_tex")
#pragma push_macro("g_use_counter")
#pragma push_macro("g_render_use")
#pragma push_macro("g_inflight_use")
#pragma push_macro("g_gpu_busy")
#pragma push_macro("g_pending")
#pragma push_macro("g_held")
#pragma push_macro("g_pend_verts")
#pragma push_macro("g_flight_verts")
#pragma push_macro("g_frame_verts")
#pragma push_macro("g_pend_strips")
#pragma push_macro("g_flight_strips")
#pragma push_macro("g_frame_strips")
#pragma push_macro("g_hud_mode")
#pragma push_macro("bottom_c3d_live")
#pragma push_macro("g_st")
#pragma push_macro("render_stats")
#pragma push_macro("g_batches")
#pragma push_macro("g_nbatches")
#pragma push_macro("g_nverts")
#pragma push_macro("g_gb")
#pragma push_macro("g_build")
#pragma push_macro("g_hudv")
#pragma push_macro("g_hudb")
#pragma push_macro("g_hud_nb")
#pragma push_macro("g_hud_w")
#pragma push_macro("g_hud_h")
#pragma push_macro("g_hud_name")
#pragma push_macro("g_hud_fade_b")
#pragma push_macro("g_hud_flags")
#pragma push_macro("g_pic_memo")
#pragma push_macro("g_hud_info")
#pragma push_macro("g_hud_shown")
#pragma push_macro("g_early")
#pragma push_macro("g_early_mode")
#pragma push_macro("g_early_no")
#pragma push_macro("g_dark_front")
#pragma push_macro("g_flip_t0")
#pragma push_macro("g_eswap")
#pragma push_macro("g_frame_t0")
#pragma push_macro("g_hud_build")
#pragma push_macro("g_hud_polys")
#pragma push_macro("g_zmin")
#pragma push_macro("g_zscale")
#pragma push_macro("g_pt_ref")
#pragma push_macro("g_fog_color")
#pragma push_macro("g_fog_dens")
#pragma push_macro("g_fog_vis")
#pragma push_macro("g_fog_step")
#pragma push_macro("g_xform")
#pragma push_macro("g_fogt")
#pragma push_macro("g_frame_w")
#pragma push_macro("g_frame_h")
#pragma push_macro("g_rt_tex")
#pragma push_macro("g_rt_tris")
#pragma push_macro("g_hud_ticks")
#pragma push_macro("c3d_flush")
#pragma push_macro("c3d_flush_raw")
#pragma push_macro("c3d_flush_tex")
#pragma push_macro("GSPGPU_FlushDataCache")
#pragma push_macro("svcFlushProcessDataCache")
#pragma push_macro("g_c3d_flush_svc")
#pragma push_macro("g_c3d_flush_calls")
#pragma push_macro("g_c3d_flush_ticks")
#pragma push_macro("g_c3d_flush_fails")
#pragma push_macro("hwlog_printf")
#pragma push_macro("C3D_TexBind")
#pragma push_macro("C3D_FrameBegin")
#pragma push_macro("C3D_FrameEnd")
#pragma push_macro("C3D_RenderTargetClear")
#pragma push_macro("C3D_DrawElements")
#pragma push_macro("C3D_DrawArrays")
#pragma push_macro("hw_pmuph_mark")
#pragma push_macro("g_cfg")
#pragma push_macro("g_hud_under_nb")
#pragma push_macro("bottom_c3d_game_bg")
#pragma push_macro("g_target_r")
#pragma push_macro("g_s3d_state")
#pragma push_macro("g_s3d_cls")
#pragma push_macro("g_unif_stereo")
#pragma push_macro("g_s3d_filter")
#pragma push_macro("g_s3d_slider")
#pragma push_macro("g_s3d_job")
#pragma push_macro("g_s3d_menus_job")
#pragma push_macro("g_s3d_moved")
#pragma push_macro("g_s3d_eye")
#pragma push_macro("g_s3d_vec")
#pragma push_macro("g_s3d_left_lim")
#pragma push_macro("g_s3d_stop")
#pragma push_macro("g_s3d_pair_shown")
#pragma push_macro("g_s3d_lcd")
#pragma push_macro("g_s3d_lines")
#pragma push_macro("g_s3d_prev_pair")
#pragma push_macro("g_s3d_prev_px")
#pragma push_macro("g_s3e")
#pragma push_macro("g_prog3d")
#pragma push_macro("g_dvlb3d")
#pragma push_macro("g_unif_eye")
#pragma push_macro("g_s3d_shown_verts")
#pragma push_macro("g_s3d_touched")
#pragma push_macro("g_s3d_split_ok")
#pragma push_macro("g_s3d_work")
#pragma push_macro("g_s3d_nsplit")
#pragma push_macro("g_s3d_zc_job")
#pragma push_macro("g_s3d_pop_job")
#pragma push_macro("g_s3d_sfull_job")
#pragma push_macro("g_s3d_post_px")
#pragma push_macro("g_s3d_post_have")
#pragma push_macro("g_s3d_cull_last")
#pragma push_macro("g_s3d_resumed")
#pragma push_macro("g_s3p")
#pragma push_macro("g_s3s")
#pragma push_macro("s3d_post")
#pragma push_macro("s3d_full_px")
#pragma push_macro("s3d_cull_xpad")
#pragma push_macro("top_pic_mode")
#pragma push_macro("top_mode_change")
#pragma push_macro("top_back_pic")
#pragma push_macro("top_fb_lost")
#pragma push_macro("top_fb_black")
#pragma push_macro("g_fb_pic")
#pragma push_macro("g_top_mode")
#pragma push_macro("g_s3d_dwell")
#pragma push_macro("g_s3d_full")
#pragma push_macro("g_s3d_ask")
#pragma push_macro("s3d_full_want")
#pragma push_macro("g_target_eye")
#pragma push_macro("g_left_out")
#pragma push_macro("top_left_link")
#pragma push_macro("s3d_sample")
#pragma push_macro("gfxSet3D")
#pragma push_macro("osGet3DSliderState")
#undef get_tex
#define get_tex C3D_JOB_PART_MUST_NOT_USE_get_tex
#undef get_tex_whole
#define get_tex_whole C3D_JOB_PART_MUST_NOT_USE_get_tex_whole
#undef get_tex_body
#define get_tex_body C3D_JOB_PART_MUST_NOT_USE_get_tex_body
#undef tex_evict_old
#define tex_evict_old C3D_JOB_PART_MUST_NOT_USE_tex_evict_old
#undef yuv_decode
#define yuv_decode C3D_JOB_PART_MUST_NOT_USE_yuv_decode
#undef frame_clobbered
#define frame_clobbered C3D_JOB_PART_MUST_NOT_USE_frame_clobbered
#undef g_tex
#define g_tex C3D_JOB_PART_MUST_NOT_USE_g_tex
#undef g_use_counter
#define g_use_counter C3D_JOB_PART_MUST_NOT_USE_g_use_counter
#undef g_render_use
#define g_render_use C3D_JOB_PART_MUST_NOT_USE_g_render_use
#undef g_inflight_use
#define g_inflight_use C3D_JOB_PART_MUST_NOT_USE_g_inflight_use
#undef g_gpu_busy
#define g_gpu_busy C3D_JOB_PART_MUST_NOT_USE_g_gpu_busy
#undef g_pending
#define g_pending C3D_JOB_PART_MUST_NOT_USE_g_pending
#undef g_held
#define g_held C3D_JOB_PART_MUST_NOT_USE_g_held
#undef g_pend_verts
#define g_pend_verts C3D_JOB_PART_MUST_NOT_USE_g_pend_verts
#undef g_flight_verts
#define g_flight_verts C3D_JOB_PART_MUST_NOT_USE_g_flight_verts
#undef g_frame_verts
#define g_frame_verts C3D_JOB_PART_MUST_NOT_USE_g_frame_verts
#undef g_pend_strips
#define g_pend_strips C3D_JOB_PART_MUST_NOT_USE_g_pend_strips
#undef g_flight_strips
#define g_flight_strips C3D_JOB_PART_MUST_NOT_USE_g_flight_strips
#undef g_frame_strips
#define g_frame_strips C3D_JOB_PART_MUST_NOT_USE_g_frame_strips
#undef g_hud_mode
#define g_hud_mode C3D_JOB_PART_MUST_NOT_USE_g_hud_mode
#undef bottom_c3d_live
#define bottom_c3d_live C3D_JOB_PART_MUST_NOT_USE_bottom_c3d_live
#undef g_st
#define g_st C3D_JOB_PART_MUST_NOT_USE_g_st
#undef render_stats
#define render_stats C3D_JOB_PART_MUST_NOT_USE_render_stats
#undef g_batches
#define g_batches C3D_JOB_PART_MUST_NOT_USE_g_batches
#undef g_nbatches
#define g_nbatches C3D_JOB_PART_MUST_NOT_USE_g_nbatches
#undef g_nverts
#define g_nverts C3D_JOB_PART_MUST_NOT_USE_g_nverts
#undef g_gb
#define g_gb C3D_JOB_PART_MUST_NOT_USE_g_gb
#undef g_build
#define g_build C3D_JOB_PART_MUST_NOT_USE_g_build
#undef g_hudv
#define g_hudv C3D_JOB_PART_MUST_NOT_USE_g_hudv
#undef g_hudb
#define g_hudb C3D_JOB_PART_MUST_NOT_USE_g_hudb
#undef g_hud_nb
#define g_hud_nb C3D_JOB_PART_MUST_NOT_USE_g_hud_nb
#undef g_hud_w
#define g_hud_w C3D_JOB_PART_MUST_NOT_USE_g_hud_w
#undef g_hud_h
#define g_hud_h C3D_JOB_PART_MUST_NOT_USE_g_hud_h
#undef g_hud_name
#define g_hud_name C3D_JOB_PART_MUST_NOT_USE_g_hud_name
#undef g_hud_fade_b
#define g_hud_fade_b C3D_JOB_PART_MUST_NOT_USE_g_hud_fade_b
#undef g_hud_flags
#define g_hud_flags C3D_JOB_PART_MUST_NOT_USE_g_hud_flags
#undef g_pic_memo
#define g_pic_memo C3D_JOB_PART_MUST_NOT_USE_g_pic_memo
#undef g_hud_info
#define g_hud_info C3D_JOB_PART_MUST_NOT_USE_g_hud_info
#undef g_hud_shown
#define g_hud_shown C3D_JOB_PART_MUST_NOT_USE_g_hud_shown
#undef g_early
#define g_early C3D_JOB_PART_MUST_NOT_USE_g_early
#undef g_early_mode
#define g_early_mode C3D_JOB_PART_MUST_NOT_USE_g_early_mode
#undef g_early_no
#define g_early_no C3D_JOB_PART_MUST_NOT_USE_g_early_no
#undef g_dark_front
#define g_dark_front C3D_JOB_PART_MUST_NOT_USE_g_dark_front
#undef g_flip_t0
#define g_flip_t0 C3D_JOB_PART_MUST_NOT_USE_g_flip_t0
#undef g_eswap
#define g_eswap C3D_JOB_PART_MUST_NOT_USE_g_eswap
#undef g_frame_t0
#define g_frame_t0 C3D_JOB_PART_MUST_NOT_USE_g_frame_t0
#undef g_hud_build
#define g_hud_build C3D_JOB_PART_MUST_NOT_USE_g_hud_build
#undef g_hud_polys
#define g_hud_polys C3D_JOB_PART_MUST_NOT_USE_g_hud_polys
#undef g_zmin
#define g_zmin C3D_JOB_PART_MUST_NOT_USE_g_zmin
#undef g_zscale
#define g_zscale C3D_JOB_PART_MUST_NOT_USE_g_zscale
#undef g_pt_ref
#define g_pt_ref C3D_JOB_PART_MUST_NOT_USE_g_pt_ref
#undef g_fog_color
#define g_fog_color C3D_JOB_PART_MUST_NOT_USE_g_fog_color
#undef g_fog_dens
#define g_fog_dens C3D_JOB_PART_MUST_NOT_USE_g_fog_dens
#undef g_fog_vis
#define g_fog_vis C3D_JOB_PART_MUST_NOT_USE_g_fog_vis
#undef g_fog_step
#define g_fog_step C3D_JOB_PART_MUST_NOT_USE_g_fog_step
#undef g_xform
#define g_xform C3D_JOB_PART_MUST_NOT_USE_g_xform
#undef g_fogt
#define g_fogt C3D_JOB_PART_MUST_NOT_USE_g_fogt
#undef g_frame_w
#define g_frame_w C3D_JOB_PART_MUST_NOT_USE_g_frame_w
#undef g_frame_h
#define g_frame_h C3D_JOB_PART_MUST_NOT_USE_g_frame_h
#undef g_rt_tex
#define g_rt_tex C3D_JOB_PART_MUST_NOT_USE_g_rt_tex
#undef g_rt_tris
#define g_rt_tris C3D_JOB_PART_MUST_NOT_USE_g_rt_tris
#undef g_hud_ticks
#define g_hud_ticks C3D_JOB_PART_MUST_NOT_USE_g_hud_ticks
#undef c3d_flush
#define c3d_flush C3D_JOB_PART_MUST_NOT_USE_c3d_flush
#undef c3d_flush_raw
#define c3d_flush_raw C3D_JOB_PART_MUST_NOT_USE_c3d_flush_raw
#undef c3d_flush_tex
#define c3d_flush_tex C3D_JOB_PART_MUST_NOT_USE_c3d_flush_tex
#undef GSPGPU_FlushDataCache
#define GSPGPU_FlushDataCache C3D_JOB_PART_MUST_NOT_USE_GSPGPU_FlushDataCache
#undef svcFlushProcessDataCache
#define svcFlushProcessDataCache C3D_JOB_PART_MUST_NOT_USE_svcFlushProcessDataCache
#undef g_c3d_flush_svc
#define g_c3d_flush_svc C3D_JOB_PART_MUST_NOT_USE_g_c3d_flush_svc
#undef g_c3d_flush_calls
#define g_c3d_flush_calls C3D_JOB_PART_MUST_NOT_USE_g_c3d_flush_calls
#undef g_c3d_flush_ticks
#define g_c3d_flush_ticks C3D_JOB_PART_MUST_NOT_USE_g_c3d_flush_ticks
#undef g_c3d_flush_fails
#define g_c3d_flush_fails C3D_JOB_PART_MUST_NOT_USE_g_c3d_flush_fails
#undef hwlog_printf
#define hwlog_printf C3D_JOB_PART_MUST_NOT_USE_hwlog_printf
#undef C3D_TexBind
#define C3D_TexBind C3D_JOB_PART_MUST_NOT_USE_C3D_TexBind
#undef C3D_FrameBegin
#define C3D_FrameBegin C3D_JOB_PART_MUST_NOT_USE_C3D_FrameBegin
#undef C3D_FrameEnd
#define C3D_FrameEnd C3D_JOB_PART_MUST_NOT_USE_C3D_FrameEnd
#undef C3D_RenderTargetClear
#define C3D_RenderTargetClear C3D_JOB_PART_MUST_NOT_USE_C3D_RenderTargetClear
#undef C3D_DrawElements
#define C3D_DrawElements C3D_JOB_PART_MUST_NOT_USE_C3D_DrawElements
#undef C3D_DrawArrays
#define C3D_DrawArrays C3D_JOB_PART_MUST_NOT_USE_C3D_DrawArrays
#undef hw_pmuph_mark
#define hw_pmuph_mark C3D_JOB_PART_MUST_NOT_USE_hw_pmuph_mark
#undef g_cfg
#define g_cfg C3D_JOB_PART_MUST_NOT_USE_g_cfg
#undef g_hud_under_nb
#define g_hud_under_nb C3D_JOB_PART_MUST_NOT_USE_g_hud_under_nb
#undef bottom_c3d_game_bg
#define bottom_c3d_game_bg C3D_JOB_PART_MUST_NOT_USE_bottom_c3d_game_bg
#undef g_target_r
#define g_target_r C3D_JOB_PART_MUST_NOT_USE_g_target_r
#undef g_s3d_state
#define g_s3d_state C3D_JOB_PART_MUST_NOT_USE_g_s3d_state
#undef g_s3d_cls
#define g_s3d_cls C3D_JOB_PART_MUST_NOT_USE_g_s3d_cls
#undef g_unif_stereo
#define g_unif_stereo C3D_JOB_PART_MUST_NOT_USE_g_unif_stereo
#undef g_s3d_filter
#define g_s3d_filter C3D_JOB_PART_MUST_NOT_USE_g_s3d_filter
#undef g_s3d_slider
#define g_s3d_slider C3D_JOB_PART_MUST_NOT_USE_g_s3d_slider
#undef g_s3d_job
#define g_s3d_job C3D_JOB_PART_MUST_NOT_USE_g_s3d_job
#undef g_s3d_menus_job
#define g_s3d_menus_job C3D_JOB_PART_MUST_NOT_USE_g_s3d_menus_job
#undef g_s3d_moved
#define g_s3d_moved C3D_JOB_PART_MUST_NOT_USE_g_s3d_moved
#undef g_s3d_eye
#define g_s3d_eye C3D_JOB_PART_MUST_NOT_USE_g_s3d_eye
#undef g_s3d_vec
#define g_s3d_vec C3D_JOB_PART_MUST_NOT_USE_g_s3d_vec
#undef g_s3d_left_lim
#define g_s3d_left_lim C3D_JOB_PART_MUST_NOT_USE_g_s3d_left_lim
#undef g_s3d_stop
#define g_s3d_stop C3D_JOB_PART_MUST_NOT_USE_g_s3d_stop
#undef g_s3d_pair_shown
#define g_s3d_pair_shown C3D_JOB_PART_MUST_NOT_USE_g_s3d_pair_shown
#undef g_s3d_lcd
#define g_s3d_lcd C3D_JOB_PART_MUST_NOT_USE_g_s3d_lcd
#undef g_s3d_lines
#define g_s3d_lines C3D_JOB_PART_MUST_NOT_USE_g_s3d_lines
#undef g_s3d_prev_pair
#define g_s3d_prev_pair C3D_JOB_PART_MUST_NOT_USE_g_s3d_prev_pair
#undef g_s3d_prev_px
#define g_s3d_prev_px C3D_JOB_PART_MUST_NOT_USE_g_s3d_prev_px
#undef g_s3e
#define g_s3e C3D_JOB_PART_MUST_NOT_USE_g_s3e
#undef g_prog3d
#define g_prog3d C3D_JOB_PART_MUST_NOT_USE_g_prog3d
#undef g_dvlb3d
#define g_dvlb3d C3D_JOB_PART_MUST_NOT_USE_g_dvlb3d
#undef g_unif_eye
#define g_unif_eye C3D_JOB_PART_MUST_NOT_USE_g_unif_eye
#undef g_s3d_shown_verts
#define g_s3d_shown_verts C3D_JOB_PART_MUST_NOT_USE_g_s3d_shown_verts
#undef g_s3d_touched
#define g_s3d_touched C3D_JOB_PART_MUST_NOT_USE_g_s3d_touched
#undef g_s3d_split_ok
#define g_s3d_split_ok C3D_JOB_PART_MUST_NOT_USE_g_s3d_split_ok
#undef g_s3d_work
#define g_s3d_work C3D_JOB_PART_MUST_NOT_USE_g_s3d_work
#undef g_s3d_nsplit
#define g_s3d_nsplit C3D_JOB_PART_MUST_NOT_USE_g_s3d_nsplit
#undef g_s3d_zc_job
#define g_s3d_zc_job C3D_JOB_PART_MUST_NOT_USE_g_s3d_zc_job
#undef g_s3d_pop_job
#define g_s3d_pop_job C3D_JOB_PART_MUST_NOT_USE_g_s3d_pop_job
#undef g_s3d_sfull_job
#define g_s3d_sfull_job C3D_JOB_PART_MUST_NOT_USE_g_s3d_sfull_job
#undef g_s3d_post_px
#define g_s3d_post_px C3D_JOB_PART_MUST_NOT_USE_g_s3d_post_px
#undef g_s3d_post_have
#define g_s3d_post_have C3D_JOB_PART_MUST_NOT_USE_g_s3d_post_have
#undef g_s3d_cull_last
#define g_s3d_cull_last C3D_JOB_PART_MUST_NOT_USE_g_s3d_cull_last
#undef g_s3d_resumed
#define g_s3d_resumed C3D_JOB_PART_MUST_NOT_USE_g_s3d_resumed
#undef g_s3p
#define g_s3p C3D_JOB_PART_MUST_NOT_USE_g_s3p
#undef g_s3s
#define g_s3s C3D_JOB_PART_MUST_NOT_USE_g_s3s
#undef s3d_post
#define s3d_post C3D_JOB_PART_MUST_NOT_USE_s3d_post
#undef s3d_full_px
#define s3d_full_px C3D_JOB_PART_MUST_NOT_USE_s3d_full_px
#undef s3d_cull_xpad
#define s3d_cull_xpad C3D_JOB_PART_MUST_NOT_USE_s3d_cull_xpad
#undef top_pic_mode
#define top_pic_mode C3D_JOB_PART_MUST_NOT_USE_top_pic_mode
#undef top_mode_change
#define top_mode_change C3D_JOB_PART_MUST_NOT_USE_top_mode_change
#undef top_back_pic
#define top_back_pic C3D_JOB_PART_MUST_NOT_USE_top_back_pic
#undef top_fb_lost
#define top_fb_lost C3D_JOB_PART_MUST_NOT_USE_top_fb_lost
#undef top_fb_black
#define top_fb_black C3D_JOB_PART_MUST_NOT_USE_top_fb_black
#undef g_fb_pic
#define g_fb_pic C3D_JOB_PART_MUST_NOT_USE_g_fb_pic
#undef g_top_mode
#define g_top_mode C3D_JOB_PART_MUST_NOT_USE_g_top_mode
#undef g_s3d_dwell
#define g_s3d_dwell C3D_JOB_PART_MUST_NOT_USE_g_s3d_dwell
#undef g_s3d_full
#define g_s3d_full C3D_JOB_PART_MUST_NOT_USE_g_s3d_full
#undef g_s3d_ask
#define g_s3d_ask C3D_JOB_PART_MUST_NOT_USE_g_s3d_ask
#undef s3d_full_want
#define s3d_full_want C3D_JOB_PART_MUST_NOT_USE_s3d_full_want
#undef g_target_eye
#define g_target_eye C3D_JOB_PART_MUST_NOT_USE_g_target_eye
#undef g_left_out
#define g_left_out C3D_JOB_PART_MUST_NOT_USE_g_left_out
#undef top_left_link
#define top_left_link C3D_JOB_PART_MUST_NOT_USE_top_left_link
#undef s3d_sample
#define s3d_sample C3D_JOB_PART_MUST_NOT_USE_s3d_sample
#undef gfxSet3D
#define gfxSet3D C3D_JOB_PART_MUST_NOT_USE_gfxSet3D
#undef osGet3DSliderState
#define osGet3DSliderState C3D_JOB_PART_MUST_NOT_USE_osGet3DSliderState
#else
#undef C3D_JOB_PART_OPEN
#pragma pop_macro("get_tex")
#pragma pop_macro("get_tex_whole")
#pragma pop_macro("get_tex_body")
#pragma pop_macro("tex_evict_old")
#pragma pop_macro("yuv_decode")
#pragma pop_macro("frame_clobbered")
#pragma pop_macro("g_tex")
#pragma pop_macro("g_use_counter")
#pragma pop_macro("g_render_use")
#pragma pop_macro("g_inflight_use")
#pragma pop_macro("g_gpu_busy")
#pragma pop_macro("g_pending")
#pragma pop_macro("g_held")
#pragma pop_macro("g_pend_verts")
#pragma pop_macro("g_flight_verts")
#pragma pop_macro("g_frame_verts")
#pragma pop_macro("g_pend_strips")
#pragma pop_macro("g_flight_strips")
#pragma pop_macro("g_frame_strips")
#pragma pop_macro("g_hud_mode")
#pragma pop_macro("bottom_c3d_live")
#pragma pop_macro("g_st")
#pragma pop_macro("render_stats")
#pragma pop_macro("g_batches")
#pragma pop_macro("g_nbatches")
#pragma pop_macro("g_nverts")
#pragma pop_macro("g_gb")
#pragma pop_macro("g_build")
#pragma pop_macro("g_hudv")
#pragma pop_macro("g_hudb")
#pragma pop_macro("g_hud_nb")
#pragma pop_macro("g_hud_w")
#pragma pop_macro("g_hud_h")
#pragma pop_macro("g_hud_name")
#pragma pop_macro("g_hud_fade_b")
#pragma pop_macro("g_hud_flags")
#pragma pop_macro("g_pic_memo")
#pragma pop_macro("g_hud_info")
#pragma pop_macro("g_hud_shown")
#pragma pop_macro("g_early")
#pragma pop_macro("g_early_mode")
#pragma pop_macro("g_early_no")
#pragma pop_macro("g_dark_front")
#pragma pop_macro("g_flip_t0")
#pragma pop_macro("g_eswap")
#pragma pop_macro("g_frame_t0")
#pragma pop_macro("g_hud_build")
#pragma pop_macro("g_hud_polys")
#pragma pop_macro("g_zmin")
#pragma pop_macro("g_zscale")
#pragma pop_macro("g_pt_ref")
#pragma pop_macro("g_fog_color")
#pragma pop_macro("g_fog_dens")
#pragma pop_macro("g_fog_vis")
#pragma pop_macro("g_fog_step")
#pragma pop_macro("g_xform")
#pragma pop_macro("g_fogt")
#pragma pop_macro("g_frame_w")
#pragma pop_macro("g_frame_h")
#pragma pop_macro("g_rt_tex")
#pragma pop_macro("g_rt_tris")
#pragma pop_macro("g_hud_ticks")
#pragma pop_macro("c3d_flush")
#pragma pop_macro("c3d_flush_raw")
#pragma pop_macro("c3d_flush_tex")
#pragma pop_macro("GSPGPU_FlushDataCache")
#pragma pop_macro("svcFlushProcessDataCache")
#pragma pop_macro("g_c3d_flush_svc")
#pragma pop_macro("g_c3d_flush_calls")
#pragma pop_macro("g_c3d_flush_ticks")
#pragma pop_macro("g_c3d_flush_fails")
#pragma pop_macro("hwlog_printf")
#pragma pop_macro("C3D_TexBind")
#pragma pop_macro("C3D_FrameBegin")
#pragma pop_macro("C3D_FrameEnd")
#pragma pop_macro("C3D_RenderTargetClear")
#pragma pop_macro("C3D_DrawElements")
#pragma pop_macro("C3D_DrawArrays")
#pragma pop_macro("hw_pmuph_mark")
#pragma pop_macro("g_cfg")
#pragma pop_macro("g_hud_under_nb")
#pragma pop_macro("bottom_c3d_game_bg")
#pragma pop_macro("g_target_r")
#pragma pop_macro("g_s3d_state")
#pragma pop_macro("g_s3d_cls")
#pragma pop_macro("g_unif_stereo")
#pragma pop_macro("g_s3d_filter")
#pragma pop_macro("g_s3d_slider")
#pragma pop_macro("g_s3d_job")
#pragma pop_macro("g_s3d_menus_job")
#pragma pop_macro("g_s3d_moved")
#pragma pop_macro("g_s3d_eye")
#pragma pop_macro("g_s3d_vec")
#pragma pop_macro("g_s3d_left_lim")
#pragma pop_macro("g_s3d_stop")
#pragma pop_macro("g_s3d_pair_shown")
#pragma pop_macro("g_s3d_lcd")
#pragma pop_macro("g_s3d_lines")
#pragma pop_macro("g_s3d_prev_pair")
#pragma pop_macro("g_s3d_prev_px")
#pragma pop_macro("g_s3e")
#pragma pop_macro("g_prog3d")
#pragma pop_macro("g_dvlb3d")
#pragma pop_macro("g_unif_eye")
#pragma pop_macro("g_s3d_shown_verts")
#pragma pop_macro("g_s3d_touched")
#pragma pop_macro("g_s3d_split_ok")
#pragma pop_macro("g_s3d_work")
#pragma pop_macro("g_s3d_nsplit")
#pragma pop_macro("g_s3d_zc_job")
#pragma pop_macro("g_s3d_pop_job")
#pragma pop_macro("g_s3d_sfull_job")
#pragma pop_macro("g_s3d_post_px")
#pragma pop_macro("g_s3d_post_have")
#pragma pop_macro("g_s3d_cull_last")
#pragma pop_macro("g_s3d_resumed")
#pragma pop_macro("g_s3p")
#pragma pop_macro("g_s3s")
#pragma pop_macro("s3d_post")
#pragma pop_macro("s3d_full_px")
#pragma pop_macro("s3d_cull_xpad")
#pragma pop_macro("top_pic_mode")
#pragma pop_macro("top_mode_change")
#pragma pop_macro("top_back_pic")
#pragma pop_macro("top_fb_lost")
#pragma pop_macro("top_fb_black")
#pragma pop_macro("g_fb_pic")
#pragma pop_macro("g_top_mode")
#pragma pop_macro("g_s3d_dwell")
#pragma pop_macro("g_s3d_full")
#pragma pop_macro("g_s3d_ask")
#pragma pop_macro("s3d_full_want")
#pragma pop_macro("g_target_eye")
#pragma pop_macro("g_left_out")
#pragma pop_macro("top_left_link")
#pragma pop_macro("s3d_sample")
#pragma pop_macro("gfxSet3D")
#pragma pop_macro("osGet3DSliderState")
#include "core/video/job_part.h"
#endif
