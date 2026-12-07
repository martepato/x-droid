// SPDX-License-Identifier: MIT
/*
 * pvr-cube: render the cube from userspace through powervr's UAPI on the A11
 * (x-droid GPU driver milestone K2c-3, docs/GPU-DRIVER.md).
 *
 *   pvr-cube [show | dump FILE] [at DEG] [W H]    default 75 degrees, 256 x 256
 *   pvr-cube queue [W H]
 *   pvr-cube kms [SECONDS]                       default 10 s, /dev/dri/card1
 *   pvr-cube kms10 [SECONDS]                     the same in XRGB2101010
 *
 * Creates a VM and three buffers in it: the VDM stream with its PPP state
 * and vertices (general heap), the shaders (USC code heap) and the render
 * target (general heap). Builds the cube's draw into them with the kernel's
 * own render library (kernel/gfx/xdroid-gfx-render.c, compiled in, the code
 * proven on the phone; here relocated to the client's addresses), submits
 * two renders at different angles (SUBMIT_JOBS with an Apple render job)
 * and checks the pixels: the corners must hold the clear colour, the centre
 * a cube face, and no pixel may keep the poison the target was filled with.
 * "show" also copies the image to the middle of /dev/fb0, converted from
 * x2r10g10b10 to the framebuffer device's own format (simpledrm's fbdev
 * emulation is XRGB8888, not the panel's format; stop the console drawing
 * over it first: echo 0 > /sys/class/vtconsole/vtcon1/bind). "dump FILE"
 * writes the second render's pixels (x2r10g10b10, width x height, no row
 * padding) to FILE.
 *
 * "queue" (K2c-4): the same renders through a render context instead: two
 * jobs queued at once, the second waiting for the first's syncobj and
 * signalling another, which the tool then waits for; both targets checked.
 *
 * "kms" (K3d): the cube spinning on the whole screen through the display's
 * KMS driver (drivers/gpu/drm/h10p). Two XRGB8888 dumb buffers of the
 * display are exported (PRIME) into powervr and mapped into the VM; every
 * frame the GPU renders the cube at the next angle (one degree per frame)
 * straight into the buffer not being scanned out (render format 1,
 * xrgb8888), then the tool flips to it and waits for the flip's event. No
 * copies. Prints frames per second and the average render time. "kms10":
 * the same with XRGB2101010 buffers and render format 0 (x2r10g10b10).
 *
 * Needs a kernel booted with powervr.apple_selftest=1 (the kernel's job
 * must have run once; a running cube, selftest 2, makes submissions -EBUSY).
 *
 * Freestanding: raw aarch64 Linux syscalls, no libc, static.
 */

#define PROG "pvr-cube"
#include "sys.h"
#include "pvr-uapi.h"

/* the render library, built in (it needs memset and memcpy) */
#include "../../kernel/gfx/xdroid-gfx-render.c"

#define SYS_ioctl	29
#define SYS_clock_gettime	113
#define CLOCK_MONOTONIC	1
#define O_WRONLY	1
#define O_CREAT		0100
#define O_TRUNC		01000

/* linux/fb.h: FBIOGET_VSCREENINFO and the start of struct fb_var_screeninfo */
#define FBIOGET_VSCREENINFO	0x4600
struct fb_bitfield { u32 offset, length, msb_right; };
struct fb_var {
	u32 xres, yres, xres_virtual, yres_virtual, xoffset, yoffset, bits_per_pixel, grayscale;
	struct fb_bitfield red, green, blue, transp;
	u32 rest[24];		/* the remaining fields; 160 bytes in all */
};

#define POISON		0xdeadbeefu
#define CLEAR		0xe66337ffu	/* (0.6, 0.2, 1, 1) as x2r10g10b10, as measured */

void *memset(void *s, int c, size_t n)
{
	volatile unsigned char *p = s;

	while (n--)
		*p++ = (unsigned char)c;
	return s;
}

void *memcpy(void *d, const void *s, size_t n)
{
	volatile unsigned char *dp = d;
	const unsigned char *sp = s;

	while (n--)
		*dp++ = *sp++;
	return d;
}

static int fd;

static long xioctl(unsigned long req, void *arg)
{
	return sys6(SYS_ioctl, fd, (long)req, (long)arg, 0, 0, 0);
}

