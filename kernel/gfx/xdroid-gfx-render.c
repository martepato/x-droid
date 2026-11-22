// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * A11 GPU render job: a full-target clear through the tiler (TA) and the 3D
 * pipeline, ported 1:1 from the x-droid lab (scripts/host/gpu-lab.py
 * job_ta3d, job_ta, job_3d with their default settings). Every value is
 * explained there and in docs/GPU.md; the comments here only name the parts.
 */
#include "xdroid-gfx-render.h"

#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif

/* heap offsets of the GPU page tables (context 0, root at GFX_HEAP_GPU_ROOT) */
#define L1A	0x104000	/* USC */
#define L2A	0x10c000
#define L1B	0x108000	/* data pages */
#define L2B	0x10c400
#define L1D	0x148000	/* tiler heap */
#define L2D	0x10cc00
#define L1_VA0	0x15c000	/* GPU VA 0 */
#define L2_VA0	0x10d000
#define FB_L1	0x1b8000	/* the scanout buffer */
#define FB_L2	0x10d000
#define TA_L2_BASE 0x1d0000	/* tiler heap L2 tables after the first */

/* heap pages behind GPU mappings */
#define SHADER		0x110000	/* mapped at GFX_USC_BASE */
#define STREAM		0x114000	/* data page 0: the VDM stream */
#define BUFFER		0x118000	/* data page 1 */
#define ZERO_PAGE	0x158000	/* behind GPU VA 0 */
#define EOT_HEAP	0x1b0000	/* data page 16: end-of-tile / background data */
#define PBE_HEAP	0x1b4000	/* data page 17: spare target, pre-filled */
#define MTILE_HEAP	0x1c0000	/* data pages 36-38: macro-tile array + VHEAP */
#define PREEMPT1_HEAP	0x160000	/* data pages 20-27 */
#define PREEMPT2_HEAP	0x180000	/* data pages 28-35 */

#define EOT_PAGE	16
#define PBE_PAGE	17
#define PREEMPT1	20
#define PREEMPT2	28
#define MTILE_PAGE	36
#define VHEAP_PAGE	38
#define TA_BIG_TPC	40
#define TA_BIG_RGN	48
#define TA_BIG_PAGES	8

#define TA_SLOT		1	/* parameter-manager slot of the pair */
#define PM_LEAF		(1 | 1ULL << 62)	/* PTE bit 62: parameter-manager page */

/* the lab's PBE format table entry for BGR10A2 (the scanout's x2r10g10b10) */
#define FMT_W0		0xfb6304ca
#define FMT_PBE		0x93
#define FMT_BGSTATE	0x10021300
#define FMT_BGDESC	0x1fe304ca
static const u8 STORE_F32_10[8] = { 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf3, 0xff };
static const u8 AGC_EOT[12] = { 0x02, 0x00, 0x04, 0x00, 0x71, 0x01, 0x00, 0x41, 0x00, 0x74, 0x08, 0x01 };
static const u8 G10_STOP[2] = { 0x08, 0x01 };
static const u8 G10_WAIT[2] = { 0x38, 0x00 };

static void put32(u8 *buf, u32 off, u32 val)
{
	buf[off + 0] = val;
	buf[off + 1] = val >> 8;
	buf[off + 2] = val >> 16;
	buf[off + 3] = val >> 24;
}

static void put64(u8 *buf, u32 off, u64 val)
{
	put32(buf, off, (u32)val);
	put32(buf, off + 4, (u32)(val >> 32));
}

static void put_words(u8 *buf, u32 off, const u32 *w, int n)
{
	int i;

	for (i = 0; i < n; i++)
		put32(buf, off + 4 * i, w[i]);
}

static u64 data_va(int page)
{
	return GFX_GPU_DATA_VA + (u64)GFX_GPU_PAGE * page;
}

