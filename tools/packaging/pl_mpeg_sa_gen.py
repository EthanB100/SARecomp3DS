"""Derive source/core/natives/pl_mpeg_sa.h (pl_mpeg adapted for this project) from third_party/pl_mpeg/pl_mpeg.h.

usage: python -I tools/packaging/pl_mpeg_sa_gen.py third_party/pl_mpeg/pl_mpeg.h source/core/natives/pl_mpeg_sa.h
Replaces whole functions (found by their signature line, ended by the matching brace)."""
import sys

src = open(sys.argv[1], encoding='utf-8').read()

HEADER = '''/* pl_mpeg_sa.h: pl_mpeg adapted for the Sonic Adventure 3DS port's native movie decoding
 * (source/core/natives/movie_native.c). Generated from third_party/pl_mpeg/pl_mpeg.h (commit c871f2be).
 * pl_mpeg's code stays under its MIT license (the notice is in third_party/pl_mpeg/README.md); the replacements below
 * are this project's, under its GPL-2.0-or-later, so this file as a whole is GPL-2.0-or-later. It is made by replacing:
 *  - plm_buffer_read, plm_buffer_read_vlc: a 32-bit big-endian window when 4 bytes are left (pl_mpeg
 *    reads bit by bit), the original code otherwise;
 *  - plm_video_process_macroblock: motion compensation rounded as the game's own movie pictures are
 *    (MOVIE.BIN's decoder, in its two modes; plm_video_t.sa_mc2 picks the second): per 8-pixel row of an
 *    8x8 block, half-pel averages (x + y + t) >> 1 with t of pixel 0 = 1 and t of pixel k+1 = the bit pixel
 *    k's shift dropped; the two-dimensional half-pel as the average of the pixel and its lower-right
 *    neighbour (first mode: the boot movies) or (a + b + c + d + 2) >> 2 of the four (second mode: the
 *    story movies); bidirectional (f + b + 1) >> 1; four pixels per word (mpeg_swar.h);
 *  - plm_video_decode_block: the game decoder's dequantisation (((2|l| + k) * scale * W) >> 4, (x - 1) | 1,
 *    then the sign; no clamp) and its DC-only rounding (|dc| + 4) >> 3 with the sign; the DCT
 *    coefficient VLC through an 8-bit table; in the first mode pl_mpeg's IDCT (the same arithmetic)
 *    skipping empty columns and rows, in the second an IDCT accurate to about 1e-5 (plm_sa_idct_flt: the
 *    transform's definition in single-precision floating point, each eight-point pass split by the basis's
 *    mirror symmetry), rounded half up and limited to -256..255; both write straight to the picture (set, or
 *    added with saturation);
 *  - plm_video_decode_macroblock: a macroblock in front of the picture is refused as one behind it is.
 * The rounding rules are behaviour, measured against the pictures of the game's decoder (they come close, not
 * bit-exact: the worst picture of movie1 is 52.25 dB PSNR; in the second mode every motion-compensated pixel
 * matches and the IDCT differs by 1 or 2 here and there; the worst picture of three story movies is 78.37 dB);
 * the code is pl_mpeg's (its IDCT rearranged in plm_sa_idct_put) but for the second mode's IDCT, which is this
 * project's, written from the transform's definition.
 * Do not edit by hand: change tools/packaging/pl_mpeg_sa_gen.py and regenerate. */
'''

def replace_func(s, signature, body):
    i = s.index(signature)
    j = s.index('{', i)
    depth = 0
    k = j
    while True:
        if s[k] == '{':
            depth += 1
        elif s[k] == '}':
            depth -= 1
            if depth == 0:
                break
        k += 1
    return s[:i] + body + s[k + 1:]

READ = r'''int plm_buffer_read(plm_buffer_t *self, int count) {
	if (count > 0 && count <= 24 && (self->length << 3) - self->bit_index >= 32) {
		const uint8_t *p = self->bytes + (self->bit_index >> 3);
		uint32_t w; memcpy(&w, p, 4); w = __builtin_bswap32(w);  /* big-endian, one unaligned load */
		w <<= (self->bit_index & 7);
		self->bit_index += count;
		return (int)(w >> (32 - count));
	}
	if (!plm_buffer_has(self, count)) {
		return 0;
	}

	int value = 0;
	while (count) {
		int current_byte = self->bytes[self->bit_index >> 3];

		int remaining = 8 - (self->bit_index & 7); // Remaining bits in byte
		int read = remaining < count ? remaining : count; // Bits in self run
		int shift = remaining - read;
		int mask = (0xff >> (8 - read));

		value = (value << read) | ((current_byte & (mask << shift)) >> shift);

		self->bit_index += read;
		count -= read;
	}

	return value;
}'''

