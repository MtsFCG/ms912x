
#include <linux/types.h>
#include <linux/kernel.h>
#include "ms912x.h"

/*
 * This file is compiled with -mavx2 -O3.
 * We use GCC vector extensions for AVX2 performance in kernel space.
 */
typedef u32 v8si __attribute__ ((vector_size (32)));
/* Same, for loads from addresses that may not be 32-byte aligned */
typedef u32 v8si_u __attribute__ ((vector_size (32), aligned (4)));
typedef u32 v4si_u __attribute__ ((vector_size (16), aligned (1)));

/* Coefficients for RGB to YUV logic, matching ms912x_transfer.c */

static inline u32 ms912x_rgb_to_y(u32 r, u32 g, u32 b)
{
	/* y = (16 << 16) + 16763 * r + 32904 * g + 6391 * b; return y >> 16; */
	return (1048576 + 16763 * r + 32904 * g + 6391 * b) >> 16;
}

static inline u32 ms912x_rgb_to_u(u32 r, u32 g, u32 b)
{
	/* u = (128 << 16) - 9676 * r - 18996 * g + 28672 * b; return u >> 16; */
	return (8388608 - 9676 * r - 18996 * g + 28672 * b) >> 16;
}

static inline u32 ms912x_rgb_to_v(u32 r, u32 g, u32 b)
{
	/* v = (128 << 16) + 28672 * r - 24009 * g - 4663 * b; return v >> 16; */
	return (8388608 + 28672 * r - 24009 * g - 4663 * b) >> 16;
}

/*
 * Processes width pixels from src (XRGB) to dst (YUV422) using AVX2.
 * Hand-written intrinsics ensure the most aggressive vectorization.
 */
void ms912x_xrgb_to_yuv422_avx2(u8 *dst, const u32 *src, int width)
{
	int i;
	int dst_offset = 0;

	const v8si m = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	const v8si even = { 0, 0, 2, 2, 4, 4, 6, 6 };
	const v8si odd = { 1, 1, 3, 3, 5, 5, 7, 7 };
	const v8si next = { 1, 2, 3, 4, 5, 6, 7, 7 };

	/* 8 pixels at a time (32 bytes XRGB -> 16 bytes UYVY), chroma included */
	for (i = 0; i + 8 <= width; i += 8) {
		v8si p = *(const v8si_u *)&src[i];
		v8si r = (p >> 16) & m, g = (p >> 8) & m, b = p & m;
		v8si y = (1048576 + r * 16763 + g * 32904 + b * 6391) >> 16;
		/* Average of each pixel pair, in lanes 0, 2, 4, 6 */
		v8si ra = (__builtin_shuffle(r, even) + __builtin_shuffle(r, odd)) >> 1;
		v8si ga = (__builtin_shuffle(g, even) + __builtin_shuffle(g, odd)) >> 1;
		v8si ba = (__builtin_shuffle(b, even) + __builtin_shuffle(b, odd)) >> 1;
		v8si u = (8388608 - ra * 9676 - ga * 18996 + ba * 28672) >> 16;
		v8si v = (8388608 + ra * 28672 - ga * 24009 - ba * 4663) >> 16;
		/* Lane 2k becomes U | Y0 << 8 | V << 16 | Y1 << 24 */
		v8si w = (u & m) | ((y & m) << 8) | ((v & m) << 16) |
			 (__builtin_shuffle(y, next) << 24);

		*(v4si_u *)(dst + dst_offset) =
			__builtin_shufflevector(w, w, 0, 2, 4, 6);
		dst_offset += 16;
	}

	/* Fallback for remaining pixels */
	for (; i < width; i += 2) {
		u32 p1 = src[i];
		u32 p2 = src[i+1];

		u32 r1 = (p1 >> 16) & 0xFF;
		u32 g1 = (p1 >> 8) & 0xFF;
		u32 b1 = p1 & 0xFF;

		u32 r2 = (p2 >> 16) & 0xFF;
		u32 g2 = (p2 >> 8) & 0xFF;
		u32 b2 = p2 & 0xFF;

		u32 y1 = ms912x_rgb_to_y(r1, g1, b1);
		u32 y2 = ms912x_rgb_to_y(r2, g2, b2);

		u32 r_avg = (r1 + r2) / 2;
		u32 g_avg = (g1 + g2) / 2;
		u32 b_avg = (b1 + b2) / 2;

		u32 u = ms912x_rgb_to_u(r_avg, g_avg, b_avg);
		u32 v = ms912x_rgb_to_v(r_avg, g_avg, b_avg);

		dst[dst_offset++] = (u8)u;
		dst[dst_offset++] = (u8)y1;
		dst[dst_offset++] = (u8)v;
		dst[dst_offset++] = (u8)y2;
	}
}
