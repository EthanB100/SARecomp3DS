#pragma once
/* Stereo 3D, the cut at the pop-out limit in the 3DS render job (docs/design/stereo-3d.md "In the 3DS app"): the
 * build's working memory and the batch kinds the cut adds. Included by pvr_c3d.c and by tests/s3d_cutloop_check.c. */
#include "core/types.h"
#include "core/video/pvr_s3d_cut.h"

/* Batch.s3dv: 0 every batch but these; S3DV_PIECES the pieces of cut triangles (drawn in a pair only; their vertices in
 * the build set's split buffer, base 0); S3DV_PARENTS the same triangles whole (drawn with one eye only) */
#define S3DV_PIECES 1
#define S3DV_PARENTS 2
#define S3D_MAX_POLYS (64u * 1024u) /* = pvr_c3d.c's RJ_MAX_POLYS */

/* Stereo 3D, the cut at the pop-out limit (core/video/pvr_s3d_cut.h): a build's working memory, one per target (the
 * renderer's and the verify mode's shadow, which build at the same time), never on a stack (the cutter's context
 * alone is about 63 KB; the render job's stack is 64 KB). */
#define S3D_DRAWN_BITS (256u * 1024u) /* the TA's triangle limit (ta.c TA_MAX_TRIS): the focus's drawn-triangle map */
typedef struct S3dWork {
    PvrS3dCut cut;                                  /* the cutter's context: its pieces' vertices and indices */
    u16 pend_piece[PVR_S3D_CUT_PIECES * 3];         /* pieces not yet written (indices into the split buffer) */
    u16 pend_parent[PVR_S3D_CUT_TRIS * 3];          /* their parents (indices from the batch's base) */
    u8 cross[S3D_MAX_POLYS];                        /* per polygon: a WORLD polygon whose 1/w range crosses the knee */
    u8 drawn[S3D_DRAWN_BITS / 8];                   /* the focus: triangles in the draw order */
} S3dWork;