VLC = r'''int16_t plm_buffer_read_vlc(plm_buffer_t *self, const plm_vlc_t *table) {
	if ((self->length << 3) - self->bit_index >= 32) {
		const uint8_t *p = self->bytes + (self->bit_index >> 3);
		uint32_t w; memcpy(&w, p, 4); w = __builtin_bswap32(w);  /* big-endian, one unaligned load */
		w <<= (self->bit_index & 7);  /* at least 25 valid bits; MPEG-1 codes are 17 at most */
		plm_vlc_t state = table[w >> 31];
		int used = 1;
		while (state.index > 0 && used < 25) {
			state = table[state.index + ((w >> (31 - used)) & 1)];
			used++;
		}
		self->bit_index += used;
		return state.value;
	}
	plm_vlc_t state = {0, 0};
	do {
		state = table[state.index + plm_buffer_read(self, 1)];
	} while (state.index > 0);
	return state.value;
}'''

MC = r'''void plm_video_process_macroblock(
	plm_video_t *self, uint8_t *s, uint8_t *d,
	int motion_h, int motion_v, int block_size, int interpolate
) {
	int dw = self->mb_width * block_size;

	int hp = motion_h >> 1;
	int vp = motion_v >> 1;
	int odd_h = (motion_h & 1) == 1;
	int odd_v = (motion_v & 1) == 1;

	unsigned int si = ((self->mb_row * block_size) + vp) * dw + (self->mb_col * block_size) + hp;
	unsigned int di = (self->mb_row * dw + self->mb_col) * block_size;

	unsigned int max_address = (dw * (self->mb_height * block_size - block_size + 1) - block_size);
	if (si > max_address || di > max_address) {
		return; // corrupt video
	}
	/* as the game: the second source is the right neighbour (h), the one below (v) or below right (h and v) */
	const uint8_t *a = s + si;
	const uint8_t *b = a + (odd_v ? dw : 0) + odd_h;
	uint8_t *o = d + di;
	const uint32_t K = 0x01010101u;
	const int avg = odd_h | odd_v;
	const int quad = odd_h & odd_v & self->sa_mc2;  /* second mode: the 2-D half-pel of all four */
	for (int y = 0; y < block_size; y++, a += dw, b += dw, o += dw) {
		for (int x = 0; x < block_size; x += 8) {
			uint32_t o0, o1;
			if (quad) {
				o0 = sw_avg4q(sw_ld32(a + x), sw_ld32(a + x + 1), sw_ld32(a + dw + x), sw_ld32(b + x));
				o1 = sw_avg4q(sw_ld32(a + x + 4), sw_ld32(a + x + 5), sw_ld32(a + dw + x + 4), sw_ld32(b + x + 4));
			} else if (avg) {
				sw_avg8c(sw_ld32(a + x), sw_ld32(b + x), sw_ld32(a + x + 4), sw_ld32(b + x + 4), K, &o0, &o1);
			} else {
				o0 = sw_ld32(a + x);
				o1 = sw_ld32(a + x + 4);
			}
			if (interpolate) {
				o0 = sw_avg4r(sw_ld32(o + x), o0, K);
				o1 = sw_avg4r(sw_ld32(o + x + 4), o1, K);
			}
			sw_st32(o + x, o0);
			sw_st32(o + x + 4, o1);
		}
	}
}'''


