// SPDX-License-Identifier: MIT
/*
 * pvr-compute: run compute kernels on the A11's GPU through the powervr UAPI
 * (x-droid GPU driver, compute jobs from userspace: docs/GPU-DRIVER.md K4a).
 *
 *   pvr-compute run CASES RESULTS      every kernel in CASES, one synchronous job each
 *   pvr-compute queue CASES RESULTS    the same queued on a compute context at once,
 *                                      in order, the last one signalling a syncobj
 *
 * CASES is a bundle that scripts/host/pvr-xdtests.py writes from
 * tools/re/g10test.py's kernels, compiled by x-droid's compiler (xd_compile):
 *
 *   "XDCB" u32 version (1) u32 count, then per kernel:
 *   name[32] u32 threads, group, chunks, nbufs, code_len, code (padded to 4),
 *   per buffer: u32 len, bytes (padded to 4); buffer 0 is the output (zeroed)
 *
 * Each kernel gets buffers of its own in one VM, as the lab's xdtest job
 * laid it out (scripts/host/gpu-lab.py job_xdtest, which ran every kernel
 * on the phone), only at client addresses:
 *
 *   USC code heap   the state program, the kernel at +0x200
 *   state data heap the uniform block: buffer i's address in uniforms
 *                   2i, 2i+1 (0x17_0000_0000 is the base of the state
 *                   program's indirect uniform load: r0 = the word offset)
 *   general heap    the CDM stream (64 KiB buffer: mapped memory after it),
 *                   one buffer per kernel buffer
 *
 * State program: mov r0, word offset; mov r1, 0; uniform load u0.. (2 per
 * buffer) from STATE_BASE + r0 * 4; the start word (main shader, register
 * chunks); stop. Stream: the launch (header 3, the state program's offset
 * with 2 register chunks, threads, threadgroup size), 0xc0000160,
 * 0x80000000.
 *
 * RESULTS: per kernel u32 status (0, or the job's error as a positive
 * number), u32 microseconds, u32 len, buffer 0's bytes (padded to 4).
 *
 * Freestanding: raw aarch64 Linux syscalls, no libc, static.
 */

#define PROG "pvr-compute"
#include "sys.h"
#include "pvr-uapi.h"
#include <string.h>

#define SYS_lseek	62
#define SYS_ioctl	29
#define SYS_clock_gettime	113
#define CLOCK_MONOTONIC	1
#define O_WRONLY	1
#define O_CREAT		0100
#define O_TRUNC		01000
#define SEEK_END	2
#define MAP_PRIVATE	2
#define MAP_ANONYMOUS	0x20

#define USC_BASE	0x1100000000UL	/* P+0x10: shader addresses are offsets from it */
#define USC_HEAP	0x1180000000UL
#define STATE_HEAP	0x1700000000UL	/* = the indirect uniform load's base */
#define GENERAL_HEAP	0x2000000000UL
#define PAGE		0x4000UL
#define STREAM_SIZE	0x10000UL
#define MAIN_OFF	0x200
#define MAX_CASES	128
#define MAX_BUFS	16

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

static void put_hex(int f, const char *label, u64 v, int width)
{
	char buf[24];

	hex(buf, v, width);
	out(f, label);
	out(f, buf);
}

static void must(const char *what, long ret)
{
	if (ret < 0 && ret > -4096) {
		out(2, PROG ": ");
		out(2, what);
		put_hex(2, " failed: error -", (u64)-ret, 2);
		out(2, "\n");
		quit(1);
	}
}

static long long now_ns(void)
{
	long ts[2] = { 0, 0 };

	sys6(SYS_clock_gettime, CLOCK_MONOTONIC, (long)ts, 0, 0, 0, 0);
	return ts[0] * 1000000000LL + ts[1];
}

static u64 round_up(u64 v, u64 a)
{
	return (v + a - 1) / a * a;
}

