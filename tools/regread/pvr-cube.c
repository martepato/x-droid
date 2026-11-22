// SPDX-License-Identifier: MIT
/*
 * pvr-cube: render the cube from userspace through powervr's UAPI on the A11
 * (x-droid GPU driver milestone K2c-3, docs/GPU-DRIVER.md).
 *
 *   pvr-cube [show] [W H]        default 256 x 256
 *
 * Creates a VM and three buffers in it: the VDM stream with its PPP state
 * and vertices (general heap), the shaders (USC code heap) and the render
 * target (general heap). Builds the cube's draw into them with the kernel's
 * own render library (kernel/gfx/xdroid-gfx-render.c, compiled in, the code
 * proven on the phone; here relocated to the client's addresses), submits
 * two renders at different angles (SUBMIT_JOBS with an Apple render job)
 * and checks the pixels: the corners must hold the clear colour, the centre
 * a cube face, and no pixel may keep the poison the target was filled with.
 * "show" also copies the image to the middle of /dev/fb0 (stop the console
 * drawing over it first: echo 0 > /sys/class/vtconsole/vtcon1/bind).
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

#define SYS_read	63
#define SYS_ioctl	29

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

static long render(x_u32 vm, x_u64 stream_va, x_u64 target_va, const struct gfx_target *t)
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
	r.clear_rgba[0] = gfx_f32_ratio(6, 10);
	r.clear_rgba[1] = gfx_f32_ratio(2, 10);
	r.clear_rgba[2] = gfx_f32_ratio(1, 1);
	r.clear_rgba[3] = gfx_f32_ratio(1, 1);
	job.type = 0;		/* geometry: the whole render */
	job.cmd_stream_len = sizeof(r);
	job.cmd_stream = (x_u64)(long)&r;
	args.jobs.stride = sizeof(job);
	args.jobs.count = 1;
	args.jobs.array = (x_u64)(long)&job;
	return xioctl(X_IOCTL_PVR_SUBMIT_JOBS, &args);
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

static void show(volatile u32 *img, const struct gfx_target *t)
{
	u64 fw = read_num("/sys/class/graphics/fb0/virtual_size", 0);
	u64 fh = read_num("/sys/class/graphics/fb0/virtual_size", 1);
	u64 stride = read_num("/sys/class/graphics/fb0/stride", 0), x0, y0, y, x;
	long fb, map;

	if (!fw || !fh || !stride || fw < t->width || fh < t->height) {
		out(1, "  show: no usable /dev/fb0\n");
		return;
	}
	fb = sys6(SYS_openat, AT_FDCWD, (long)"/dev/fb0", O_RDWR, 0, 0, 0);
	if (fb < 0)
		return;
	map = sys6(SYS_mmap, 0, (long)(stride * fh), PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
	sys6(SYS_close, fb, 0, 0, 0, 0, 0);
	if (map < 0 && map > -4096)
		return;
	x0 = (fw - t->width) / 2;
	y0 = (fh - t->height) / 2;
	for (y = 0; y < t->height; y++)
		for (x = 0; x < t->width; x++)
			((volatile u32 *)(map + (y0 + y) * stride))[x0 + x] = img[y * t->stride_px + x];
	sys6(SYS_munmap, map, (long)(stride * fh), 0, 0, 0, 0);
	out(1, "  shown in the middle of /dev/fb0\n");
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
	int do_show = 0, a = 1, pass, bad = 0;
	u64 w, h;

	if (argc > a && seq(argv[a], "show")) {
		do_show = 1;
		a++;
	}
	if (argc > a + 1) {
		if (!parse(argv[a], &w) || !parse(argv[a + 1], &h) || !w || !h ||
		    w > 1152 || h > 2464)
			fail("usage: pvr-cube [show] [W H], W <= 1152, H <= 2464");
		t.width = w;
		t.height = h;
		t.stride_px = (w + 3) & ~3UL;
		t.rows = h;
	}
	target_size = ((x_u64)t.stride_px * 4 * t.height + 0x3fff) & ~0x3fffULL;

	fd = sys6(SYS_openat, AT_FDCWD, (long)"/dev/dri/renderD128", O_RDWR, 0, 0, 0);
	if (fd < 0)
		fail("cannot open /dev/dri/renderD128");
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
		gfx_cube_mvp(pass ? 75 : 30, t.width, t.height, mvp);
		gfx_cube_draw((u8 *)stream, stream_va, (u8 *)usc, (u32)(usc_va - GFX_USC_BASE), &t, mvp);
		for (i = 0; i < target_size / 4; i++)
			target[i] = POISON;

		err = render(vm.handle, stream_va, target_va, &t);
		put_hex("  render at ", pass ? 75 : 30, 2);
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