HELPERS = r'''
/* ---- added for the SA port (see the header comment) ---------------------------------------------- */

/* The DCT coefficient VLC: one lookup of the next 8 bits, then pl_mpeg's tree for longer codes. */
typedef struct { uint16_t value; int16_t node; uint8_t len; } plm_sa_vlc8_t;
static plm_sa_vlc8_t PLM_SA_DCT8[256];
static int plm_sa_dct8_ready;
static void plm_sa_dct8_init(void) {
	const plm_vlc_t *t = (const plm_vlc_t *)PLM_VIDEO_DCT_COEFF;
	for (int b = 0; b < 256; b++) {
		plm_vlc_t st = t[b >> 7];
		int used = 1;
		while (st.index > 0 && used < 8) {
			st = t[st.index + ((b >> (7 - used)) & 1)];
			used++;
		}
		PLM_SA_DCT8[b].value = (uint16_t)st.value;
		PLM_SA_DCT8[b].node = st.index;
		PLM_SA_DCT8[b].len = (uint8_t)(st.index > 0 ? 0 : used);
	}
	plm_sa_dct8_ready = 1;
}
static inline uint16_t plm_sa_read_dct(plm_buffer_t *self) {
	if ((self->length << 3) - self->bit_index >= 32) {
		const uint8_t *p = self->bytes + (self->bit_index >> 3);
		uint32_t w; memcpy(&w, p, 4); w = __builtin_bswap32(w);  /* big-endian, one unaligned load */
		w <<= (self->bit_index & 7);
		const plm_sa_vlc8_t e = PLM_SA_DCT8[w >> 24];
		if (e.len) {
			self->bit_index += e.len;
			return e.value;
		}
		const plm_vlc_t *t = (const plm_vlc_t *)PLM_VIDEO_DCT_COEFF;
		plm_vlc_t st = t[e.node + ((w >> 23) & 1)];
		int used = 9;
		while (st.index > 0 && used < 25) {
			st = t[st.index + ((w >> (31 - used)) & 1)];
			used++;
		}
		self->bit_index += used;
		return (uint16_t)st.value;
	}
	return plm_buffer_read_vlc_uint(self, PLM_VIDEO_DCT_COEFF);
}

#if defined(__ARM_FEATURE_SAT) && __ARM_FEATURE_SAT
#include <arm_acle.h>
static inline uint8_t plm_sa_clamp(int n) { return (uint8_t)__usat(n, 8); }
#else
static inline uint8_t plm_sa_clamp(int n) { return (uint8_t)(n < 0 ? 0 : n > 255 ? 255 : n); }
#endif

/* 8x8 destination rows (stride dw) all set to v, or all plus v with saturation (four pixels a word). */
static void plm_sa_fill(uint8_t *d, int dw, int v) {
	const uint32_t w = 0x01010101u * plm_sa_clamp(v);
	for (int y = 0; y < 8; y++, d += dw) { sw_st32(d, w); sw_st32(d + 4, w); }
}
static inline uint32_t plm_sa_addsat8(uint32_t x, int v) {
#if defined(__ARM_FEATURE_SIMD32) && __ARM_FEATURE_SIMD32
	return v >= 0 ? __uqadd8(x, 0x01010101u * (uint32_t)(v > 255 ? 255 : v))
	              : __uqsub8(x, 0x01010101u * (uint32_t)(v < -255 ? 255 : -v));
#else
	uint32_t r = 0;
	for (int k = 0; k < 32; k += 8) r |= (uint32_t)plm_sa_clamp((int)((x >> k) & 0xFF) + v) << k;
	return r;
#endif
}
static void plm_sa_add(uint8_t *d, int dw, int v) {
	for (int y = 0; y < 8; y++, d += dw) {
		sw_st32(d, plm_sa_addsat8(sw_ld32(d), v));
		sw_st32(d + 4, plm_sa_addsat8(sw_ld32(d + 4), v));
	}
}

/* The row pass of plm_sa_idct_put; half = 1: columns 4-7 are zero (inlined with a constant). */
static inline __attribute__((always_inline)) void plm_sa_rows(int *block, uint8_t *d, int dw, int add, const int half) {
	int b1, b3, b4, b6, b7, tmp1, tmp2, m0, x0, x1, x2, x3, x4, y3, y4, y5, y6, y7;
	for (int i = 0; i < 64; i += 8, d += dw) {
		int o[8];
		const int c4 = half ? 0 : block[4 + i], c5 = half ? 0 : block[5 + i];
		const int c6 = half ? 0 : block[6 + i], c7 = half ? 0 : block[7 + i];
		b1 = c4;
		b3 = block[2 + i] + c6;
		b4 = c5 - block[3 + i];
		tmp1 = block[1 + i] + c7;
		tmp2 = block[3 + i] + c5;
		b6 = block[1 + i] - c7;
		b7 = tmp1 + tmp2;
		m0 = block[0 + i];
		x4 = ((b6 * 473 - b4 * 196 + 128) >> 8) - b7;
		x0 = x4 - (((tmp1 - tmp2) * 362 + 128) >> 8);
		x1 = m0 - b1;
		x2 = (((block[2 + i] - c6) * 362 + 128) >> 8) - b3;
		x3 = m0 + b1;
		y3 = x1 + x2;
		y4 = x3 + b3;
		y5 = x1 - x2;
		y6 = x3 - b3;
		y7 = -x0 - ((b4 * 473 + b6 * 196 + 128) >> 8);
		o[0] = (b7 + y4 + 128) >> 8;
		o[1] = (x4 + y3 + 128) >> 8;
		o[2] = (y5 - x0 + 128) >> 8;
		o[3] = (y6 - y7 + 128) >> 8;
		o[4] = (y6 + y7 + 128) >> 8;
		o[5] = (x0 + y5 + 128) >> 8;
		o[6] = (y3 - x4 + 128) >> 8;
		o[7] = (y4 - b7 + 128) >> 8;
		if (add) {
			for (int k = 0; k < 8; k++) d[k] = plm_sa_clamp(d[k] + o[k]);
		} else {
			for (int k = 0; k < 8; k++) d[k] = plm_sa_clamp(o[k]);
		}
	}
}

/* The second mode's IDCT: the inverse DCT by its definition, f(x, y) = 1/4 sum over u, v of C(u) C(v) F(u, v)
 * cos((2x + 1) u pi / 16) cos((2y + 1) v pi / 16), C(0) = 1 / sqrt(2), C(k) = 1, separated into eight-point passes
 * (rows, then columns) in single-precision floating point; the result rounded half up (floor(x + 0.5)) and limited
 * to -256..255 (IEEE 1180), then set, or added with saturation. An eight-point pass, x[n] = sum over u of
 * M(n, u) X[u] with M(n, u) = C(u) / 2 cos((2n + 1) u pi / 16), uses the basis's mirror symmetry,
 * M(7 - n, u) = (-1)^u M(n, u): outputs n and 7 - n are the even coefficients' sum plus and minus the odd
 * coefficients' sum. The odd sums are the 4x4 matrix M(n, 2j + 1) (n, j = 0..3) applied to X1, X3, X5, X7; the
 * even sums split once more the same way (X0 and X4 with M(n, 0) = M(n, 4) up to sign, X2 and X6 with the two
 * constants of M(0, 2) and M(1, 2)). About 1e-5 from the exact transform; the game's own transform is not exact
 * either, and measured against its pictures this agrees about as well as a double-precision one (P6a's note).
 * Every operation is a single IEEE float operation in a fixed order (no fused multiply-add: -ffp-contract=off on
 * both builds), so the PC and the 3DS compute the same pixels. The constants are float literals written by the
 * generator (not computed at run time, no table to set up). block: the dequantised coefficients, not
 * premultiplied; rows_nz: bit i = row i has a coefficient (the other rows are skipped in the row pass). */
static const float PLM_SA_IDCT_ODD[16] = {@IDCT_ODD@};  /* M(n, 2j + 1): n = 0..3 one row each, j = 0..3 */
static inline void plm_sa_idct8(float *p, const int st) {
	const float c0 = @IDCT_C0@, c2 = @IDCT_C2@, c6 = @IDCT_C6@;  /* M(0, 0) = M(0, 4), M(0, 2), M(1, 2) */
	const float x0 = p[0], x1 = p[st], x2 = p[2 * st], x3 = p[3 * st];
	const float x4 = p[4 * st], x5 = p[5 * st], x6 = p[6 * st], x7 = p[7 * st];
	const float s04 = (x0 + x4) * c0, d04 = (x0 - x4) * c0;
	const float s26 = x2 * c2 + x6 * c6, d26 = x2 * c6 - x6 * c2;
	const float e[4] = {s04 + s26, d04 + d26, d04 - d26, s04 - s26};
	for (int n = 0; n < 4; n++) {
		const float *m = PLM_SA_IDCT_ODD + 4 * n;
		const float o = x1 * m[0] + x3 * m[1] + x5 * m[2] + x7 * m[3];
		p[n * st] = e[n] + o;
		p[(7 - n) * st] = e[n] - o;
	}
}
static void plm_sa_idct_flt(const int *block, uint32_t rows_nz, uint8_t *d, int dw, int add) {
	float w[64];
	for (int y = 0; y < 8; y++) {
		float *r = w + y * 8;
		if (!((rows_nz >> y) & 1)) {
			for (int k = 0; k < 8; k++) r[k] = 0.0f;
			continue;
		}
		for (int u = 0; u < 8; u++) r[u] = (float)block[y * 8 + u];
		plm_sa_idct8(r, 1);
	}
	for (int x = 0; x < 8; x++) plm_sa_idct8(w + x, 8);
	for (int y = 0; y < 8; y++, d += dw) {
		for (int x = 0; x < 8; x++) {
			float f = w[y * 8 + x] + 0.5f;
			f = f < -300.0f ? -300.0f : f > 300.0f ? 300.0f : f;
			int r = (int)f;            /* truncation, then down to the floor for a negative fraction */
			if ((float)r > f) r--;
			r = r < -256 ? -256 : r > 255 ? 255 : r;
			d[x] = plm_sa_clamp(add ? d[x] + r : r);
		}
	}
}

/* pl_mpeg's IDCT (same arithmetic, same results), skipping what is zero, written straight to the
 * destination (set, or added with clamping). nz: bit i = column i has a coefficient; ac: bit i = it has
 * one below row 0. */
static void plm_sa_idct_put(int *block, uint32_t nz, uint32_t ac, uint8_t *d, int dw, int add) {
	int b1, b3, b4, b6, b7, tmp1, tmp2, m0, x0, x1, x2, x3, x4, y3, y4, y5, y6, y7;
	for (int i = 0; i < 8; ++i) {
		if (!((nz >> i) & 1)) continue;
		if (!((ac >> i) & 1)) {
			m0 = block[i];
			for (int r = 8; r < 64; r += 8) block[r + i] = m0;
			continue;
		}
		b1 = block[4 * 8 + i];
		b3 = block[2 * 8 + i] + block[6 * 8 + i];
		b4 = block[5 * 8 + i] - block[3 * 8 + i];
		tmp1 = block[1 * 8 + i] + block[7 * 8 + i];
		tmp2 = block[3 * 8 + i] + block[5 * 8 + i];
		b6 = block[1 * 8 + i] - block[7 * 8 + i];
		b7 = tmp1 + tmp2;
		m0 = block[0 * 8 + i];
		x4 = ((b6 * 473 - b4 * 196 + 128) >> 8) - b7;
		x0 = x4 - (((tmp1 - tmp2) * 362 + 128) >> 8);
		x1 = m0 - b1;
		x2 = (((block[2 * 8 + i] - block[6 * 8 + i]) * 362 + 128) >> 8) - b3;
		x3 = m0 + b1;
		y3 = x1 + x2;
		y4 = x3 + b3;
		y5 = x1 - x2;
		y6 = x3 - b3;
		y7 = -x0 - ((b4 * 473 + b6 * 196 + 128) >> 8);
		block[0 * 8 + i] = b7 + y4;
		block[1 * 8 + i] = x4 + y3;
		block[2 * 8 + i] = y5 - x0;
		block[3 * 8 + i] = y6 - y7;
		block[4 * 8 + i] = y6 + y7;
		block[5 * 8 + i] = x0 + y5;
		block[6 * 8 + i] = y3 - x4;
		block[7 * 8 + i] = y4 - b7;
	}
	if (!(nz & 0xFEu)) {  /* only column 0: every row is flat */
		for (int i = 0; i < 64; i += 8, d += dw) {
			const int v = (block[i] + 128) >> 8;
			if (add) {
				sw_st32(d, plm_sa_addsat8(sw_ld32(d), v));
				sw_st32(d + 4, plm_sa_addsat8(sw_ld32(d + 4), v));
			} else {
				const uint32_t w = 0x01010101u * plm_sa_clamp(v);
				sw_st32(d, w); sw_st32(d + 4, w);
			}
		}
		return;
	}
	if (!(nz & 0xF0u)) plm_sa_rows(block, d, dw, add, 1);  /* columns 4-7 empty: the zeros fold away */
	else plm_sa_rows(block, d, dw, add, 0);
}
'''


