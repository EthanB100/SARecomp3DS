/* The renderer's job part (pvr_c3d.c, docs/design/fast-apps.md "Render job"): include this file where it begins and
 * again where it ends (no include guard: the second inclusion is the end), as core/video/job_part.h does for ta.c.
 *
 * Between the two inclusions the names of what only the emulation thread may touch are macros that expand to an
 * undeclared identifier, so using one is a compile error that names it: the texture cache and its lookups, the
 * renderer's E-owned state (the pending frame, the use counters, the HUD mode and the bottom renderer's state),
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
#include "core/video/job_part.h"
#endif