static long kms_ioctl(int kfd, unsigned long req, void *arg)
{
	return sys6(SYS_ioctl, kfd, (long)req, (long)arg, 0, 0, 0);
}

#include "kms.h"

static void put_hex(const char *label, u64 v, int width)
{
	char buf[24];

	hex(buf, v, width);
	out(1, label);
	out(1, buf);
}

static void must(const char *what, long ret)
{
	if (ret < 0 && ret > -4096) {
		out(2, PROG ": ");
		out(2, what);
		put_hex(" failed: error -", (u64)-ret, 2);
		out(1, "\n");
		quit(1);
	}
}

/* a buffer object, CPU-mapped and mapped into the VM at va */
static volatile u32 *new_bo(x_u32 vm, x_u64 size, x_u64 va, x_u32 *handle)
{
	struct x_pvr_create_bo_args bo = { size, 0, 0, X_PVR_BO_ALLOW_CPU_USERSPACE_ACCESS };
	struct x_pvr_get_bo_mmap_offset_args mo = { 0 };
	struct x_pvr_vm_map_args m = { 0 };
	long map;

	must("CREATE_BO", xioctl(X_IOCTL_PVR_CREATE_BO, &bo));
	mo.handle = bo.handle;
	must("GET_BO_MMAP_OFFSET", xioctl(X_IOCTL_PVR_GET_BO_MMAP_OFFSET, &mo));
	map = sys6(SYS_mmap, 0, (long)size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (long)mo.offset);
	must("mmap", map);
	m.vm_context_handle = vm;
	m.device_addr = va;
	m.handle = bo.handle;
	m.size = size;
	must("VM_MAP", xioctl(X_IOCTL_PVR_VM_MAP, &m));
	*handle = bo.handle;
	return (volatile u32 *)map;
}

/*
 * One render job: synchronous in VM vm (ctx 0), or queued on context ctx
 * (vm 0) with nops sync operations.
 */
static long submit(x_u32 vm, x_u32 ctx, x_u64 stream_va, x_u64 target_va, const struct gfx_target *t,
		   struct x_pvr_sync_op *ops, x_u32 nops)
{
	struct x_pvr_apple_render r = { 0 };
	struct x_pvr_job job = { 0 };
	struct x_pvr_submit_jobs_args args = { { 0 } };

	r.magic = X_PVR_APPLE_RENDER_MAGIC;
	r.vm_context_handle = vm;
	r.stream_va = stream_va;
	r.target_va = target_va;
	r.width = t->width;
	r.height = t->height;
	r.stride_px = t->stride_px;
	r.format = t->format;
	r.clear_rgba[0] = gfx_f32_ratio(6, 10);
	r.clear_rgba[1] = gfx_f32_ratio(2, 10);
	r.clear_rgba[2] = gfx_f32_ratio(1, 1);
	r.clear_rgba[3] = gfx_f32_ratio(1, 1);
	job.type = 0;		/* geometry: the whole render */
	job.context_handle = ctx;
	job.sync_ops.stride = sizeof(struct x_pvr_sync_op);
	job.sync_ops.count = nops;
	job.sync_ops.array = (x_u64)(long)ops;
	job.cmd_stream_len = sizeof(r);
	job.cmd_stream = (x_u64)(long)&r;
	args.jobs.stride = sizeof(job);
	args.jobs.count = 1;
	args.jobs.array = (x_u64)(long)&job;
	return xioctl(X_IOCTL_PVR_SUBMIT_JOBS, &args);
}

static long render(x_u32 vm, x_u64 stream_va, x_u64 target_va, const struct gfx_target *t)
{
	return submit(vm, 0, stream_va, target_va, t, 0, 0);
}

/* count the target's pixels; 0 if it holds a correct cube render, else 1 */
static int check(volatile u32 *target, const struct gfx_target *t)
{
	u64 x, y, clear = 0, poison = 0, other = 0;
	u32 c, centre = target[(t->height / 2) * t->stride_px + t->width / 2];
	int bad;

	for (y = 0; y < t->height; y++)
		for (x = 0; x < t->width; x++) {
			c = target[y * t->stride_px + x];
			if (c == CLEAR)
				clear++;
			else if (c == POISON)
				poison++;
			else
				other++;
		}
	put_hex("corner ", target[0], 8);
	put_hex(", centre ", centre, 8);
	put_hex(", clear ", clear, 6);
	put_hex(" cube ", other, 6);
	put_hex(" untouched ", poison, 6);
	bad = target[0] != CLEAR || target[(t->height - 1) * t->stride_px + t->width - 1] != CLEAR ||
	      centre == CLEAR || centre == POISON || poison || !other;
	out(1, bad ? "  WRONG\n" : "  ok\n");
	return bad;
}

