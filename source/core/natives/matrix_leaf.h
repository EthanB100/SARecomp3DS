#pragma once
/* The matrix library's short routines in a lean form (matrix_leaf.c; docs/design/natives.md, "The matrix library's
 * leaves"). matrix_native.c chooses: a routine whose bit is set in g_mx_leaf runs its ml_ form, which hands every call it
 * does not answer to matrix_native.c's own block, the mx_ function of the same name. */
#include "core/sh4.h"

/* config key leaves (3DS), SA_MX_LEAF (host): a bit for each routine or small group. Read when a block is looked up, so
 * it is set before the guest runs. Exact either way. */
#define ML_PUSH 1       /* the matrix stack's push */
#define ML_POP 2        /* and pop */
#define ML_POINT 4      /* a point through the current matrix */
#define ML_VEC 8        /* a vector */
#define ML_ROT 16       /* rotate about Y, X, Z, and about all three */
#define ML_NORM 32      /* a vector's normalising and its length */
#define ML_MOVE 64      /* translate (two forms) and scale */
#define ML_COPY 128     /* the current matrix stored, loaded; a matrix copied */
#define ML_LOW 256      /* no form of its own: point, vector, translate by a vector, store and load also answer calls with data named
                         * 0x0Cxxxxxx, as a boss's or a stage's own program names it. Read at each of these calls */
#define ML_BUILT 511
extern int g_mx_leaf;

/* the lean forms */
void ml_push(Sh4 *restrict c);
void ml_push_far(Sh4 *restrict c);     /* ml_push for the fast engine, with what mx_push_far does first */
void ml_pop(Sh4 *restrict c);
void ml_calc_point(Sh4 *restrict c);
void ml_calc_vec(Sh4 *restrict c);
void ml_rot_y(Sh4 *restrict c);
void ml_rot_x(Sh4 *restrict c);
void ml_rot_z(Sh4 *restrict c);
void ml_rot_zxy(Sh4 *restrict c);
void ml_normalize(Sh4 *restrict c);
void ml_length(Sh4 *restrict c);
void ml_translate(Sh4 *restrict c);
void ml_translate_v(Sh4 *restrict c);
void ml_scale(Sh4 *restrict c);
void ml_get(Sh4 *restrict c);
void ml_load(Sh4 *restrict c);

/* The called forms of the same text (matrix_called.c), for the whole functions (whole.h WholeCalled): they get the slice, and give
 * back what is left of it. They answer the calls that the lean forms answer, and give WHOLE_REFUSED for the others. */
s32 mc_push(Sh4 *restrict c, s32 left);
s32 mc_push_far(Sh4 *restrict c, s32 left);
s32 mc_pop(Sh4 *restrict c, s32 left);
s32 mc_calc_point(Sh4 *restrict c, s32 left);
s32 mc_calc_vec(Sh4 *restrict c, s32 left);
s32 mc_rot_y(Sh4 *restrict c, s32 left);
s32 mc_rot_x(Sh4 *restrict c, s32 left);
s32 mc_rot_z(Sh4 *restrict c, s32 left);
s32 mc_rot_zxy(Sh4 *restrict c, s32 left);
s32 mc_normalize(Sh4 *restrict c, s32 left);
s32 mc_length(Sh4 *restrict c, s32 left);
s32 mc_translate(Sh4 *restrict c, s32 left);
s32 mc_translate_v(Sh4 *restrict c, s32 left);
s32 mc_scale(Sh4 *restrict c, s32 left);
s32 mc_get(Sh4 *restrict c, s32 left);
s32 mc_load(Sh4 *restrict c, s32 left);

/* matrix_native.c's blocks for the same routines */
void mx_push(Sh4 *restrict c);
void mx_push_loop(Sh4 *restrict c);    /* a push that the sphere query's loop or the search along a line calls */
void mx_pop(Sh4 *restrict c);
void mx_calc_point(Sh4 *restrict c);
void mx_calc_vec(Sh4 *restrict c);
void mx_rot_y(Sh4 *restrict c);
void mx_rot_x(Sh4 *restrict c);
void mx_rot_z(Sh4 *restrict c);
void mx_rot_zxy(Sh4 *restrict c);
void mx_normalize(Sh4 *restrict c);
void mx_length(Sh4 *restrict c);
void mx_translate(Sh4 *restrict c);
void mx_translate_v(Sh4 *restrict c);
void mx_scale(Sh4 *restrict c);
void mx_get(Sh4 *restrict c);
void mx_load(Sh4 *restrict c);
