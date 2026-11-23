/* Opens and closes a "job part" of a source file: code that runs on the render job's thread (docs/design/fast-apps.md
 * "Render job"), later than the STARTRENDER it belongs to, while the guest runs on. It may not read the guest's
 * memory, the Holly registers, the log, or the settings the emulation thread snapshots for it.
 *
 * Include this file where the part begins and again where it ends (no include guard: the second inclusion is the
 * end). Between the two, the names of those accessors are macros that expand to an undeclared identifier, so
 * using one is a compile error that names it; the originals come back at the end (push_macro/pop_macro work
 * whether the name was a macro or a function). Names the file that includes it does not have are harmless.
 * The tools/research/ta_sort_check.c build includes ta.c whole and so gets the same checks. */
#ifndef JOB_PART_OPEN
#define JOB_PART_OPEN
#pragma push_macro("sa_rd8")
#pragma push_macro("sa_rd16")
#pragma push_macro("sa_rd32")
#pragma push_macro("sa_rd")
#pragma push_macro("holly_reg_ptr")
#pragma push_macro("vram_map32")
#pragma push_macro("g_ram")
#pragma push_macro("g_vram")
#pragma push_macro("g_aram")
#pragma push_macro("dc_log")
#pragma push_macro("dc_stats")
#pragma push_macro("g_ta_tsort")
#pragma push_macro("g_ta_tlocal")
#pragma push_macro("emu_where_set")
#pragma push_macro("sh4_fpu_host_begin")
#pragma push_macro("ta_alloc_failed")
#pragma push_macro("g_cur")
#pragma push_macro("g_ctx")
#pragma push_macro("g_frame")
#pragma push_macro("g_slot")
#pragma push_macro("g_slot_cur")
#pragma push_macro("pvr_hud_boss_name")
#pragma push_macro("pvr_hud_field_rings")
#pragma push_macro("pvr_hud_sprite")
#pragma push_macro("bottom_bar_marker")
#pragma push_macro("stage_progress")
#pragma push_macro("pvr_hud_menus")
#undef sa_rd8
#define sa_rd8 JOB_PART_MUST_NOT_USE_sa_rd8
#undef sa_rd16
#define sa_rd16 JOB_PART_MUST_NOT_USE_sa_rd16
#undef sa_rd32
#define sa_rd32 JOB_PART_MUST_NOT_USE_sa_rd32
#undef sa_rd
#define sa_rd JOB_PART_MUST_NOT_USE_sa_rd
#undef holly_reg_ptr
#define holly_reg_ptr JOB_PART_MUST_NOT_USE_holly_reg_ptr
#undef vram_map32
#define vram_map32 JOB_PART_MUST_NOT_USE_vram_map32
#undef g_ram
#define g_ram JOB_PART_MUST_NOT_USE_g_ram
#undef g_vram
#define g_vram JOB_PART_MUST_NOT_USE_g_vram
#undef g_aram
#define g_aram JOB_PART_MUST_NOT_USE_g_aram
#undef dc_log
#define dc_log JOB_PART_MUST_NOT_USE_dc_log
#undef dc_stats
#define dc_stats JOB_PART_MUST_NOT_USE_dc_stats
#undef g_ta_tsort
#define g_ta_tsort JOB_PART_MUST_NOT_USE_g_ta_tsort
#undef g_ta_tlocal
#define g_ta_tlocal JOB_PART_MUST_NOT_USE_g_ta_tlocal
#undef emu_where_set
#define emu_where_set JOB_PART_MUST_NOT_USE_emu_where_set
#undef sh4_fpu_host_begin
#define sh4_fpu_host_begin JOB_PART_MUST_NOT_USE_sh4_fpu_host_begin
#undef ta_alloc_failed
#define ta_alloc_failed JOB_PART_MUST_NOT_USE_ta_alloc_failed
#undef g_cur
#define g_cur JOB_PART_MUST_NOT_USE_g_cur
#undef g_ctx
#define g_ctx JOB_PART_MUST_NOT_USE_g_ctx
#undef g_frame
#define g_frame JOB_PART_MUST_NOT_USE_g_frame
#undef g_slot
#define g_slot JOB_PART_MUST_NOT_USE_g_slot
#undef g_slot_cur
#define g_slot_cur JOB_PART_MUST_NOT_USE_g_slot_cur
#undef pvr_hud_boss_name
#define pvr_hud_boss_name JOB_PART_MUST_NOT_USE_pvr_hud_boss_name
#undef pvr_hud_field_rings
#define pvr_hud_field_rings JOB_PART_MUST_NOT_USE_pvr_hud_field_rings
#undef pvr_hud_sprite
#define pvr_hud_sprite JOB_PART_MUST_NOT_USE_pvr_hud_sprite
#undef bottom_bar_marker
#define bottom_bar_marker JOB_PART_MUST_NOT_USE_bottom_bar_marker
#undef stage_progress
#define stage_progress JOB_PART_MUST_NOT_USE_stage_progress
#undef pvr_hud_menus
#define pvr_hud_menus JOB_PART_MUST_NOT_USE_pvr_hud_menus
#else
#undef JOB_PART_OPEN
#pragma pop_macro("sa_rd8")
#pragma pop_macro("sa_rd16")
#pragma pop_macro("sa_rd32")
#pragma pop_macro("sa_rd")
#pragma pop_macro("holly_reg_ptr")
#pragma pop_macro("vram_map32")
#pragma pop_macro("g_ram")
#pragma pop_macro("g_vram")
#pragma pop_macro("g_aram")
#pragma pop_macro("dc_log")
#pragma pop_macro("dc_stats")
#pragma pop_macro("g_ta_tsort")
#pragma pop_macro("g_ta_tlocal")
#pragma pop_macro("emu_where_set")
#pragma pop_macro("sh4_fpu_host_begin")
#pragma pop_macro("ta_alloc_failed")
#pragma pop_macro("g_cur")
#pragma pop_macro("g_ctx")
#pragma pop_macro("g_frame")
#pragma pop_macro("g_slot")
#pragma pop_macro("g_slot_cur")
#pragma pop_macro("pvr_hud_boss_name")
#pragma pop_macro("pvr_hud_field_rings")
#pragma pop_macro("pvr_hud_sprite")
#pragma pop_macro("bottom_bar_marker")
#pragma pop_macro("stage_progress")
#pragma pop_macro("pvr_hud_menus")
#endif