u32 gfx_f32_ratio(u64 num, u64 den)
{
	int k = 0, exp;
	u64 m, rem;
	u32 m24;

	if (!num || !den)
		return 0;
	while (num / den < (1ULL << 24)) {
		num <<= 1;
		k++;
	}
	while (num / den >= (1ULL << 25)) {
		den <<= 1;
		k--;
	}
	m = num / den;		/* 25 bits: 24-bit mantissa + rounding bit */
	rem = num % den;
	m24 = (u32)(m >> 1);
	if ((m & 1) && (rem || (m24 & 1)))
		m24++;
	exp = 1 - k + 23;
	if (m24 == 1U << 24) {
		m24 >>= 1;
		exp++;
	}
	return (u32)(exp + 127) << 23 | (m24 & 0x7fffff);
}

/* one 16 KiB GPU page: L0 (32-bit), L1 and L2 (64-bit) entries */
static void gpu_map(u8 *heap, u64 heap_pa, u64 va, u32 heap_off, u32 l1, u32 l2, u64 leaf)
{
	u32 i0 = (va >> 30) & 0x3ff, i1 = (va >> 21) & 0x1ff, i2 = (va >> 14) & 0x7f;

	put32(heap, GFX_HEAP_GPU_ROOT + 4 * i0, (u32)(((heap_pa + l1) >> 12) << 4) | 1);
	put64(heap, l1 + 8 * i1, (heap_pa + l2) | 3);
	put64(heap, l2 + 8 * i2, (heap_pa + heap_off) | leaf);
}

/* the region size the tiler and ISP agree on, from the tiles per macrotile */
static void mtile_dims(const struct gfx_target *t, u32 *tx, u32 *ty, u32 *mx, u32 *my)
{
	*tx = (t->width + 31) / 32;
	*ty = (t->height + 31) / 32;
	*mx = ((*tx + 3) / 4 + 3) / 4 * 4;
	*my = ((*ty + 3) / 4 + 3) / 4 * 4;
}

/* the 0x88-byte parameter-manager slot block */
static void pm_slot_block(u8 *heap, u32 off, u64 pl_va, u32 pages)
{
	put32(heap, off + 0xc, 0xffffffff);
	put64(heap, off + 0x1c, pl_va);
	put32(heap, off + 0x24, 4 * pages);
	put32(heap, off + 0x28, pages);
	put32(heap, off + 0x44, pages - 1);
	put64(heap, off + 0x58, 0);
	put32(heap, off + 0x74, 1);
	put32(heap, off + 0x78, pages << 5);
	put32(heap, off + 0x7c, pages << 5);
}

/* queue + command ring + work-ring entry for command `cmd` */
static void queue(u8 *heap, u32 ent, u32 dm, u32 q, u32 cmd, u32 S)
{
	u32 status = q + 0x1000, qstate = q + 0x2000, cmdring = q + 0x3000;

	put32(heap, ent + 0x0, dm);
	put32(heap, ent + 0x4, gfx_fw_va(q));
	put32(heap, ent + 0x8, 1);
	put32(heap, ent + 0xc, 0);
	put32(heap, q + 0x00, gfx_fw_va(qstate));
	put32(heap, q + 0x04, gfx_fw_va(cmdring));
	put32(heap, q + 0x08, gfx_fw_va(S + 0x9000));	/* context chain */
	put32(heap, q + 0x0c, gfx_fw_va(S + 0x6000));	/* scheduling entries */
	put32(heap, q + 0x20, dm);
	put32(heap, q + 0x30, 1);
	put32(heap, q + 0x38, 1);
	put32(heap, q + 0x44, 1);
	put32(heap, q + 0x84, gfx_fw_va(status));
	put32(heap, qstate + 0x50, 0x100);
	put32(heap, cmdring, gfx_fw_va(cmd));
}

/* ---- the tiler command (work ring 0) ---- */