def patch_block(s):
    sig = 'void plm_video_decode_block(plm_video_t *self, int block) {'
    i = s.index(sig)
    j = s.index('\nvoid plm_video_idct(int *block) {', i)
    f = s[i:j]
    f = f.replace('\tint n = 0;\n',
                  '\tint n = 0;\n\tuint32_t cols_nz = self->macroblock_intra ? 1u : 0u, cols_ac = 0;\n'
                  '\tuint32_t rows_nz = cols_nz;  /* the second mode\'s IDCT */\n'
                  '\tif (!plm_sa_dct8_ready) plm_sa_dct8_init();\n', 1)
    assert 'cols_nz' in f
    old_v = 'plm_buffer_read_vlc_uint(self->buffer, PLM_VIDEO_DCT_COEFF)'
    assert f.count(old_v) == 1
    f = f.replace(old_v, 'plm_sa_read_dct(self->buffer)')
    # the second mode keeps the coefficients as they are (its IDCT is not pl_mpeg's premultiplied one)
    old_dc = '\t\tself->block_data[0] <<= (3 + 5);\n'
    assert f.count(old_dc) == 1
    f = f.replace(old_dc, '\t\tself->block_data[0] <<= self->sa_mc2 ? 3 : 3 + 5;\n')
    old_st = '		self->block_data[de_zig_zagged] = level * PLM_VIDEO_PREMULTIPLIER_MATRIX[de_zig_zagged];\n'
    assert f.count(old_st) == 1
    f = f.replace(old_st, '		self->block_data[de_zig_zagged] =\n'
                  '			self->sa_mc2 ? level : level * PLM_VIDEO_PREMULTIPLIER_MATRIX[de_zig_zagged];\n'
                  '		cols_nz |= 1u << (de_zig_zagged & 7);\n		rows_nz |= 1u << (de_zig_zagged >> 3);\n'
                  '		if (de_zig_zagged >= 8) cols_ac |= 1u << (de_zig_zagged & 7);\n')
    tail = f.index('\tint *s = self->block_data;\n')
    f = f[:tail] + '''	int *s = self->block_data;
	if (self->macroblock_intra && n == 1) {
		plm_sa_fill(d + di, dw, self->sa_mc2 ? (s[0] + 4) >> 3 : (s[0] + 128) >> 8);  /* the same value */
		s[0] = 0;
	}
	else if (n == 1) {
		int lv = self->sa_mc2 ? s[0] : s[0] / PLM_VIDEO_PREMULTIPLIER_MATRIX[0];
		plm_sa_add(d + di, dw, lv < 0 ? -((-lv + 4) >> 3) : (lv + 4) >> 3);  /* as the game: (|dc| + 4) >> 3, sign */
		s[0] = 0;
	}
	else {
		if (self->sa_mc2) {
			plm_sa_idct_flt(s, rows_nz, d + di, dw, !self->macroblock_intra);
		}
		else {
			plm_sa_idct_put(s, cols_nz, cols_ac, d + di, dw, !self->macroblock_intra);
		}
		memset(self->block_data, 0, sizeof(self->block_data));
	}
}
'''
    s = s[:i] + HELPERS + f + s[j:]
    return s


