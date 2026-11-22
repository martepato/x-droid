// SPDX-License-Identifier: MIT
/*
 * kms-flip: page flips on the A11 display through KMS (x-droid GPU driver
 * milestone K3d, docs/GPU-DRIVER.md; the driver is drivers/gpu/drm/h10p).
 *
 *   kms-flip [CARD] [FRAMES]     default /dev/dri/card1, 300 frames
 *   kms-flip grad [SECONDS]      10-bit gradient test, default 15 s
 *   kms-flip argb [CARD] [FRAMES]  the flips with ARGB8888 buffers (alpha 0)
 *   kms-flip overlay [SECONDS]   the overlay plane over the primary, default 20 s
 *
 * Two XRGB8888 dumb buffers on a dark blue background; every frame draws a
 * white bar 64 rows further down into the buffer not being scanned out and
 * flips to it with a completion event, then waits for that event. Prints
 * the frames per second over the run and how many events skipped a vblank
 * sequence number (a flip that took more than one frame). A torn frame
 * would show the bar split; at 60 Hz the bar crosses the screen in about
 * 0.65 s.
 *
 * "grad": one XRGB2101010 buffer with four horizontal bands, top to
 * bottom: a dark grey ramp (black to a quarter, 256 levels of 10 bits), the
 * same ramp rounded to 8-bit steps (64 levels), a full black-to-white ramp
 * in 10 bits (1024 levels) and the same in 8-bit steps (256 levels). If
 * the 10 bits reach the panel, bands 1 and 3 look smoother (no visible
 * steps) than bands 2 and 4.
 *
 * "overlay": the primary plane shows dark blue with a white stripe every
 * 200 rows. The overlay plane (GenPipe 1) shows a 512x512 ARGB8888 square
 * that moves across the screen: its top half opaque red, its bottom-left
 * quarter green at 50 % (premultiplied, the stripes dimmed behind it), its
 * bottom-right quarter fully transparent (only the stripes). Prints the
 * position updates per second.
 *
 * Holds DRM master while it runs: the console comes back when it exits.
 *
 * Freestanding: raw aarch64 Linux syscalls, no libc, static.
 */

#define PROG "kms-flip"
#include "sys.h"

#define SYS_ioctl		29
#define SYS_clock_gettime	113
#define CLOCK_MONOTONIC		1

static long kms_ioctl(int fd, unsigned long req, void *arg)
{
	return sys6(SYS_ioctl, fd, (long)req, (long)arg, 0, 0, 0);
}

#include "kms.h"

#define BG	0x00102040u
#define BAR	0x00ffffffu
#define BAR_H	64

struct timespec64 { long sec, nsec; };

static u64 now_us(void)
{
	struct timespec64 t;

	sys6(SYS_clock_gettime, CLOCK_MONOTONIC, (long)&t, 0, 0, 0, 0);
	return (u64)t.sec * 1000000 + (u64)t.nsec / 1000;
}

static void put_dec(const char *label, u64 v)
{
	char buf[24];
	int i = 23;

	buf[i] = 0;
	do {
		buf[--i] = '0' + v % 10;
		v /= 10;
	} while (v && i);
	out(1, label);
	out(1, buf + i);
}

static void must(const char *what, long ret)
{
	char buf[8];

	if (ret < 0 && ret > -4096) {
		hex(buf, (u64)-ret, 2);
		out(2, PROG ": ");
		out(2, what);
		out(2, " failed: error -");
		out(2, buf);
		out(2, "\n");
		quit(1);
	}
}

static void rows(struct kms *k, struct kms_buf *b, u32 y0, u32 n, u32 v)
{
	u32 x, y, stride = b->pitch / 4;

	for (y = y0; y < y0 + n && y < k->height; y++)
		for (x = 0; x < k->width; x++)
			b->map[y * stride + x] = v;
}

static void grey10(struct kms *k, struct kms_buf *b, u32 y0, u32 y1, u32 top, int step8)
{
	u32 x, y, v, stride = b->pitch / 4;

	for (x = 0; x < k->width; x++) {
		v = (u32)((u64)x * top / (k->width - 1));	/* 0..top, 10-bit code */
		if (step8)
			v &= ~3u;				/* an 8-bit level */
		v = v << 20 | v << 10 | v;
		for (y = y0; y < y1; y++)
			b->map[y * stride + x] = v;
	}
}

static void grad(u64 seconds)
{
	struct kms k;
	struct kms_buf b;
	u32 q;

	must("open", kms_open(&k, "/dev/dri/card1"));
	must("XRGB2101010 buffer", kms_new_buf_fmt(&k, &b, KMS_FMT_XRGB2101010));
	q = k.height / 4;
	grey10(&k, &b, 0, q, 255, 0);
	grey10(&k, &b, q, 2 * q, 255, 1);
	grey10(&k, &b, 2 * q, 3 * q, 1023, 0);
	grey10(&k, &b, 3 * q, k.height, 1023, 1);
	__asm__ volatile("dsb st" ::: "memory");
	must("SETCRTC (XRGB2101010)", kms_set(&k, &b));
	put_dec(PROG ": grad: 10-bit / 8-bit bands for ", seconds);
	out(1, " s\n");
	{
		struct { long sec, nsec; } ts = { (long)seconds, 0 };

		sys6(SYS_nanosleep, (long)&ts, 0, 0, 0, 0, 0);
	}
	quit(0);
}

