/* Mide y verifica ms912x_xrgb_to_yuv422_avx2 en espacio de usuario.
 * Uso: tools/bench_conversion.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "types.h"

void ms912x_xrgb_to_yuv422_avx2(u8 *dst, const u32 *src, int width);

/* Referencia escalar (mismas fórmulas que el driver) */
static void ref(u8 *d, const u32 *s, int w)
{
	for (int i = 0; i < w; i += 2) {
		u32 r1 = s[i] >> 16 & 255, g1 = s[i] >> 8 & 255, b1 = s[i] & 255;
		u32 r2 = s[i + 1] >> 16 & 255, g2 = s[i + 1] >> 8 & 255, b2 = s[i + 1] & 255;
		u32 r = (r1 + r2) / 2, g = (g1 + g2) / 2, b = (b1 + b2) / 2;
		*d++ = (8388608 - 9676 * r - 18996 * g + 28672 * b) >> 16;
		*d++ = (1048576 + 16763 * r1 + 32904 * g1 + 6391 * b1) >> 16;
		*d++ = (8388608 + 28672 * r - 24009 * g - 4663 * b) >> 16;
		*d++ = (1048576 + 16763 * r2 + 32904 * g2 + 6391 * b2) >> 16;
	}
}

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

int main(void)
{
	int W = 1920, H = 1080, N = 100;
	u32 *fb = aligned_alloc(64, W * H * 4);
	u8 *a = malloc(W * H * 2), *b = malloc(W * H * 2);
	double t;

	srand(1);
	for (int i = 0; i < W * H; i++)
		fb[i] = rand();
	/* origen desalineado y todos los anchos pares */
	for (int w = 2; w <= W; w += 2) {
		ref(a, fb + 1, w);
		ms912x_xrgb_to_yuv422_avx2(b, fb + 1, w);
		if (memcmp(a, b, w * 2)) {
			printf("DIFIERE en ancho %d\n", w);
			return 1;
		}
	}
	printf("salida idéntica a la referencia escalar\n");
	t = now();
	for (int k = 0; k < N; k++)
		for (int y = 0; y < H; y++)
			ref(a + y * W * 2, fb + y * W, W);
	printf("escalar: %.2f ms por cuadro 1080p\n", (now() - t) / N * 1e3);
	t = now();
	for (int k = 0; k < N; k++)
		for (int y = 0; y < H; y++)
			ms912x_xrgb_to_yuv422_avx2(b + y * W * 2, fb + y * W, W);
	printf("AVX2:    %.2f ms por cuadro 1080p\n", (now() - t) / N * 1e3);
	return 0;
}