def idct_constants(s):
    """The second mode's IDCT constants (plm_sa_idct8): M(n, u) = C(u) / 2 cos((2n + 1) u pi / 16), C(0) = 1 / sqrt(2),
    computed in double precision, rounded to float and written as literals that round-trip exactly."""
    import math
    import struct

    def m(n, u):
        return (math.sqrt(0.5) if u == 0 else 1.0) * 0.5 * math.cos((2 * n + 1) * u * math.pi / 16)

    def lit(x):
        f = struct.unpack('<f', struct.pack('<f', x))[0]
        t = '%.9g' % f
        t += '' if ('.' in t or 'e' in t) else '.0'
        assert struct.unpack('<f', struct.pack('<f', float(t)))[0] == f
        return t + 'f'

    vals = {
        '@IDCT_ODD@': '\n\t' + ',\n\t'.join(', '.join(lit(m(n, 2 * j + 1)) for j in range(4)) for n in range(4)) + '\n',
        '@IDCT_C0@': lit(m(0, 0)), '@IDCT_C2@': lit(m(0, 2)), '@IDCT_C6@': lit(m(1, 2)),
    }
    # the symmetries the pass relies on (M(n, 4) = +-M(n, 0); M(n, 2) and M(n, 6) are +-c2 or +-c6)
    assert abs(m(0, 4) - m(0, 0)) < 1e-15 and abs(m(1, 6) + m(0, 2)) < 1e-15 and abs(m(0, 6) - m(1, 2)) < 1e-15
    for k, v in vals.items():
        assert s.count(k) == 1, k
        s = s.replace(k, v)
    return s