static long long now_ns(void)
{
	long ts[2] = { 0, 0 };

	sys6(SYS_clock_gettime, CLOCK_MONOTONIC, (long)ts, 0, 0, 0, 0);
	return ts[0] * 1000000000LL + ts[1];
}

/*
 * K2c-4: a render context, two jobs queued at once (30 and 45 degrees, own
 * stream and target each), job 2 waiting for job 1's syncobj A and
 * signalling B; wait for B, check both targets.
 */
static int queue_test(const struct gfx_target *t, x_u64 target_size)
{
	const x_u64 stream_va[2] = { 0x2000000000ULL, 0x2000010000ULL };
	const x_u64 target_va[2] = { 0x2000100000ULL, 0x2000100000ULL + 0x4000000ULL };
	const x_u64 usc_va = 0x1180000000ULL;
	struct x_pvr_vm_context_args vm = { 0 };
	struct x_pvr_create_context_args cc = { 0 };
	struct x_syncobj_create sa = { 0 }, sb = { 0 };
	struct x_pvr_sync_op ops1[1], ops2[2];
	struct x_syncobj_wait w = { 0 };
	volatile u32 *stream[2], *usc, *target[2];
	x_u32 hs[2], hu, ht[2], mvp[16], i;
	long long t0, t_submit, t_done;
	long err;
	int bad = 0;

	must("CREATE_VM_CONTEXT", xioctl(X_IOCTL_PVR_CREATE_VM_CONTEXT, &vm));
	usc = new_bo(vm.handle, 0x4000, usc_va, &hu);
	for (i = 0; i < 2; i++) {
		stream[i] = new_bo(vm.handle, 0x4000, stream_va[i], &hs[i]);
		target[i] = new_bo(vm.handle, target_size, target_va[i], &ht[i]);
		/*
		 * Each draw needs its own shader block: the vertex state program
		 * holds the address of its stream's vertex pointer.
		 */
		gfx_cube_mvp(i ? 45 : 30, t->width, t->height, mvp);
		gfx_cube_draw((u8 *)stream[i], stream_va[i], (u8 *)usc + 0x1000 * i,
			      (u32)(usc_va - GFX_USC_BASE) + 0x1000 * i, t, mvp);
		for (x_u64 j = 0; j < target_size / 4; j++)
			target[i][j] = POISON;
	}
	cc.type = 0;			/* render */
	cc.vm_context_handle = vm.handle;
	must("CREATE_CONTEXT", xioctl(X_IOCTL_PVR_CREATE_CONTEXT, &cc));
	must("SYNCOBJ_CREATE", xioctl(X_IOCTL_SYNCOBJ_CREATE, &sa));
	must("SYNCOBJ_CREATE", xioctl(X_IOCTL_SYNCOBJ_CREATE, &sb));
	out(1, "  queue: render context, syncobjs A and B\n");

	ops1[0] = (struct x_pvr_sync_op){ sa.handle, X_PVR_SYNC_OP_FLAG_SIGNAL, 0 };
	ops2[0] = (struct x_pvr_sync_op){ sa.handle, X_PVR_SYNC_OP_FLAG_WAIT, 0 };
	ops2[1] = (struct x_pvr_sync_op){ sb.handle, X_PVR_SYNC_OP_FLAG_SIGNAL, 0 };
	t0 = now_ns();
	err = submit(0, cc.handle, stream_va[0], target_va[0], t, ops1, 1);
	must("SUBMIT_JOBS (job 1, signals A)", err);
	err = submit(0, cc.handle, stream_va[1], target_va[1], t, ops2, 2);
	must("SUBMIT_JOBS (job 2, waits for A, signals B)", err);
	t_submit = now_ns();

	w.handles = (x_u64)(long)&sb.handle;
	w.count_handles = 1;
	w.timeout_nsec = now_ns() + 5000000000LL;
	err = xioctl(X_IOCTL_SYNCOBJ_WAIT, &w);
	t_done = now_ns();
	put_hex("  queue: both submitted after ", (u64)(t_submit - t0) / 1000, 6);
	put_hex(" us, B signalled after ", (u64)(t_done - t0) / 1000, 6);
	out(1, " us\n");
	if (err) {
		put_hex("  queue: SYNCOBJ_WAIT error -", (u64)-err, 2);
		out(1, "\n");
		bad++;
	}
	for (i = 0; i < 2; i++) {
		put_hex("  queued render at ", i ? 45 : 30, 3);
		out(1, " degrees: ");
		bad += check(target[i], t);
	}

	{
		struct x_pvr_destroy_context_args dc = { cc.handle, 0 };
		struct x_syncobj_destroy sd = { 0 };
		struct x_gem_close cl = { 0 };

		must("DESTROY_CONTEXT", xioctl(X_IOCTL_PVR_DESTROY_CONTEXT, &dc));
		sd.handle = sa.handle;
		xioctl(X_IOCTL_SYNCOBJ_DESTROY, &sd);
		sd.handle = sb.handle;
		xioctl(X_IOCTL_SYNCOBJ_DESTROY, &sd);
		cl.handle = hu;
		xioctl(X_IOCTL_GEM_CLOSE, &cl);
		for (i = 0; i < 2; i++) {
			cl.handle = hs[i];
			xioctl(X_IOCTL_GEM_CLOSE, &cl);
			cl.handle = ht[i];
			xioctl(X_IOCTL_GEM_CLOSE, &cl);
		}
		xioctl(X_IOCTL_PVR_DESTROY_VM_CONTEXT, &vm);
	}
	return bad;
}

