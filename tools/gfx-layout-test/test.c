/* Host test: kernel/gfx/xdroid-gfx-layout.c against `gpu-lab.py golden`. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
	return bad != 0;
}