def patch_block_old(s):
    sig = 'void plm_video_decode_block(plm_video_t *self, int block) {'
    i = s.index(sig)
    j = s.index('\nvoid plm_video_idct(int *block) {', i)
    f = s[i:j]
    old_dq = '''		// Dequantize, oddify, clip
		level = (unsigned)level << 1;
		if (!self->macroblock_intra) {
			level += (level < 0 ? -1 : 1);
		}
		level = (level * self->quantizer_scale * quant_matrix[de_zig_zagged]) >> 4;
		if ((level & 1) == 0) {
			level -= level > 0 ? 1 : -1;
		}
		if (level > 2047) {
			level = 2047;
		}
		else if (level < -2048) {
			level = -2048;
		}
'''
    new_dq = '''		// Dequantize as the game: on the magnitude, (x - 1) | 1, then the sign; no clip
		{
			int neg = level < 0;
			int mag = neg ? -level : level;
			int x = ((2 * mag + (self->macroblock_intra ? 0 : 1)) * self->quantizer_scale * quant_matrix[de_zig_zagged]) >> 4;
			x = (x - 1) | 1;
			level = neg ? -x : x;
		}
'''
    assert f.count(old_dq) == 1, 'dequant block not found'
    f = f.replace(old_dq, new_dq)
    old_dc = '''		if (n == 1) {
			int value = (s[0] + 128) >> 8;
			PLM_BLOCK_SET(d, di, dw, si, 8, 8, plm_clamp(d[di] + value));
			s[0] = 0;
		}'''
    new_dc = '''		if (n == 1) {
			int lv = s[0] / PLM_VIDEO_PREMULTIPLIER_MATRIX[0];  /* as the game: (|dc| + 4) >> 3 with the sign */
			int value = lv < 0 ? -((-lv + 4) >> 3) : (lv + 4) >> 3;
			PLM_BLOCK_SET(d, di, dw, si, 8, 8, plm_clamp(d[di] + value));
			s[0] = 0;
		}'''
    assert f.count(old_dc) == 1, 'dc-only block not found'
    f = f.replace(old_dc, new_dc)
    return s[:i] + f + s[j:]