static void job_ta(u8 *heap, u64 heap_pa, const struct gfx_target *t)
{
	const u32 S = GFX_HEAP_SCRATCH;
	const u32 q = S, cmd = S + 0x4000, ctx = S + 0x8000, useq = S + 0xc000;
	const u32 stamp = S + 0xd000, misc = S + 0x10000, pb = S + 0x12000;
	const u32 blka = cmd + 0x3b4, blkb = cmd + 0x30;
	const u32 npages = GFX_TA_HEAP_SIZE / 0x4000;
	u32 tx, ty, mx, my, tpm, prog[96], n = 0, off35, i, c;
	u64 term_va, blk_b[12];
	u32 blk_a[8];
	static const struct { int page; u32 off; } ta_pages[] = {
		{ 0, STREAM }, { 2, 0x124000 }, { 3, 0x128000 }, { 4, 0x12c000 },
		{ 5, 0x130000 }, { 6, 0x134000 }, { 7, 0x138000 }, { 8, 0x13c000 },
		{ 9, 0x140000 }, { 10, 0x144000 }, { 11, 0x14c000 }, { 12, 0x150000 },
		{ 13, 0x154000 },
	};

	mtile_dims(t, &tx, &ty, &mx, &my);
	tpm = mx * my;

#define W(v) (prog[n++] = (u32)(v))
#define ST(o, v) do { W(0x2000000e); W(gfx_fw_va(stamp + (o))); W(v); } while (0)
	/* scissor / depth-bias bases (op 6), TE_TPC stride (op 5) */
	W(6 | 2 << 8 | 0x15108 << 12); W((u32)data_va(11)); W(data_va(11) >> 32);
	W(6 | 2 << 8 | 0x15100 << 12); W((u32)data_va(12)); W(data_va(12) >> 32);
	W(5 | 2 << 8 | 0x14ca8 << 12); W(8 * tpm / 4);
	/* op 0x22: TA start */
	W(0x22); W(gfx_fw_va(blka)); W(gfx_fw_va(blkb)); W(gfx_fw_va(misc + 0x10));
	W(gfx_fw_va(pb)); W(gfx_fw_va(misc + 0x100)); W(0x5a5a); W(0); W(0); W(0);
	W(TA_SLOT); W(0); W(0); W(0); W(0); W(gfx_fw_va(misc + 0x10));
	W(gfx_fw_va(misc + 0x10)); W(0); W(0); W(0); W(0); W(0); W(gfx_fw_va(misc)); W(0);
	ST(0x10, 0x34343434);
	W(0x801);				/* wait: TA done */
	ST(0x18, 0x01010101);
	ST(0, 0x44444444);
	/* op 0x23: TA end, then op 0x18: end of program (retires the command) */
	off35 = 4 * n;
	W(0x23); W(gfx_fw_va(pb)); W(gfx_fw_va(misc + 0x10)); W(gfx_fw_va(misc + 0x100));
	W(0); W(0); W(0); W(0); W(0); W(0);
	W(gfx_fw_va(stamp + 4)); W(GFX_TA_DONE_VAL); W(gfx_fw_va(useq + off35 + 0x34));
	W(0x40000018);
#undef ST
#undef W

	/* register blocks A (32-bit) and B (64-bit) */
	blk_a[0] = 0x20000;					/* 0x14c88 */
	blk_a[1] = 0x88;					/* 0x10130 */
	blk_a[2] = 0x202;					/* 0x10120 PPP_CTRL */
	blk_a[3] = (t->width - 1) | (t->height - 1) << 16;	/* 0x10128 PPP_SCREEN */
	blk_a[4] = (ty - 1) << 12 | (tx - 1);			/* 0x14c78 TE_SCREEN */
	blk_a[5] = 3 * mx | 2 * mx << 9 | mx << 18;		/* 0x14c68 TE_MTILE1 */
	blk_a[6] = 3 * my | 2 * my << 9 | my << 18;		/* 0x14c70 TE_MTILE2 */
	blk_a[7] = tpm;						/* 0x14c80 TE_MTILE */
	blk_b[0] = 0x200;					/* 0x10140 */
	blk_b[1] = 0x1e3ce5081e3ce508ULL;			/* 0x14820 */
	blk_b[2] = data_va(TA_BIG_RGN);				/* 0x14c98 region headers */
	blk_b[3] = data_va(TA_BIG_TPC);				/* 0x14ca0 TPC */
	blk_b[4] = 0x2000 | 0x8000;				/* 0x10148 utile_config */
	blk_b[5] = 0;						/* 0x10138 */
	blk_b[6] = data_va(PREEMPT1);				/* 0x10110 */
	blk_b[7] = data_va(PREEMPT2);				/* 0x10118 */
	blk_b[8] = 1;						/* 0x14c38 */
	blk_b[9] = data_va(4) | 1ULL << 63;			/* 0x14c30 heapmeta */
	blk_b[10] = data_va(0);					/* 0x14c20 VDM stream base */
	blk_b[11] = 0;						/* cluster 0 */

	/* parameter-manager page list: physical page numbers of the PM heap */
	for (i = 0; i < npages; i++)
		put32(heap, 0x154000 + 4 * i, (u32)((heap_pa + GFX_TA_HEAP + 0x4000ULL * i) >> 12));
	pm_slot_block(heap, misc + 0x400, data_va(13), npages);
	put32(heap, misc + 0x460, gfx_fw_va(misc + 0x500));
	put_words(heap, blka, blk_a, 8);
	for (i = 0; i < 12; i++)
		put64(heap, blkb + 8 * i, blk_b[i]);
	/* PB Info +0xa0: block list, macro-tile array, VHEAP */
	put64(heap, pb + 0xa0, data_va(7));
	put64(heap, pb + 0xa8, data_va(MTILE_PAGE));
	put64(heap, pb + 0xb0, data_va(VHEAP_PAGE));
	/* iOS's clear stream: barrier, PPP state = the terminate, stream terminate */
	term_va = data_va(0) + 0x400;
	put32(heap, STREAM + 0x0, 0x20000160);
	put32(heap, STREAM + 0x4, 3 << 8 | (u32)(term_va >> 32));
	put32(heap, STREAM + 0x8, (u32)term_va);
	put32(heap, STREAM + 0xc, 0xc0000000);
	put32(heap, STREAM + 0x400, 0x02000000);
	put32(heap, STREAM + 0x404, (tx - 1) << 18 | (ty - 1));
	put32(heap, STREAM + 0x408, 0);
	put32(heap, pb + 0xc, 0xffffffff);			/* PB cur_id = -1 */

	/* GPU mappings */
	for (i = 0; i < sizeof(ta_pages) / sizeof(ta_pages[0]); i++)
		gpu_map(heap, heap_pa, data_va(ta_pages[i].page), ta_pages[i].off, L1B, L2B, 1);
	for (i = 0; i < TA_BIG_PAGES; i++) {
		gpu_map(heap, heap_pa, data_va(TA_BIG_TPC + i), GFX_TA_BIG_HEAP + GFX_GPU_PAGE * i, L1B, L2B, 1);
		gpu_map(heap, heap_pa, data_va(TA_BIG_RGN + i),
			GFX_TA_BIG_HEAP + GFX_GPU_PAGE * (TA_BIG_PAGES + i), L1B, L2B, 1);
	}
	for (i = 0; i < 3; i++)
		gpu_map(heap, heap_pa, data_va(MTILE_PAGE + i), MTILE_HEAP + GFX_GPU_PAGE * i, L1B, L2B, 1);
	for (i = 0; i < 8; i++) {
		gpu_map(heap, heap_pa, data_va(PREEMPT1 + i), PREEMPT1_HEAP + GFX_GPU_PAGE * i, L1B, L2B, 1);
		gpu_map(heap, heap_pa, data_va(PREEMPT2 + i), PREEMPT2_HEAP + GFX_GPU_PAGE * i, L1B, L2B, 1);
	}
	gpu_map(heap, heap_pa, 0, ZERO_PAGE, L1_VA0, L2_VA0, PM_LEAF);
	/* the tiler heap: one L2 table (128 x 16 KiB) per 2 MiB */
	for (c = 0; c < GFX_TA_HEAP_SIZE / 0x200000; c++) {
		u64 va = GFX_TA_HEAP_VA + 0x200000ULL * c;
		u32 l2 = c ? TA_L2_BASE + 0x400 * (c - 1) : L2D;
		u32 i0 = (va >> 30) & 0x3ff, i1 = (va >> 21) & 0x1ff;

		put32(heap, GFX_HEAP_GPU_ROOT + 4 * i0, (u32)(((heap_pa + L1D) >> 12) << 4) | 1);
		put64(heap, L1D + 8 * i1, (heap_pa + l2) | 3);
		for (i = 0; i < 128; i++)
			put64(heap, l2 + 8 * i, (heap_pa + GFX_TA_HEAP + 0x200000ULL * c + GFX_GPU_PAGE * i) | PM_LEAF);
	}

	/* queue, command (type 0) */
	queue(heap, GFX_RING0_ENT, 0, q, cmd, S);
	put32(heap, cmd + 0x00, 0);
	put32(heap, cmd + 0x14, gfx_fw_va(ctx));		/* context state */
	put32(heap, cmd + 0x18, TA_SLOT);
	put32(heap, cmd + 0x20, gfx_fw_va(misc + 0x400));	/* PM slot block */
	put32(heap, cmd + 0x24, gfx_fw_va(pb));			/* PB Info */
	put32(heap, cmd + 0x28, gfx_fw_va(misc + 0x600));
	put32(heap, ctx, gfx_fw_va(S + 0xe000));
	put32(heap, S + 0x9004, gfx_fw_va(S + 0xa000));
	put32(heap, S + 0x9008, gfx_fw_va(S + 0xf000));
	put32(heap, S + 0xa004, gfx_fw_va(S + 0xb000));
	put32(heap, cmd + 0x464, gfx_fw_va(useq));
	put32(heap, cmd + 0x468, 4 * n);
	put32(heap, cmd + 0x584, gfx_fw_va(misc + 0x200));
	put32(heap, cmd + 0x588, gfx_fw_va(misc + 0x240));
	put32(heap, cmd + 0x548, gfx_fw_va(stamp + 8));		/* completion record */
	put32(heap, cmd + 0x54c, 0);
	put32(heap, cmd + 0x550, 0x33000033);
	put32(heap, cmd + 0x554, 0);
	put32(heap, misc + 0x0, 1);
	put32(heap, misc + 0x4, 0);
	put32(heap, GFX_RING_IDX(0) + 0x20, 1);			/* ring 0 producer */
	put_words(heap, useq, prog, n);
}

