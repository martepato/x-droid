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

struct run { u64 va, pa, size; u32 flags; };
static struct run runs[256];
static int nruns;

static int record(void *priv, u64 va, u64 pa, u64 size, u32 flags)
{
	(void)priv;
	if (nruns == 256)
		return -1;
	runs[nruns++] = (struct run){ va, pa, size, flags };
	return 0;
}

/* a run with exactly these values */
static int has_run(u64 va, u64 pa, u64 size, u32 flags)
{
	for (int i = 0; i < nruns; i++)
		if (runs[i].va == va && runs[i].pa == pa && runs[i].size == size && runs[i].flags == flags)
			return 1;
	return 0;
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

	/* the root setter changes the 32 roots and nothing else */
	{
		unsigned char *h2 = malloc(GFX_HEAP_MAPPED);
		u32 roots = 0;
		int rbad = 0;

		memcpy(h2, heap, GFX_HEAP_MAPPED);
		gfx_layout_set_gpu_root(h2, 0x812345c000ULL);
		memcpy(&roots, heap + GFX_HEAP_T + 0x914c, 4);
		roots -= GFX_FW_VA_HEAP;
		for (size_t i = 0; i < GFX_HEAP_MAPPED; i += 8) {
			u64 a, b;
			memcpy(&a, heap + i, 8); memcpy(&b, h2 + i, 8);
			if (i >= roots && i < roots + 8 * GFX_CONTEXTS)
				rbad += b != 0x812345c000ULL || a != heap_pa + GFX_HEAP_GPU_ROOT;
			else
				rbad += a != b;
		}
		printf("root setter: roots at heap %#x, %s\n", roots, rbad ? "WRONG" : "only the 32 roots changed");
		bad += rbad != 0;
		free(h2);
	}

	/* the render job: the canonical full-panel clear (gpu-lab.py golden --job ta3d) */
	snprintf(path, sizeof path, "%s/job.words", dir);
	f = fopen(path, "r");
	if (f) {
		unsigned char *want = calloc(1, GFX_HEAP_JOB_SPAN), *got = calloc(1, GFX_HEAP_JOB_SPAN);
		unsigned long long off, val;
		const struct gfx_target t = { .fb_pa = 0x8b1624000ULL, .stride_px = 1136, .rows = 2436, .width = 1125, .height = 2436,
		                               .format = GFX_FMT_X2R10G10B10 };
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
		const struct gfx_target t = { .fb_pa = 0x8b1624000ULL, .stride_px = 1136, .rows = 2436, .width = 1125, .height = 2436,
		                               .format = GFX_FMT_X2R10G10B10 };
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

		/* its GPU mappings, read back from the (lab-identical) tables */
		{
			u64 pages = 0, fb0 = t.fb_pa & ~0x3fffULL;
			int err = gfx_job_mappings(got, heap_pa, GFX_HEAP_JOB_SPAN, record, NULL), mbad = 0;

			printf("GPU mappings: %d runs (err %d)\n", nruns, err);
			for (int i = 0; i < nruns; i++) {
				printf("  va %#012llx -> pa %#011llx  %6llu KiB%s\n", (unsigned long long)runs[i].va,
				       (unsigned long long)runs[i].pa, (unsigned long long)runs[i].size >> 10,
				       runs[i].flags & GFX_MAP_PM ? "  PM" : "");
				pages += runs[i].size / GFX_GPU_PAGE;
				if (i && runs[i].va < runs[i - 1].va + runs[i - 1].size)
					mbad++;
			}
			mbad += err != 0;
			mbad += !has_run(GFX_TA_HEAP_VA, heap_pa + GFX_TA_HEAP, GFX_TA_HEAP_SIZE, GFX_MAP_PM);
			mbad += !has_run(GFX_USC_BASE, heap_pa + 0x110000, GFX_GPU_PAGE, 0);
			{	/* the framebuffer: every page from GFX_FB_VA, contiguous */
				u64 fbsize = (t.fb_pa - fb0 + 4ULL * t.stride_px * t.rows + 0x3fff) & ~0x3fffULL;
				mbad += !has_run(GFX_FB_VA, fb0, fbsize, 0);
			}
			printf("GPU mappings: %llu pages, %s\n", (unsigned long long)pages,
			       mbad ? "UNEXPECTED" : "tiler heap, shader page and framebuffer as expected");
			bad += mbad;
		}

		/* the relocatable draw at the kernel's addresses: the cube job's own bytes */
		{
			unsigned char *st = calloc(1, GFX_DRAW_STREAM_SIZE), *us = calloc(1, GFX_DRAW_USC_SIZE);
			int dbad = 0;

			gfx_cube_draw(st, GFX_GPU_DATA_VA, us, 0, &t, mvp);
			dbad += compare("draw stream", st, want + 0x114000, GFX_DRAW_STREAM_SIZE, 0x114000);
			dbad += compare("draw usc", us + 0x600, want + 0x110600, GFX_DRAW_USC_SIZE - 0x600, 0x110600);
			/* elsewhere: a client's stream at 0x20_0000_4000, its shaders at USC offset 0x8000_4000 */
			memset(st, 0, GFX_DRAW_STREAM_SIZE);
			memset(us, 0, GFX_DRAW_USC_SIZE);
			gfx_cube_draw(st, 0x2000004000ULL, us, 0x80004000, &t, mvp);
			{
				u32 w3, ptr_lo, ptr_hi, ppp_lo;
				u64 vlaunch;

				memcpy(&w3, st + 12, 4);
				memcpy(&ptr_lo, st + 0x3e8, 4); memcpy(&ptr_hi, st + 0x3ec, 4);
				memcpy(&ppp_lo, st + 24, 4);
				memcpy(&vlaunch, us + 0x608, 8);
				dbad += w3 != ((0x80004000 + 0x600) | 4);
				dbad += ((u64)ptr_hi << 32 | ptr_lo) != 0x2000004000ULL + 0x1000;
				dbad += ppp_lo != (u32)(0x2000004000ULL + 0x400);
				dbad += (vlaunch >> 38) != (0x80004000 + 0x700) >> 6;
			}
			printf("relocatable draw: %s\n", dbad ? "WRONG" : "the cube job's bytes at its own addresses; addresses follow a move");
			bad += dbad != 0;
			free(st); free(us);
		}

		/* a client's job: the clear job except the stream page, the scanout tables and two words */
		{
			unsigned char *cl = calloc(1, GFX_HEAP_JOB_SPAN), *cj = calloc(1, GFX_HEAP_JOB_SPAN);
			const u32 crgba[4] = { gfx_f32_ratio(6, 10), gfx_f32_ratio(2, 10), gfx_f32_ratio(1, 1), gfx_f32_ratio(1, 1) };
			int jbad = 0, ndiff = 0;
			u64 v;

			gfx_job_clear(cl, heap_pa, &t, crgba);
			gfx_job_client(cj, heap_pa, &t, crgba, GFX_GPU_DATA_VA, GFX_FB_VA);
			for (size_t i = 0; i < GFX_HEAP_JOB_SPAN; i += 4) {
				int ok = (i >= 0x114000 && i < 0x118000) ||	/* stream page */
					 (i >= 0x1b8000 && i < 0x1bc000) ||	/* scanout L1 */
					 (i >= 0x10d000 && i < 0x10e800) ||	/* scanout L2s (and VA 0's) */
					 i == GFX_HEAP_GPU_ROOT + 4 * 0x60;	/* root entry of 0x18_... */
				if (memcmp(cl + i, cj + i, 4)) {
					ndiff++;
					if (!ok && jbad++ < 8)
						printf("client job differs at %#zx\n", i);
				}
			}
			/* now a real client: its stream and target elsewhere */
			memset(cj, 0, GFX_HEAP_JOB_SPAN);
			gfx_job_client(cj, heap_pa, &t, crgba, 0x2000004000ULL, 0x2000100000ULL);
			memcpy(&v, cj + 0x80000 + 0x4000 + 0x30 + 8 * 10, 8);
			jbad += v != 0x2000004000ULL;				/* VDM stream base */
			{
				u32 a, b;
				memcpy(&a, cj + 0x1b0000 + 8, 4); memcpy(&b, cj + 0x1b0000 + 0xc, 4);
				jbad += a != (u32)(0x2000100000ULL >> 4);
				jbad += (b & 0xfff) != (u32)(0x2000100000ULL >> 36);
			}
			nruns = 0;
			jbad += gfx_job_mappings(cj, heap_pa, GFX_HEAP_JOB_SPAN, record, NULL) != 0;
			for (int i = 0; i < nruns; i++)
				jbad += runs[i].va >= GFX_FB_VA;		/* no scanout buffer */
			printf("client job: %s (%d words differ from the clear job, all in the stream page and scanout tables; %d runs)\n",
			       jbad ? "WRONG" : "as expected", ndiff, nruns);
			bad += jbad != 0;
			
			/* a client frame with the kernel's own stream and target = the proven frame path */
			{
				unsigned char *fa = calloc(1, GFX_HEAP_JOB_SPAN), *fb = calloc(1, GFX_HEAP_JOB_SPAN);
				const struct gfx_target small = { .stride_px = 256, .rows = 128, .width = 250, .height = 120,
				                                     .format = GFX_FMT_X2R10G10B10 };
				int fbad;
				u32 ppp;

				gfx_job_clear(fa, heap_pa, &t, crgba);
				gfx_frame_ta(fa, 1, NULL);
				gfx_job_clear(fb, heap_pa, &t, crgba);
				gfx_client_frame(fb, 1, &t, crgba, GFX_GPU_DATA_VA, GFX_FB_VA);
				fbad = compare("client frame", fb, fa, GFX_HEAP_JOB_SPAN, 0);
				/* another target: its screen size lands in PPP_SCREEN (TA block A word 3) */
				gfx_client_frame(fb, 2, &small, crgba, 0x2000004000ULL, 0x2000100000ULL);
				memcpy(&ppp, fb + 0x80000 + 0x4000 + 0x3b4 + 12, 4);
				fbad += ppp != (249 | 119 << 16);
				printf("client frame: %s\n", fbad ? "WRONG" : "identical to the frame path for the kernel's target; follows another target");
				bad += fbad != 0;

				/*
				 * The same frame for an XRGB8888 target: only the format words
				 * change (PBE descriptor word 0 at EOT+0, the clear's tile store
				 * at SHADER+0x418, PBE/background state at EOT+0x238/0x498/
				 * 0x4c0/0x64c), with the lab's BGRA8 values; then back.
				 */
				{
					struct gfx_target t8 = small;
					static const unsigned off[] = { 0x1b0000, 0x110418, 0x11041c, 0x1b0238,
									0x1b0498, 0x1b04c0, 0x1b064c };
					static const u32 want[] = { 0, 0x00000209, 0xfff20000, 0x83, 0x83,
								    0x1fe3050a, 0x10020300 };
					unsigned char *f8 = malloc(GFX_HEAP_JOB_SPAN);
					int n8 = 0, i8, ok8 = 1;
					u32 w;

					t8.format = GFX_FMT_XRGB8888;
					memcpy(f8, fb, GFX_HEAP_JOB_SPAN);
					gfx_client_frame(f8, 2, &t8, crgba, 0x2000004000ULL, 0x2000100000ULL);
					for (size_t o = 0; o < GFX_HEAP_JOB_SPAN; o += 4)
						n8 += memcmp(f8 + o, fb + o, 4) != 0;
					for (i8 = 0; i8 < 7; i8++) {
						memcpy(&w, f8 + off[i8], 4);
						if (i8 == 0)
							ok8 &= (w & 0x7ffff) == (0xfb63050a & 0x7ffc0) + 0x02;
						else
							ok8 &= w == want[i8];
					}
					ok8 &= n8 <= 7;
					gfx_client_frame(f8, 2, &small, crgba, 0x2000004000ULL, 0x2000100000ULL);
					ok8 &= !memcmp(f8, fb, GFX_HEAP_JOB_SPAN);
					printf("client frame, XRGB8888: %s (%d words differ)\n",
					       ok8 ? "the lab's BGRA8 words, back to identical" : "WRONG", n8);
					bad += !ok8;
					free(f8);
				}
				free(fa); free(fb);
			}
			free(cl); free(cj);
		}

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

	/*
	 * the compute command: gpu-lab.py golden --job dispatch (its stream at
	 * GPU_DATA_VA), at the lab's placement (HEAP_SCRATCH, ring 2's entries);
	 * the queue, command and ring words only (the lab's job also maps pages
	 * and writes its stream and shader, the client's part here)
	 */
	snprintf(path, sizeof path, "%s-compute/job.words", dir);
	f = fopen(path, "r");
	if (f) {
		const u32 base = GFX_HEAP_SCRATCH, ent = GFX_RING2_ENT;
		unsigned char *want = calloc(1, GFX_HEAP_MAPPED), *got = calloc(1, GFX_HEAP_MAPPED);
		unsigned long long off, val;
		int cbad = 0, nwords = 0, k;
#define IN_COMPUTE(o) (((o) >= base && (o) < base + GFX_COMPUTE_SPAN) || \
		       ((o) >= ent && (o) < ent + 0x20 * GFX_RING_ENTRIES) || (o) == GFX_RING_IDX(2) + 0x20)

		while (fscanf(f, "%llx %llx", &off, &val) == 2) {
			if (off + 4 > GFX_HEAP_MAPPED || !IN_COMPUTE(off))
				continue;
			memcpy(want + off, &(unsigned){ (unsigned)val }, 4);
			nwords++;
		}
		fclose(f);
		gfx_compute_init(got, base, ent);
		gfx_compute_submit(got, base, ent, 0, 0x1500000000ULL);
		for (size_t o = 0; o < GFX_HEAP_MAPPED; o += 4) {
			u32 a, b;
			memcpy(&a, got + o, 4); memcpy(&b, want + o, 4);
			if (a == b)
				continue;
			if (!IN_COMPUTE(o) || cbad < 8)
				printf("  compute heap %#zx: C %#x, lab %#x%s\n", o, a, b,
				       IN_COMPUTE(o) ? "" : " (outside the command's words)");
			cbad++;
		}
		printf("compute command (%d lab words): %s (%d differing words)\n", nwords,
		       cbad ? "MISMATCH" : "identical to the lab", cbad);
		bad += cbad;

		/* runs 1..299: only the stamps, the completion value, the queue slot,
		 * the ring entry and the producer change; slots and entries wrap */
		for (k = 1, cbad = 0; k < 300; k++) {
			const u32 e = k % GFX_RING_ENTRIES;

			memcpy(want, got, GFX_HEAP_MAPPED);
			got[base + 0xd004] = 0x5a;		/* a stamp the submit clears */
			gfx_compute_submit(got, base, ent, k, 0x2000004000ULL + 0x100 * k);
			for (size_t o = 0; o < GFX_HEAP_MAPPED; o += 4) {
				u32 a, b;
				memcpy(&a, got + o, 4); memcpy(&b, want + o, 4);
				if (a == b || o == base + 0xd004 ||
				    (o >= base + 0x4000 + 0x68 && o < base + 0x4000 + 0x78) ||
				    o == base + 0x4000 + 0x274 || o == base + 0x3000 + 4 * e ||
				    (o >= ent + 0x20 * e && o < ent + 0x20 * e + 0x10) ||
				    o == GFX_RING_IDX(2) + 0x20)
					continue;
				if (!cbad)
					printf("  run %d: heap %#zx changed %#x -> %#x\n", k, o, b, a);
				cbad++;
			}
			{
				u32 v, p, s;
				u64 st;
				memcpy(&v, got + base + 0x4000 + 0x274, 4);
				memcpy(&p, got + GFX_RING_IDX(2) + 0x20, 4);
				memcpy(&s, got + base + 0xd004, 4);
				memcpy(&st, got + base + 0x4000 + 0x68, 8);
				cbad += v != gfx_compute_done(k) || ((v >> 8) & 0x7f) != (u32)k % 128 ||
					p != (u32)(k + 1) % 256 || s != 0 || st != 0x2000004000ULL + 0x100 * k;
			}
		}
		printf("compute runs 1-299: %s\n", cbad ? "WRONG" : "only the per-run words change, slots wrap");
		bad += cbad != 0;
		free(want);
		free(got);
#undef IN_COMPUTE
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
