/* Host test: kernel/gfx/xdroid-gfx-layout.c against `gpu-lab.py golden`. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../../kernel/gfx/xdroid-gfx-render.h"

static unsigned char *slurp(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	unsigned char *b;
	if (!f) { perror(path); exit(2); }
	fseek(f, 0, SEEK_END); *len = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc(*len);
	if (fread(b, 1, *len, f) != *len) { perror(path); exit(2); }
	fclose(f);
	return b;
}

static int compare(const char *name, const unsigned char *got, const unsigned char *want, size_t len, size_t base)
{
	int bad = 0;
	for (size_t i = 0; i < len; i += 4) {
		unsigned g, w;
		memcpy(&g, got + i, 4); memcpy(&w, want + i, 4);
		if (g != w && bad++ < 16)
			printf("%s %#zx: C %#010x, lab %#010x\n", name, base + i, g, w);
	}
	return bad;
}

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : ".cache/gfx-golden";
	char path[512];
	size_t wl, hl;
	unsigned long long win_pa, heap_pa, msg;
	FILE *f;

	snprintf(path, sizeof path, "%s/pa.txt", dir);
	f = fopen(path, "r");
	if (!f || fscanf(f, "%llx %llx", &win_pa, &heap_pa) != 2) { perror(path); return 2; }
	fclose(f);
	snprintf(path, sizeof path, "%s/win.bin", dir);
	unsigned char *gwin = slurp(path, &wl);
	snprintf(path, sizeof path, "%s/heap.bin", dir);
	unsigned char *gheap = slurp(path, &hl);

	unsigned char *win = calloc(1, GFX_WIN_SIZE), *heap = calloc(1, GFX_HEAP_MAPPED);
	msg = gfx_layout_init(win, heap, win_pa, heap_pa);
	int bad = compare("win", win + GFX_WIN_INIT, gwin, wl, GFX_WIN_INIT)
		+ compare("heap", heap, gheap, hl, 0);
	printf("init message %#llx; layout %s (%d differing words)\n", msg, bad ? "MISMATCH" : "identical to the lab", bad);

	/* the render job: the canonical full-panel clear (gpu-lab.py golden --job ta3d) */
	snprintf(path, sizeof path, "%s/job.words", dir);
	f = fopen(path, "r");
	if (f) {
		unsigned char *want = calloc(1, GFX_HEAP_JOB_SPAN), *got = calloc(1, GFX_HEAP_JOB_SPAN);
		unsigned long long off, val;
		const struct gfx_target t = { 0x8b1624000ULL, 1136, 2436, 1125, 2436 };
		const u32 rgba[4] = { gfx_f32_ratio(6, 10), gfx_f32_ratio(2, 10), gfx_f32_ratio(1, 1), gfx_f32_ratio(1, 1) };
		int jbad, nwords = 0;

		while (fscanf(f, "%llx %llx", &off, &val) == 2) {
			if (off + 4 > GFX_HEAP_JOB_SPAN) { printf("job word beyond the span: %#llx\n", off); return 2; }
			memcpy(want + off, &(unsigned){ (unsigned)val }, 4);
			nwords++;
		}
		fclose(f);
		gfx_job_clear(got, heap_pa, &t, rgba);
		jbad = compare("job", got, want, GFX_HEAP_JOB_SPAN, 0);
		printf("render job (%d lab words): %s (%d differing words)\n", nwords,
		       jbad ? "MISMATCH" : "identical to the lab", jbad);
		bad += jbad;
	}
	/* the cube frame: gpu-lab.py golden --job ta3d with XD_DRAW_CUBE=1, the lab's matrix bits */
	snprintf(path, sizeof path, "%s-cube/job.words", dir);
	f = fopen(path, "r");
	if (f) {
		unsigned char *want = calloc(1, GFX_HEAP_JOB_SPAN), *got = calloc(1, GFX_HEAP_JOB_SPAN);
		unsigned long long off, val;
		const struct gfx_target t = { 0x8b1624000ULL, 1136, 2436, 1125, 2436 };
		const u32 rgba[4] = { gfx_f32_ratio(1, 10), gfx_f32_ratio(1, 10), gfx_f32_ratio(15, 100), gfx_f32_ratio(1, 1) };
		u32 mvp[16];
		int cbad;

		while (fscanf(f, "%llx %llx", &off, &val) == 2)
			memcpy(want + off, &(unsigned){ (unsigned)val }, 4);
		fclose(f);
		memcpy(mvp, want + 0x115000, sizeof(mvp));	/* stream page + 0x1000 */
		gfx_job_cube(got, heap_pa, &t, rgba, mvp);
		cbad = compare("cube", got, want, GFX_HEAP_JOB_SPAN, 0);
		printf("cube frame: %s (%d differing words)\n", cbad ? "MISMATCH" : "identical to the lab", cbad);
		bad += cbad;

		/* animation frames: the lab's anim_frame commands against gfx_frame_ta/_3d */
		for (int k = 1; k <= 300; k += 299) {
			char line[4096];
			int fbad;

			snprintf(path, sizeof path, "%s-cube/frame-%d.cmds", dir, k);
			f = fopen(path, "r");
			if (!f)
				continue;
			while (fgets(line, sizeof line, f)) {
				char *tok = strtok(line, " \n"), *region;
				unsigned long long a, b;

				if (!tok) continue;
				if (!strcmp(tok, "zero")) {
					region = strtok(NULL, " "); a = strtoull(strtok(NULL, " "), 0, 0);
					b = strtoull(strtok(NULL, " \n"), 0, 0);
					if (a + b <= GFX_HEAP_JOB_SPAN) memset(want + a, 0, b);
				} else if (!strcmp(tok, "poke")) {
					region = strtok(NULL, " "); a = strtoull(strtok(NULL, " "), 0, 0);
					while ((tok = strtok(NULL, " \n")))
						{ unsigned v = (unsigned)strtoull(tok, 0, 0); memcpy(want + a, &v, 4); a += 4; }
				}
				(void)region;
			}
			fclose(f);
			memcpy(mvp, want + 0x115000, sizeof(mvp));	/* the lab's matrix for frame k */
			gfx_frame_ta(got, k, mvp);
			gfx_frame_3d(got, k);
			fbad = compare("frame", got, want, GFX_HEAP_JOB_SPAN, 0);
			printf("animation frame %d: %s (%d differing words)\n", k, fbad ? "MISMATCH" : "identical to the lab", fbad);
			bad += fbad;
		}
	}

	/* fixed-point matrices against double precision (the lab's cube_mvp, rates 1) */
	{
		double worst = 0;
		int d;

		for (d = 0; d < 360; d++) {
			u32 mvp[16];
			double tt = d * M_PI / 180, c = cos(tt), sn = sin(tt), W = 1125, H = 2436;
			double sx = 0.8 * sqrt(4.5 * 4.5 - 3) / sqrt(3), sy = sx * W / H;
			double ry[4][4] = { { c, 0, sn, 0 }, { 0, 1, 0, 0 }, { -sn, 0, c, 0 }, { 0, 0, 0, 1 } };
			double rx[4][4] = { { 1, 0, 0, 0 }, { 0, c, -sn, 0 }, { 0, sn, c, 0 }, { 0, 0, 0, 1 } };
			double v[4][4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, -4.5 }, { 0, 0, 0, 1 } };
			double pr[4][4] = { { sx, 0, 0, 0 }, { 0, sy, 0, 0 }, { 0, 0, -10.0 / 9, -10.0 / 9 }, { 0, 0, -1, 0 } };
			double m1[4][4], m2[4][4], m[4][4];
			int i, j, k;

#define MUL(r, a, b) for (i = 0; i < 4; i++) for (j = 0; j < 4; j++) { r[i][j] = 0; for (k = 0; k < 4; k++) r[i][j] += a[i][k] * b[k][j]; }
			MUL(m1, ry, rx) MUL(m2, v, m1) MUL(m, pr, m2)
			gfx_cube_mvp(d, 1125, 2436, mvp);
			for (k = 0; k < 4; k++)
				for (i = 0; i < 4; i++) {
					float got;
					memcpy(&got, &mvp[4 * k + i], 4);
					double err = fabs(got - m[i][k]);
					if (err > worst) worst = err;
				}
		}
		printf("fixed-point matrices: worst difference to double %.2e over 360 degrees%s\n", worst,
		       worst < 1e-6 ? "" : "  TOO LARGE");
		if (worst >= 1e-6)
			bad++;
	}
	return bad != 0;
}