/* read a small decimal from a sysfs file */
static u64 read_num(const char *path, int field)
{
	char buf[64];
	long f = sys6(SYS_openat, AT_FDCWD, (long)path, O_RDONLY, 0, 0, 0), n, i;
	u64 v = 0;

	if (f < 0)
		return 0;
	n = sys6(SYS_read, f, (long)buf, sizeof(buf) - 1, 0, 0, 0);
	sys6(SYS_close, f, 0, 0, 0, 0, 0);
	for (i = 0; i < n && field; i++)	/* "W,H": field 1 is after the comma */
		if (buf[i] == ',')
			field--;
	for (; i < n && buf[i] >= '0' && buf[i] <= '9'; i++)
		v = v * 10 + (buf[i] - '0');
	return v;
}

/* one x2r10g10b10 channel (10 bits at shift) into a framebuffer bitfield */
static u32 field(u32 c, int shift, const struct fb_bitfield *f)
{
	u32 v = (c >> shift) & 0x3ff;

	if (!f->length || f->length > 10)
		return 0;
	return (v >> (10 - f->length)) << f->offset;
}

static void show(volatile u32 *img, const struct gfx_target *t)
{
	u64 fw = read_num("/sys/class/graphics/fb0/virtual_size", 0);
	u64 fh = read_num("/sys/class/graphics/fb0/virtual_size", 1);
	u64 stride = read_num("/sys/class/graphics/fb0/stride", 0), x0, y0, y, x;
	struct fb_var var = { 0 };
	long fb, map;

	if (!fw || !fh || !stride || fw < t->width || fh < t->height) {
		out(1, "  show: no usable /dev/fb0\n");
		return;
	}
	fb = sys6(SYS_openat, AT_FDCWD, (long)"/dev/fb0", O_RDWR, 0, 0, 0);
	if (fb < 0)
		return;
	if (sys6(SYS_ioctl, fb, FBIOGET_VSCREENINFO, (long)&var, 0, 0, 0) < 0 || var.bits_per_pixel != 32) {
		out(1, "  show: /dev/fb0 is not 32 bits per pixel\n");
		sys6(SYS_close, fb, 0, 0, 0, 0, 0);
		return;
	}
	put_hex("  /dev/fb0: red ", var.red.offset, 2);
	put_hex("/", var.red.length, 2);
	put_hex(", green ", var.green.offset, 2);
	put_hex("/", var.green.length, 2);
	put_hex(", blue ", var.blue.offset, 2);
	put_hex("/", var.blue.length, 2);
	out(1, " (offset/bits)\n");
	map = sys6(SYS_mmap, 0, (long)(stride * fh), PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
	sys6(SYS_close, fb, 0, 0, 0, 0, 0);
	if (map < 0 && map > -4096)
		return;
	x0 = (fw - t->width) / 2;
	y0 = (fh - t->height) / 2;
	for (y = 0; y < t->height; y++)
		for (x = 0; x < t->width; x++) {
			u32 c = img[y * t->stride_px + x];

			((volatile u32 *)(map + (y0 + y) * stride))[x0 + x] =
				field(c, 20, &var.red) | field(c, 10, &var.green) | field(c, 0, &var.blue);
		}
	sys6(SYS_munmap, map, (long)(stride * fh), 0, 0, 0, 0);
	out(1, "  shown in the middle of /dev/fb0\n");
}

static void dump(volatile u32 *img, const struct gfx_target *t, const char *path)
{
	long f = sys6(SYS_openat, AT_FDCWD, (long)path, O_WRONLY | O_CREAT | O_TRUNC, 0644, 0, 0);
	u64 y;

	if (f < 0) {
		out(1, "  dump: cannot create the file\n");
		return;
	}
	for (y = 0; y < t->height; y++)
		sys6(SYS_write, f, (long)(img + y * t->stride_px), (long)(4 * t->width), 0, 0, 0);
	sys6(SYS_close, f, 0, 0, 0, 0, 0);
	out(1, "  dumped (x2r10g10b10, no row padding)\n");
}

/* K3d: the cube on the whole screen through KMS, rendered into the scanout buffers */
static int kms_cube(u64 seconds, int ten)
{
	const x_u64 stream_va = 0x2000000000ULL, usc_va = 0x1180000000ULL;
	const x_u64 target_va[2] = { 0x2000100000ULL, 0x2000100000ULL + 0x1000000ULL };
	struct x_pvr_vm_context_args vm = { 0 };
	struct gfx_target t = { 0 };
	struct kms k;
	struct kms_buf b[2];
	struct kms_event_vblank ev;
	volatile u32 *stream, *usc;
	x_u32 h_stream, h_usc, h_target[2], mvp[16], i, frames;
	long long t0, t_render = 0, ts;
	long err;

	must("open /dev/dri/card1", kms_open(&k, "/dev/dri/card1"));
	must("CREATE_VM_CONTEXT", xioctl(X_IOCTL_PVR_CREATE_VM_CONTEXT, &vm));
	for (i = 0; i < 2; i++) {
		struct kms_prime_handle ex = { 0, 0x80000 | O_RDWR, -1 }, im = { 0, 0, -1 };
		struct x_pvr_vm_map_args m = { 0 };

		must("dumb buffer", kms_new_buf_fmt(&k, &b[i], ten ? KMS_FMT_XRGB2101010 :
								       KMS_FMT_XRGB8888));
		ex.handle = b[i].handle;
		must("PRIME_HANDLE_TO_FD", kms_ioctl(k.fd, KMS_IOCTL_PRIME_HANDLE_TO_FD, &ex));
		im.fd = ex.fd;
		must("PRIME_FD_TO_HANDLE (powervr)", xioctl(KMS_IOCTL_PRIME_FD_TO_HANDLE, &im));
		sys6(SYS_close, ex.fd, 0, 0, 0, 0, 0);
		m.vm_context_handle = vm.handle;
		m.device_addr = target_va[i];
		m.handle = im.handle;
		m.size = (b[i].size + 0x3fff) & ~0x3fffULL;
		must("VM_MAP (scanout buffer)", xioctl(X_IOCTL_PVR_VM_MAP, &m));
		h_target[i] = im.handle;
	}
	t.width = k.width;
	t.height = k.height;
	t.stride_px = b[0].pitch / 4;
	t.rows = k.height;
	t.format = ten ? GFX_FMT_X2R10G10B10 : GFX_FMT_XRGB8888;
	if (t.width > 1152 || t.height > 2464 || b[0].pitch % 16)
		fail("kms: mode too large for the render library");
	stream = new_bo(vm.handle, 0x4000, stream_va, &h_stream);
	usc = new_bo(vm.handle, 0x4000, usc_va, &h_usc);
	out(1, ten ? "pvr-cube: XRGB2101010\n" : "pvr-cube: XRGB8888\n");
	put_hex("pvr-cube: kms ", t.width, 4);
	put_hex(" x ", t.height, 4);
	put_hex(", pitch ", b[0].pitch, 4);
	out(1, ", two scanout buffers in the GPU's VM\n");

	frames = (u32)seconds * 60;
	t0 = now_ns();
	for (i = 0; i <= frames; i++) {
		x_u32 back = i & 1;

		memset((void *)stream, 0, 0x4000);
		memset((void *)usc, 0, 0x4000);
		gfx_cube_mvp(i % 360, t.width, t.height, mvp);
		gfx_cube_draw((u8 *)stream, stream_va, (u8 *)usc, (u32)(usc_va - GFX_USC_BASE), &t, mvp);
		ts = now_ns();
		err = render(vm.handle, stream_va, target_va[back], &t);
		t_render += now_ns() - ts;
		must("SUBMIT_JOBS", err);
		if (i == 0) {
			must("SETCRTC", kms_set(&k, &b[back]));
			t0 = now_ns();
			t_render = 0;
			continue;
		}
		must("PAGE_FLIP", kms_flip(&k, &b[back], i));
		must("flip event", kms_wait_flip(&k, &ev));
	}
	{
		u64 ns = (u64)(now_ns() - t0), fps100 = (u64)frames * 100000000000ULL / (ns ? ns : 1);

		put_hex("pvr-cube: kms: frames ", frames, 5);
		put_hex(", frames/s x100 ", fps100, 5);
		put_hex(", average render us ", (u64)t_render / 1000 / (frames ? frames : 1), 5);
		out(1, " (hex)\n");
	}
	{
		struct x_gem_close cl = { 0 };

		cl.handle = h_stream;
		xioctl(X_IOCTL_GEM_CLOSE, &cl);
		cl.handle = h_usc;
		xioctl(X_IOCTL_GEM_CLOSE, &cl);
		for (i = 0; i < 2; i++) {
			cl.handle = h_target[i];
			xioctl(X_IOCTL_GEM_CLOSE, &cl);
		}
		xioctl(X_IOCTL_PVR_DESTROY_VM_CONTEXT, &vm);
	}
	return 0;
}

static void run(int argc, char **argv)
{
	struct gfx_target t = { 0, 256, 256, 256, 256 };
	struct x_pvr_vm_context_args vm = { 0 };
	const x_u64 stream_va = 0x2000000000ULL, target_va = 0x2000100000ULL;
	const x_u64 usc_va = 0x1180000000ULL;		/* USC offset 0x8000_0000 */
	volatile u32 *stream, *usc, *target;
	x_u32 h_stream, h_usc, h_target, mvp[16];
	x_u64 target_size;
	const char *dump_path = 0;
	int do_show = 0, do_queue = 0, a = 1, pass, bad = 0;
	u64 deg2 = 75;			/* the second render's angle */
	u64 w, h;

	if (argc > a && (seq(argv[a], "kms") || seq(argv[a], "kms10"))) {
		u64 seconds = 10;
		int ten = seq(argv[a], "kms10");

		if (argc > a + 1 && (!parse(argv[a + 1], &seconds) || !seconds || seconds > 3600))
			fail("usage: pvr-cube kms|kms10 [SECONDS]");
		fd = sys6(SYS_openat, AT_FDCWD, (long)"/dev/dri/renderD128", O_RDWR, 0, 0, 0);
		if (fd < 0)
			fail("cannot open /dev/dri/renderD128");
		quit(kms_cube(seconds, ten));
	}
	if (argc > a && seq(argv[a], "queue")) {
		do_queue = 1;
		a++;
	} else if (argc > a && seq(argv[a], "show")) {
		do_show = 1;
		a++;
	} else if (argc > a + 1 && seq(argv[a], "dump")) {
		dump_path = argv[a + 1];
		a += 2;
	}
	if (argc > a + 1 && seq(argv[a], "at")) {
		if (!parse(argv[a + 1], &deg2) || deg2 >= 360)
			fail("at DEG: 0..359");
		a += 2;
	}
	if (argc > a + 1) {
		if (!parse(argv[a], &w) || !parse(argv[a + 1], &h) || !w || !h ||
		    w > 1152 || h > 2464)
			fail("usage: pvr-cube [show | dump FILE] [at DEG] [W H], W <= 1152, H <= 2464");
		t.width = w;
		t.height = h;
		t.stride_px = (w + 3) & ~3UL;
		t.rows = h;
	}
	target_size = ((x_u64)t.stride_px * 4 * t.height + 0x3fff) & ~0x3fffULL;

	fd = sys6(SYS_openat, AT_FDCWD, (long)"/dev/dri/renderD128", O_RDWR, 0, 0, 0);
	if (fd < 0)
		fail("cannot open /dev/dri/renderD128");
	if (do_queue) {
		put_hex("pvr-cube: ", t.width, 4);
		put_hex(" x ", t.height, 4);
		out(1, " targets, queued through a render context\n");
		bad = queue_test(&t, target_size);
		out(1, bad ? "pvr-cube: FAILED\n" : "pvr-cube: queued renders done, in order, signalled\n");
		quit(bad ? 1 : 0);
	}
	must("CREATE_VM_CONTEXT", xioctl(X_IOCTL_PVR_CREATE_VM_CONTEXT, &vm));
	stream = new_bo(vm.handle, 0x4000, stream_va, &h_stream);
	usc = new_bo(vm.handle, 0x4000, usc_va, &h_usc);
	target = new_bo(vm.handle, target_size, target_va, &h_target);
	put_hex("pvr-cube: ", t.width, 4);
	put_hex(" x ", t.height, 4);
	out(1, " target, buffers mapped in a new VM\n");

	for (pass = 0; pass < 2; pass++) {
		u64 i, x, y, clear = 0, poison = 0, other = 0;
		u32 c, centre;
		long err;

		memset((void *)stream, 0, 0x4000);
		memset((void *)usc, 0, 0x4000);
		gfx_cube_mvp(pass ? deg2 : 30, t.width, t.height, mvp);
		gfx_cube_draw((u8 *)stream, stream_va, (u8 *)usc, (u32)(usc_va - GFX_USC_BASE), &t, mvp);
		for (i = 0; i < target_size / 4; i++)
			target[i] = POISON;

		err = render(vm.handle, stream_va, target_va, &t);
		put_hex("  render at ", pass ? deg2 : 30, 3);
		out(1, " degrees: ");
		if (err) {
			put_hex("SUBMIT_JOBS error -", (u64)-err, 2);
			out(1, "\n");
			bad++;
			break;
		}
		for (y = 0; y < t.height; y++)
			for (x = 0; x < t.width; x++) {
				c = target[y * t.stride_px + x];
				if (c == CLEAR)
					clear++;
				else if (c == POISON)
					poison++;
				else
					other++;
			}
		centre = target[(t.height / 2) * t.stride_px + t.width / 2];
		put_hex("corner ", target[0], 8);
		put_hex(", centre ", centre, 8);
		put_hex(", clear ", clear, 6);
		put_hex(" cube ", other, 6);
		put_hex(" untouched ", poison, 6);
		if (target[0] != CLEAR || target[(t.height - 1) * t.stride_px + t.width - 1] != CLEAR ||
		    centre == CLEAR || centre == POISON || poison || !other) {
			out(1, "  WRONG\n");
			bad++;
		} else {
			out(1, "  ok\n");
		}
		if (do_show && pass == 1)
			show(target, &t);
		if (dump_path && pass == 1)
			dump(target, &t, dump_path);
	}

	{
		struct x_gem_close cl = { 0 };

		cl.handle = h_stream;
		xioctl(X_IOCTL_GEM_CLOSE, &cl);
		cl.handle = h_usc;
		xioctl(X_IOCTL_GEM_CLOSE, &cl);
		cl.handle = h_target;
		xioctl(X_IOCTL_GEM_CLOSE, &cl);
		xioctl(X_IOCTL_PVR_DESTROY_VM_CONTEXT, &vm);
	}
	out(1, bad ? "pvr-cube: FAILED\n" : "pvr-cube: the GPU rendered the cube for userspace\n");
	quit(bad ? 1 : 0);
}

ENTRY(run);
