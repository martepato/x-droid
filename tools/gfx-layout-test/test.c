/* Host test: kernel/gfx/xdroid-gfx-layout.c against `gpu-lab.py golden`. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../kernel/gfx/xdroid-gfx-layout.h"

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
	printf("init message %#llx; %s (%d differing words)\n", msg, bad ? "MISMATCH" : "identical to the lab", bad);
	return bad != 0;
}
