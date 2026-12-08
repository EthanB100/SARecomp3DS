#pragma once
/* Stereo 3D: the command-buffer arithmetic of a 3D pair (pvr_c3d.c, "the second eye"). Pure (tests/s3d_gpu_check.c).
 *
 * A pair is drawn in one C3D frame and one command list: per eye citro3d's preamble (the target, the scissor, the
 * eye's uniform, the background quad), then the batch words. The batch words S do not depend on the eye (the class
 * vectors are the right eye's, the shader multiplies them by the eye's sign: pvr_gpu3d.v.pica), so the right eye's
 * batch words are a copy of the left eye's. The left eye may use half of what is left once the right eye's preamble,
 * the bottom pass and C3D_FrameEnd are kept; the copy is at most that long, so it always fits after the right
 * preamble. */
#include <stdint.h>

#define S3D_PRE_WORDS 1024u /* kept for the right eye's citro3d preamble (as the first version did) */
#define S3D_END_WORDS 256u  /* kept for C3D_FrameEnd (as main's batch loop keeps) */

/* The left eye's share of the command buffer in words (its preamble and its batch words), from free_words (the words
 * free before the left eye's preamble) and keep_words (the bottom pass's reserve). 0: no room for a pair (a share
 * smaller than one preamble), the frame is drawn with one eye. Each preamble is at most S3D_PRE_WORDS. */
static inline uint32_t s3d_left_share(uint32_t free_words, uint32_t keep_words) {
    int64_t room = (int64_t)free_words - (int64_t)S3D_PRE_WORDS - (int64_t)keep_words - (int64_t)S3D_END_WORDS;
    if (room / 2 < (int64_t)S3D_PRE_WORDS) return 0u;
    return (uint32_t)(room / 2);
}

/* Whether a copy of s_words fits in free_words (the words free after the right eye's preamble) with keep_words and
 * C3D_FrameEnd's words kept. */
static inline int s3d_copy_fits(uint32_t free_words, uint32_t s_words, uint32_t keep_words) {
    return (uint64_t)s_words + keep_words + S3D_END_WORDS <= free_words;
}

/* The eye's uniform: (e, 0, 0, 0), e = -1 left, +1 right (the sign of pvr_s3d_vectors' eye). */
static inline float s3d_eye_sign(int right) { return right ? 1.0f : -1.0f; }