/* ---- the 3D command (work ring 1) ---- */

static u64 ld(u32 opc, u64 addr)
{
	return (opc & ((1U << 26) - 1)) | (addr >> 2) << 26;
}

static u64 frag_launch(u32 off, u32 chunks)
{
	return 0xf | (chunks & 0xf) << 4 | 1 << 8 | 1 << 16 | 1 << 19 | 1ULL << 32 | 3ULL << 36
		| (u64)(off >> 6) << 38;
}

static void job_3d(u8 *heap, u64 heap_pa, const struct gfx_target *t, const u32 rgba[4])
{
	const u32 S = GFX_HEAP_SCRATCH + 0x30000;
	const u32 q = S, cmd = S + 0x4000, ctx = S + 0x8000, useq = S + 0xc000;
	const u32 stamp = S + 0xd000, misc = S + 0x10000;
	const u32 pb = GFX_HEAP_SCRATCH + 0x12000;		/* the TA's PB Info */
	const u32 slot_blk = GFX_HEAP_SCRATCH + 0x10400;	/* and slot block */
	const u32 blka = cmd + 0x3b0, blkb = cmd + 0x68;
	const u64 D = data_va(EOT_PAGE);
	u32 tx, ty, mx, my, rgn, blk_a[15], prog[96], n = 0, off25, i, l1;
	u64 blk_b[20], pbe_va, w0, w1, pitch, npages, pa0;
	u8 *p;

	mtile_dims(t, &tx, &ty, &mx, &my);
	rgn = ((5 * mx * my + 3) / 4 * 4) / 4;

	/* register blocks: A (32-bit), B (64-bit) */
	blk_a[0] = 0xffff8212;			/* 0x15378/0x15380: end of tile */
	blk_a[1] = 0x300 | 1 << 2;
	blk_a[2] = gfx_f32_ratio(267949, 1000000ULL * t->width);	/* tan 15 / W */
	blk_a[3] = gfx_f32_ratio(267949, 1000000ULL * t->height);
	blk_a[4] = gfx_f32_ratio(1732051, 1000000ULL * t->width);	/* tan 60 / W */
	blk_a[5] = gfx_f32_ratio(1732051, 1000000ULL * t->height);
	blk_a[6] = gfx_f32_ratio(16ULL * t->width, 1);
	blk_a[7] = gfx_f32_ratio(16ULL * t->height, 1);
	blk_a[8] = (mx & 0x3ff) << 16 | (my & 0x3ff);	/* 0x16038 */
	blk_a[9] = 0;				/* 0x11f70 */
	blk_a[10] = 0x3f800000;			/* 0x15300 ISP_BGOBJDEPTH 1.0 */
	blk_a[11] = 0x300;			/* 0x15308 ISP_BGOBJVALS */
	blk_a[12] = 0x1f;			/* 0x15358 */
	blk_a[13] = 0;
	blk_a[14] = 0;
	memset(blk_b, 0, sizeof(blk_b));
	blk_b[0] = 0xa000;			/* 0x10008 utile_config */
	blk_b[1] = 0x22;			/* 0x15368/0x15370: background */
	blk_b[2] = 0x100 | 1 << 2;
	blk_b[3] = 0x88;			/* 0x10018 */
	blk_b[4] = data_va(11);			/* 0x15108 scissor base */
	blk_b[5] = data_va(12);			/* 0x15100 depth-bias base */
	blk_b[16] = data_va(MTILE_PAGE);	/* 0x16040: the PM's macro-tile array */
	blk_b[17] = rgn;			/* 0x16048 ISP_RGN */
	blk_b[18] = 0x10280;			/* 0x10038 tile_config (process empty tiles) */

	/* program: op 0x24 (3D start), wait, op 0x25 (3D end), op 0x18 */
#define W(v) (prog[n++] = (u32)(v))
#define ST(o, v) do { W(0x2000000e); W(gfx_fw_va(stamp + (o))); W(v); } while (0)
	W(0x24); W(gfx_fw_va(blka)); W(gfx_fw_va(blkb)); W(gfx_fw_va(pb)); W(gfx_fw_va(misc + 0x100));
	W(gfx_fw_va(cmd + 0x860)); W(gfx_fw_va(cmd + 0x864)); W(gfx_fw_va(cmd + 0x890));
	W(0x5a5a); W(gfx_fw_va(cmd)); W(0); W(0); W(0); W(TA_SLOT);
	W(0); W(0); W(0); W(0); W(gfx_fw_va(cmd + 0x748)); W(gfx_fw_va(cmd + 0x8c0));
	W(0); W(0); W(0); W(0); W(0); W(0); W(0); W(0); W(gfx_fw_va(misc));
	ST(0x10, 0x36363636);
	W(0x201);				/* wait: 3D done */
	ST(0, 0x44444444);
	off25 = 4 * n;
	W(0x25); W(0); W(gfx_fw_va(stamp + 0x14)); W(0x18181818); W(gfx_fw_va(pb));
	W(gfx_fw_va(slot_blk)); W(1); W(gfx_fw_va(misc + 0x100)); W(gfx_fw_va(cmd + 0x890));
	W(gfx_fw_va(cmd + 0x860)); W(0x5a5a); W(gfx_fw_va(cmd)); W(0); W(gfx_fw_va(cmd + 0x748));
	W(0); W(0); W(0); W(gfx_fw_va(useq + off25 + 0x48));
	ST(0xc, 0x25252525);
	W(0x40000018);
#undef ST
#undef W

	put_words(heap, blka, blk_a, 15);
	for (i = 0; i < 20; i++)
		put64(heap, blkb + 8 * i, blk_b[i]);

	/* USC: background state program (0x100), end of tile (0x300), clear pixel shader (0x400) */
	p = heap + SHADER;
	put64(p, 0x100, ld(0x1000017, D + 0x4c0));
	put64(p, 0x108, ld(0x600003, D + 0x640));
	put64(p, 0x110, frag_launch(0x400, 2));
	memcpy(p + 0x118, G10_STOP, 2);
	put64(p, 0x300, ld(0x800017, D));
	put64(p, 0x308, ld(0x100013, D + 0xc0));
	put64(p, 0x310, ld(0x800003, D + 0xc8));
	put64(p, 0x318, frag_launch(0x500, 3));
	memcpy(p + 0x320, G10_WAIT, 2);
	p[0x322] = 0x40;			/* jump to 0x580 */
	p[0x323] = 0xc0;
	put32(p, 0x324, 0x580);
	for (i = 0; i < 4; i++) {		/* r0..r3 = the colour (f32), 10-bit tile store */
		p[0x400 + 6 * i] = 0x52;
		p[0x401 + 6 * i] = 2 * i;
		put32(p, 0x402 + 6 * i, rgba[i]);
	}
	memcpy(p + 0x418, STORE_F32_10, 8);
	memcpy(p + 0x420, G10_STOP, 2);
	memcpy(p + 0x500, AGC_EOT, sizeof(AGC_EOT));
	memcpy(p + 0x580, G10_STOP, 2);

	/* end-of-tile / background data block: the PBE image descriptor and state */
	pbe_va = GFX_FB_VA + (t->fb_pa & (GFX_GPU_PAGE - 1));
	pitch = (u64)(t->stride_px * 4 / 16 - 1) << 12;
	w0 = (((FMT_W0 & ~0x3fULL) | 0x02) & 0x007fffff) | (u64)((t->width - 1) & 0x1ff) << 23;
	w1 = ((t->width - 1) >> 9 & 0x1f) | ((t->height - 1) & 0x3fff) << 5;
	p = heap + EOT_HEAP;
	put32(p, 0x00, (u32)w0);
	put32(p, 0x04, (u32)w1);
	put32(p, 0x08, (u32)(pbe_va >> 4));
	put32(p, 0x0c, (u32)((pbe_va >> 36) | pitch));
	put32(p, 0x14, 0xc0000000);
	put32(p, 0xc0, 0x000e0000);
	put32(p, 0xc4, 0x340);
	put64(p, 0xc8, D + 0xd0);
	put32(p, 0xd0, 0);			/* PBE selectors */
	put32(p, 0xd4, 1);
	for (i = 0; i < 4; i++)
		put32(p, 0xd8 + 4 * i, rgba[i]);
	put32(p, 0x158, 0x3f800000);
	put32(p, 0x164, 0x3f800000);
	put32(p, 0x238, FMT_PBE);
	put32(p, 0x498, FMT_PBE);
	put32(p, 0x258, 0x81101);
	put32(p, 0x4c0, FMT_BGDESC);
	put32(p, 0x4c4, 0x000007e0);
	put32(p, 0x4c8, 0x50000000);
	put32(p, 0x4cc, 0x00000201);
	put64(p, 0x640, D + 0x648);
	put32(p, 0x648, 0);
	put32(p, 0x64c, FMT_BGSTATE);
	put32(p, 0x694, 1);
	put32(p, 0x698, 0x00400081);
	put32(p, 0x6dc, 0xffffffff);
	gpu_map(heap, heap_pa, D, EOT_HEAP, L1B, L2B, 1);

	/* the scanout buffer at GFX_FB_VA: L0 entry, one L2 table per 2 MiB */
	pa0 = t->fb_pa & ~(u64)(GFX_GPU_PAGE - 1);
	npages = (t->fb_pa - pa0 + 4ULL * t->stride_px * t->rows + GFX_GPU_PAGE - 1) / GFX_GPU_PAGE;
	put32(heap, GFX_HEAP_GPU_ROOT + 4 * ((GFX_FB_VA >> 30) & 0x3ff),
	      (u32)(((heap_pa + FB_L1) >> 12) << 4) | 1);
	for (l1 = 0; l1 < (npages + 127) / 128; l1++) {
		u32 l2 = FB_L2 + 0x400 * l1;

		put64(heap, FB_L1 + 8 * (((GFX_FB_VA >> 21) & 0x1ff) + l1), (heap_pa + l2) | 3);
		for (i = 0; i < 128 && 128 * l1 + i < npages; i++)
			put64(heap, l2 + 8 * i, (pa0 + (u64)GFX_GPU_PAGE * (128 * l1 + i)) | 1);
	}

	/* the spare target page (pre-filled, any stray store shows) */
	memset(heap + PBE_HEAP, 0xa5, GFX_GPU_PAGE);
	gpu_map(heap, heap_pa, data_va(PBE_PAGE), PBE_HEAP, L1B, L2B, 1);
	gpu_map(heap, heap_pa, GFX_USC_BASE, SHADER, L1A, L2A, 1);
	gpu_map(heap, heap_pa, data_va(1), BUFFER, L1B, L2B, 1);
	gpu_map(heap, heap_pa, data_va(8), 0x13c000, L1B, L2B, 1);
	gpu_map(heap, heap_pa, data_va(10), 0x144000, L1B, L2B, 1);
	gpu_map(heap, heap_pa, data_va(11), 0x124000, L1B, L2B, 1);
	gpu_map(heap, heap_pa, data_va(12), 0x128000, L1B, L2B, 1);

	/* queue, command (type 1) */
	queue(heap, GFX_RING1_ENT, 1, q, cmd, S);
	put32(heap, cmd + 0x00, 1);
	put32(heap, cmd + 0x1c, gfx_fw_va(ctx));		/* context state */
	put32(heap, ctx, gfx_fw_va(S + 0xe000));
	put32(heap, S + 0x9004, gfx_fw_va(S + 0xa000));
	put32(heap, S + 0x9008, gfx_fw_va(S + 0xf000));
	put32(heap, S + 0xa004, gfx_fw_va(S + 0xb000));
	put32(heap, cmd + 0x14, gfx_fw_va(useq));
	put32(heap, cmd + 0x18, 4 * n);
	put32(heap, cmd + 0x8d8, gfx_fw_va(misc + 0x200));
	put32(heap, cmd + 0x8dc, gfx_fw_va(misc + 0x240));
	put32(heap, cmd + 0x89c, gfx_fw_va(stamp + 8));		/* completion record */
	put32(heap, cmd + 0x8a0, 0);
	put32(heap, cmd + 0x8a4, GFX_3D_DONE_VAL);
	put32(heap, cmd + 0x8a8, 0);
	put32(heap, misc + 0x0, 1);
	put32(heap, misc + 0x4, 0);
	put_words(heap, useq, prog, n);

	/* the 3D command reads the TA's slot block and PB Info when it retires */
	put32(heap, cmd + 0x20, gfx_fw_va(slot_blk));
	put32(heap, cmd + 0x24, gfx_fw_va(pb));
	put32(heap, pb + 0xbc, gfx_fw_va(pb + 0x800));
}

void gfx_job_clear(u8 *heap, u64 heap_pa, const struct gfx_target *t, const u32 rgba[4])
{
	job_ta(heap, heap_pa, t);
	job_3d(heap, heap_pa, t, rgba);
}