static u32 get32(const unsigned char *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

static void put32(volatile unsigned char *p, u32 v)
{
	p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

static void put64(volatile unsigned char *p, u64 v)
{
	put32(p, (u32)v);
	put32(p + 4, (u32)(v >> 32));
}

/* a buffer object, CPU-mapped and mapped into the VM at va */
static volatile unsigned char *new_bo(x_u32 vm, x_u64 size, x_u64 va, x_u32 *handle)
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
	return (volatile unsigned char *)map;
}

struct kcase {
	char name[33];
	u32 threads, group, chunks, nbufs, code_len;
	const unsigned char *code;
	u32 len[MAX_BUFS];
	const unsigned char *data[MAX_BUFS];
	/* set up in the VM */
	x_u64 stream_va;
	volatile unsigned char *out;
	x_u32 handles[MAX_BUFS + 3];
	u32 nhandles;
	long status;
	u64 us;
};

static struct kcase cases[MAX_CASES];
static u32 ncases;
static x_u64 usc_next = USC_HEAP, state_next = STATE_HEAP, gen_next = GENERAL_HEAP;

static const unsigned char *map_file(const char *path, u64 *size)
{
	long f = sys6(SYS_openat, AT_FDCWD, (long)path, O_RDONLY, 0, 0, 0), m;

	must(path, f);
	*size = (u64)sys6(SYS_lseek, f, 0, SEEK_END, 0, 0, 0);
	m = sys6(SYS_mmap, 0, (long)*size, PROT_READ, MAP_PRIVATE, f, 0);
	must("mmap of the cases", m);
	sys6(SYS_close, f, 0, 0, 0, 0, 0);
	return (const unsigned char *)m;
}

static void parse_cases(const unsigned char *p, u64 size)
{
	const unsigned char *end = p + size;
	u32 i, b, n;

	if (size < 12 || get32(p) != 0x42434458 || get32(p + 4) != 1)
		fail("not a version-1 case bundle (\"XDCB\")\n");
	n = get32(p + 8);
	if (n > MAX_CASES)
		fail("too many kernels in the bundle\n");
	p += 12;
	for (i = 0; i < n; i++) {
		struct kcase *c = &cases[i];

		if (p + 52 > end)
			fail("bundle truncated\n");
		memcpy(c->name, p, 32);
		c->name[32] = 0;
		c->threads = get32(p + 32);
		c->group = get32(p + 36);
		c->chunks = get32(p + 40);
		c->nbufs = get32(p + 44);
		c->code_len = get32(p + 48);
		p += 52;
		if (c->nbufs < 1 || c->nbufs > MAX_BUFS || !c->threads || !c->group)
			fail("bad kernel header in the bundle\n");
		c->code = p;
		p += round_up(c->code_len, 4);
		for (b = 0; b < c->nbufs; b++) {
			if (p + 4 > end)
				fail("bundle truncated\n");
			c->len[b] = get32(p);
			c->data[b] = p + 4;
			p += 4 + round_up(c->len[b], 4);
		}
		if (p > end)
			fail("bundle truncated\n");
	}
	ncases = n;
}

/* the kernel's buffers, state program, uniform block and stream in the VM */
static void setup(x_u32 vm, struct kcase *c)
{
	x_u64 usc_va = usc_next, state_va = state_next, buf_va[MAX_BUFS];
	x_u64 usc_size = round_up(MAIN_OFF + c->code_len, PAGE);
	volatile unsigned char *usc, *state, *stream, *buf;
	u32 off = 0, b, prog_off = (u32)(usc_va - USC_BASE), main_off = prog_off + MAIN_OFF;
	u32 count = 2 * c->nbufs;
	u64 w;

	usc_next += usc_size;
	state_next += PAGE;
	c->stream_va = gen_next;
	gen_next += STREAM_SIZE;
	for (b = 0; b < c->nbufs; b++) {
		buf_va[b] = gen_next;
		gen_next += round_up(c->len[b] ? c->len[b] : 1, PAGE);
	}

	/* state program at the USC buffer's start, the kernel at +MAIN_OFF */
	usc = new_bo(vm, usc_size, usc_va, &c->handles[c->nhandles++]);
	usc[off++] = 0x52; usc[off++] = 0x00;					/* mov r0, imm32 */
	put32(usc + off, (u32)((state_va - STATE_HEAP) / 4)); off += 4;
	usc[off++] = 0x52; usc[off++] = 0x02;					/* mov r1, 0 */
	put32(usc + off, 0); off += 4;
	w = 0x1b | (u64)(count & 0x1f) << 21;					/* uniform load u0.. from STATE_BASE + r0 * 4 */
	put64(usc + off, w); off += 8;
	w = 0x1000f | (u64)(c->chunks & 0xf) << 4 | (u64)(main_off >> 6) << 38;	/* start the main shader */
	put64(usc + off, w); off += 8;
	usc[off++] = 0x08; usc[off++] = 0x01;					/* stop */
	for (b = 0; b < c->code_len; b++)
		usc[MAIN_OFF + b] = c->code[b];

	/* the uniform block: buffer addresses */
	state = new_bo(vm, PAGE, state_va, &c->handles[c->nhandles++]);
	for (b = 0; b < c->nbufs; b++)
		put64(state + 8 * b, buf_va[b]);

	/* the CDM stream */
	stream = new_bo(vm, STREAM_SIZE, c->stream_va, &c->handles[c->nhandles++]);
	put32(stream + 0x00, 3);			/* launch: header (no shared memory, uniforms, textures) */
	put32(stream + 0x04, prog_off | 2 << 2);	/* state program, 2 register chunks */
	put32(stream + 0x08, c->threads);
	put32(stream + 0x0c, 1);
	put32(stream + 0x10, 1);
	put32(stream + 0x14, c->group);
	put32(stream + 0x18, 1);
	put32(stream + 0x1c, 1);
	put32(stream + 0x20, 0xc0000160);		/* after the launch */
	put32(stream + 0x24, 0x80000000);		/* end of the stream */

	/* the kernel's buffers: 0 zeroed, the others with their contents */
	for (b = 0; b < c->nbufs; b++) {
		x_u64 size = round_up(c->len[b] ? c->len[b] : 1, PAGE);
		u32 i;

		buf = new_bo(vm, size, buf_va[b], &c->handles[c->nhandles++]);
		for (i = 0; i < c->len[b]; i++)
			buf[i] = b ? c->data[b][i] : 0;
		if (!b)
			c->out = buf;
	}
}

static long submit(x_u32 vm, x_u32 ctx, x_u64 stream_va, struct x_pvr_sync_op *ops, x_u32 nops)
{
	struct x_pvr_apple_compute cmd = { 0 };
	struct x_pvr_job job = { 0 };
	struct x_pvr_submit_jobs_args args = { { 0 } };

	cmd.magic = X_PVR_APPLE_COMPUTE_MAGIC;
	cmd.vm_context_handle = vm;
	cmd.stream_va = stream_va;
	job.type = X_PVR_JOB_TYPE_COMPUTE;
	job.context_handle = ctx;
	job.sync_ops.stride = sizeof(struct x_pvr_sync_op);
	job.sync_ops.count = nops;
	job.sync_ops.array = (x_u64)(long)ops;
	job.cmd_stream_len = sizeof(cmd);
	job.cmd_stream = (x_u64)(long)&cmd;
	args.jobs.stride = sizeof(job);
	args.jobs.count = 1;
	args.jobs.array = (x_u64)(long)&job;
	return xioctl(X_IOCTL_PVR_SUBMIT_JOBS, &args);
}

static void write_results(const char *path)
{
	long f = sys6(SYS_openat, AT_FDCWD, (long)path, O_WRONLY | O_CREAT | O_TRUNC, 0644, 0, 0);
	u64 size = 0, i;
	unsigned char *buf;
	long m;
	u32 k, b;

	must(path, f);
	for (k = 0; k < ncases; k++)
		size += 12 + round_up(cases[k].len[0], 4);
	m = sys6(SYS_mmap, 0, (long)round_up(size + 1, PAGE), PROT_READ | PROT_WRITE,
		 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	must("mmap", m);
	buf = (unsigned char *)m;
	for (i = 0, k = 0; k < ncases; k++) {
		struct kcase *c = &cases[k];

		put32(buf + i, (u32)(c->status < 0 ? -c->status : c->status));
		put32(buf + i + 4, (u32)c->us);
		put32(buf + i + 8, c->len[0]);
		i += 12;
		for (b = 0; b < c->len[0]; b++)
			buf[i + b] = c->out[b];
		for (; b < round_up(c->len[0], 4); b++)
			buf[i + b] = 0;
		i += round_up(c->len[0], 4);
	}
	must("write", sys6(SYS_write, f, (long)buf, (long)size, 0, 0, 0));
	sys6(SYS_close, f, 0, 0, 0, 0, 0);
}

static void report(const struct kcase *c)
{
	out(1, "  ");
	out(1, c->name);
	if (c->status) {
		put_hex(1, ": job error -", (u64)-c->status, 2);
		out(1, "\n");
	} else {
		put_hex(1, ": done, ", c->us, 4);
		out(1, " us (hex)\n");
	}
}

static void run(int argc, char **argv)
{
	struct x_pvr_vm_context_args vm = { 0 };
	const unsigned char *bundle;
	int queue, failed = 0;
	u64 size;
	u32 k;

	if (argc != 4 || (!seq(argv[1], "run") && !seq(argv[1], "queue")))
		fail("usage: pvr-compute run|queue CASES RESULTS\n");
	queue = seq(argv[1], "queue");
	bundle = map_file(argv[2], &size);
	parse_cases(bundle, size);

	fd = (int)sys6(SYS_openat, AT_FDCWD, (long)"/dev/dri/renderD128", O_RDWR, 0, 0, 0);
	must("open /dev/dri/renderD128", fd);
	must("CREATE_VM_CONTEXT", xioctl(X_IOCTL_PVR_CREATE_VM_CONTEXT, &vm));
	for (k = 0; k < ncases; k++)
		setup(vm.handle, &cases[k]);
	put_hex(1, PROG ": ", ncases, 2);
	out(1, queue ? " kernels (hex), queued on a compute context\n" : " kernels (hex), one job each\n");

	if (!queue) {
		for (k = 0; k < ncases; k++) {
			long long t0 = now_ns();

			cases[k].status = submit(vm.handle, 0, cases[k].stream_va, 0, 0);
			cases[k].us = (u64)(now_ns() - t0) / 1000;
			report(&cases[k]);
			failed += cases[k].status != 0;
		}
	} else {
		struct x_pvr_create_context_args cc = { 0 };
		struct x_pvr_destroy_context_args dc = { 0, 0 };
		struct x_syncobj_create s = { 0 };
		struct x_syncobj_wait w = { 0 };
		struct x_pvr_sync_op op;
		long long t0, t1;
		long err;

		cc.type = X_PVR_CTX_TYPE_COMPUTE;
		cc.vm_context_handle = vm.handle;
		must("CREATE_CONTEXT (compute)", xioctl(X_IOCTL_PVR_CREATE_CONTEXT, &cc));
		must("SYNCOBJ_CREATE", xioctl(X_IOCTL_SYNCOBJ_CREATE, &s));
		op = (struct x_pvr_sync_op){ s.handle, X_PVR_SYNC_OP_FLAG_SIGNAL, 0 };
		t0 = now_ns();
		for (k = 0; k < ncases; k++) {
			cases[k].status = submit(0, cc.handle, cases[k].stream_va, &op,
						 k == ncases - 1 ? 1 : 0);
			failed += cases[k].status != 0;
		}
		w.handles = (x_u64)(long)&s.handle;
		w.count_handles = 1;
		w.timeout_nsec = now_ns() + 30000000000LL;
		err = xioctl(X_IOCTL_SYNCOBJ_WAIT, &w);
		t1 = now_ns();
		put_hex(1, "  all queued and signalled after ", (u64)(t1 - t0) / 1000, 6);
		out(1, " us (hex)\n");
		if (err) {
			put_hex(1, "  SYNCOBJ_WAIT error -", (u64)-err, 2);
			out(1, "\n");
			failed++;
		}
		for (k = 0; k < ncases; k++) {
			cases[k].us = 0;
			if (cases[k].status)
				report(&cases[k]);
		}
		dc.handle = cc.handle;
		must("DESTROY_CONTEXT", xioctl(X_IOCTL_PVR_DESTROY_CONTEXT, &dc));
	}
	write_results(argv[3]);
	put_hex(1, PROG ": results written, jobs failed: ", (u64)failed, 2);
	out(1, "\n");
	quit(failed ? 1 : 0);
}

ENTRY(run);