out = replace_func(src, 'int plm_buffer_read(plm_buffer_t *self, int count) {', READ)
out = replace_func(out, 'int16_t plm_buffer_read_vlc(plm_buffer_t *self, const plm_vlc_t *table) {', VLC)
out = replace_func(out, 'void plm_video_process_macroblock(\n', MC)
out = patch_block_old(out)
out = patch_block(out)
out = idct_constants(out)
# the mode (movie_native.c sets it per picture from the decoder handle; 0, the first mode, after calloc)
fld = '\tint has_sequence_header;\n'
assert out.count(fld) == 1
out = out.replace(fld, fld + '\tint sa_mc2;  /* SA port: the second motion-compensation mode (see the header) */\n')
# a damaged first slice whose first address is no code leaves the address at -1: column -1 of row 0, in front of the frames
bad = '\tif (self->mb_col >= self->mb_width || self->mb_row >= self->mb_height) {\n\t\treturn; // corrupt stream;\n'
assert out.count(bad) == 1
out = out.replace(bad, bad.replace('if (', 'if (self->macroblock_address < 0 || '))
# the SWAR helpers before the implementation
out = out.replace('#ifdef PL_MPEG_IMPLEMENTATION\n', '#ifdef PL_MPEG_IMPLEMENTATION\n#include "mpeg_swar.h"\n', 1)
assert '#include "mpeg_swar.h"' in out
open(sys.argv[2], 'w', encoding='utf-8', newline='\n').write(HEADER + out)
print('written', sys.argv[2])