#define OV	512

static void overlay(u64 seconds)
{
	struct kms k;
	struct kms_buf bg, ov;
	u32 plane, x, y, i, n = 0, stride;
	int px = 0, py = 0, dx = 7, dy = 9;
	u64 t0, t1, end;

	must("open", kms_open(&k, "/dev/dri/card1"));
	must("find overlay plane", kms_find_overlay(&k, &plane));
	must("background", kms_new_buf(&k, &bg));
	stride = bg.pitch / 4;
	for (y = 0; y < k.height; y++)
		for (x = 0; x < k.width; x++)
			bg.map[y * stride + x] = y % 200 < 40 ? 0x00ffffffu : BG;
	must("ARGB8888 overlay buffer", kms_new_buf_size(&k, &ov, 0x34325241, OV, OV));
	stride = ov.pitch / 4;
	for (y = 0; y < OV; y++)
		for (x = 0; x < OV; x++)
			ov.map[y * stride + x] = y < OV / 2 ? 0xffff0000u :	/* opaque red */
						 x < OV / 2 ? 0x80008000u :	/* 50 % green */
						 0;				/* transparent */
	__asm__ volatile("dsb st" ::: "memory");
	must("SETCRTC", kms_set(&k, &bg));
	put_dec(PROG ": overlay plane ", plane);
	out(1, ", 512x512 ARGB8888 moving over the primary\n");
	t0 = now_us();
	end = t0 + seconds * 1000000;
	do {
		must("SETPLANE", kms_set_plane(&k, plane, &ov, px, py, OV, OV));
		n++;
		px += dx;
		py += dy;
		if (px < 0 || px > (int)(k.width - OV)) {
			dx = -dx;
			px += 2 * dx;
		}
		if (py < 0 || py > (int)(k.height - OV)) {
			dy = -dy;
			py += 2 * dy;
		}
		t1 = now_us();
	} while (t1 < end);
	must("SETPLANE off", kms_set_plane(&k, plane, 0, 0, 0, 0, 0));
	i = (u32)((u64)n * 100000000 / (t1 - t0 ? t1 - t0 : 1));
	put_dec(PROG ": ", n);
	put_dec(" overlay updates, ", i / 100);
	put_dec(".", i % 100 / 10);
	put_dec("", i % 10);
	out(1, " per s\n");
	quit(0);
}

static void run(int argc, char **argv)
{
	u32 fourcc = KMS_FMT_XRGB8888;
	const char *card;

	if (argc > 1 && seq(argv[1], "argb")) {
		fourcc = 0x34325241;	/* 'AR24': the fourth byte, 0 here, is alpha */
		argc--;
		argv++;
	}
	card = argc > 1 ? argv[1] : "/dev/dri/card1";
	u32 frames = 300, i, bar_y[2] = { 0, 0 }, y = 0;
	u32 skipped = 0, prev_seq = 0;
	struct kms k;
	struct kms_buf b[2];
	struct kms_event_vblank ev;
	u64 t0 = 0, t1 = 0, n;

	if (argc > 1 && seq(argv[1], "overlay")) {
		n = 20;
		if (argc > 2 && (!parse(argv[2], &n) || !n || n > 3600))
			fail("usage: kms-flip overlay [SECONDS]");
		overlay(n);
	}
	if (argc > 1 && seq(argv[1], "grad")) {
		n = 15;
		if (argc > 2 && (!parse(argv[2], &n) || !n || n > 3600))
			fail("usage: kms-flip grad [SECONDS]");
		grad(n);
	}
	if (argc > 2) {
		if (!parse(argv[2], &n) || !n || n > 100000)
			fail("usage: kms-flip [CARD] [FRAMES]");
		frames = (u32)n;
	}
	must("open", kms_open(&k, card));
	put_dec(PROG ": mode ", k.width);
	put_dec("x", k.height);
	put_dec(" at ", k.mode.vrefresh);
	out(1, " Hz\n");
	for (i = 0; i < 2; i++) {
		must("dumb buffer", kms_new_buf_fmt(&k, &b[i], fourcc));
		rows(&k, &b[i], 0, k.height, BG);
	}
	must("SETCRTC", kms_set(&k, &b[0]));

	for (i = 1; i <= frames; i++) {
		struct kms_buf *back = &b[i & 1];

		rows(&k, back, bar_y[i & 1], BAR_H, BG);	/* its old bar */
		y = (y + BAR_H) % k.height;
		rows(&k, back, y, BAR_H, BAR);
		bar_y[i & 1] = y;
		__asm__ volatile("dsb st" ::: "memory");
		must("PAGE_FLIP", kms_flip(&k, back, i));
		must("flip event", kms_wait_flip(&k, &ev));
		if (i == 1)
			t0 = now_us();
		else if (ev.sequence != prev_seq + 1)
			skipped++;
		prev_seq = ev.sequence;
		t1 = now_us();
	}
	if (frames > 1) {
		u64 fps100 = (u64)(frames - 1) * 100000000 / (t1 - t0 ? t1 - t0 : 1);

		put_dec(PROG ": ", frames);
		put_dec(" flips, ", fps100 / 100);
		put_dec(".", fps100 % 100 / 10);
		put_dec("", fps100 % 10);
		put_dec(" flips/s, vblank sequence skipped ", skipped);
		out(1, " times\n");
	}
	quit(0);
}

ENTRY(run);
