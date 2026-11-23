// SPDX-License-Identifier: MIT
/*
 * pvr-test: exercise powervr's UAPI on the A11 from userspace (x-droid GPU
 * driver milestone K2c-2, docs/GPU-DRIVER.md).
 *
 *   pvr-test [/dev/dri/renderD128]
 *
 * Queries the GPU and its heaps, creates a VM context and a buffer object,
 * writes the buffer through its CPU mapping, maps it into the VM in three
 * heaps (general, USC code, state data), checks that mappings outside the
 * heaps and over the kernel's GPU addresses are refused, unmaps, creates
 * and destroys a render and a compute context (K2c-4, K4a), checks that a
 * transfer context is refused, and destroys everything. Prints each step;
 * exits 1 at the first unexpected result.
 *
 * Freestanding: raw aarch64 Linux syscalls, no libc, static.
 */

#define PROG "pvr-test"
#include "sys.h"
#include "pvr-uapi.h"

#define SYS_ioctl	29

#define EINVAL		22
#define EOPNOTSUPP	95

#define BO_SIZE		0x10000UL	/* 64 KiB: four 16 KiB GPU pages */

static int fd;
static int bad;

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

/* one step: what was done, the result, and whether it was the expected one */
static void step(const char *what, long ret, long want)
{
	out(1, ret == want ? "  ok    " : "  FAIL  ");
	out(1, what);
	if (ret < 0)
		put_hex(": error -", (u64)-ret, 2);
	if (ret != want) {
		put_hex(" (expected ", want < 0 ? (u64)-want : (u64)want, 2);
		out(1, want < 0 ? " as an error)" : ")");
		bad++;
	}
	out(1, "\n");
}

static void query_gpu(void)
{
	struct x_pvr_dev_query_gpu_info gpu = { 0 };
	struct x_pvr_dev_query_args q = { X_PVR_DEV_QUERY_GPU_INFO_GET, sizeof(gpu), (x_u64)(long)&gpu };

	step("DEV_QUERY gpu info", xioctl(X_IOCTL_PVR_DEV_QUERY, &q), 0);
	put_hex("        gpu_id ", gpu.gpu_id, 16);
	put_hex(", phantoms ", gpu.num_phantoms, 2);
	out(1, "\n");
}

static void query_heaps(struct x_pvr_heap *heaps, int max, int *count)
{
	struct x_pvr_dev_query_heap_info info = { { 0 } };
	struct x_pvr_dev_query_args q = { X_PVR_DEV_QUERY_HEAP_INFO_GET, sizeof(info), (x_u64)(long)&info };
	static const char *const names[] = { "general", "pds code/data", "usc code", "region headers",
					     "vis test", "transfer frag" };
	int i;

	step("DEV_QUERY heap count", xioctl(X_IOCTL_PVR_DEV_QUERY, &q), 0);
	*count = info.heaps.count < (x_u32)max ? (int)info.heaps.count : max;
	info.heaps.count = *count;
	info.heaps.stride = sizeof(struct x_pvr_heap);
	info.heaps.array = (x_u64)(long)heaps;
	step("DEV_QUERY heaps", xioctl(X_IOCTL_PVR_DEV_QUERY, &q), 0);
	for (i = 0; i < *count; i++) {
		put_hex("        heap ", i, 1);
		out(1, " ");
		out(1, i < 6 ? names[i] : "?");
		put_hex(": base ", heaps[i].base, 10);
		put_hex(" size ", heaps[i].size, 10);
		out(1, "\n");
	}
}

static void query_static_areas(void)
{
	struct x_pvr_dev_query_static_data_areas areas = { { 0 } };
	struct x_pvr_dev_query_args q = { X_PVR_DEV_QUERY_STATIC_DATA_AREAS_GET, sizeof(areas),
					  (x_u64)(long)&areas };

	step("DEV_QUERY static data areas", xioctl(X_IOCTL_PVR_DEV_QUERY, &q), 0);
	step("        none on Apple's firmware", areas.static_data_areas.count, 0);
}

static long vm_map(x_u32 vm, x_u32 bo, x_u64 addr)
{
	struct x_pvr_vm_map_args m = { vm, 0, addr, bo, 0, 0, BO_SIZE };

	return xioctl(X_IOCTL_PVR_VM_MAP, &m);
}

static long vm_unmap(x_u32 vm, x_u64 addr)
{
	struct x_pvr_vm_unmap_args u = { vm, 0, addr, BO_SIZE };

	return xioctl(X_IOCTL_PVR_VM_UNMAP, &u);
}

static void run(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "/dev/dri/renderD128";
	struct x_pvr_heap heaps[8];
	struct x_pvr_vm_context_args vm = { 0 };
	struct x_pvr_create_bo_args bo = { BO_SIZE, 0, 0, X_PVR_BO_ALLOW_CPU_USERSPACE_ACCESS };
	struct x_pvr_get_bo_mmap_offset_args mo = { 0 };
	struct x_pvr_create_context_args ctx = { 0 };
	struct x_gem_close cl = { 0 };
	int nheaps, i;
	long map;

	fd = sys6(SYS_openat, AT_FDCWD, (long)path, O_RDWR, 0, 0, 0);
	if (fd < 0)
		fail("cannot open the render node");

	query_gpu();
	query_heaps(heaps, 8, &nheaps);
	if (nheaps < 3)
		fail("fewer than 3 heaps");
	query_static_areas();

	step("CREATE_VM_CONTEXT", xioctl(X_IOCTL_PVR_CREATE_VM_CONTEXT, &vm), 0);
	step("CREATE_BO 64 KiB", xioctl(X_IOCTL_PVR_CREATE_BO, &bo), 0);
	mo.handle = bo.handle;
	step("GET_BO_MMAP_OFFSET", xioctl(X_IOCTL_PVR_GET_BO_MMAP_OFFSET, &mo), 0);
	map = sys6(SYS_mmap, 0, BO_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (long)mo.offset);
	step("mmap of the buffer", map < 0 && map > -4096 ? map : 0, 0);
	if (map < 0 && map > -4096)
		quit(1);
	for (i = 0; i < (int)(BO_SIZE / 4); i++)
		((volatile x_u32 *)map)[i] = 0x5a000000 | i;
	for (i = 0; i < (int)(BO_SIZE / 4); i++)
		if (((volatile x_u32 *)map)[i] != (0x5a000000 | (x_u32)i))
			break;
	step("buffer written and read back through the CPU", i == (int)(BO_SIZE / 4) ? 0 : -1, 0);

	step("VM_MAP at the general heap's base", vm_map(vm.handle, bo.handle, heaps[0].base), 0);
	step("VM_MAP at the USC code heap's base", vm_map(vm.handle, bo.handle, heaps[2].base), 0);
	step("VM_MAP at the state data heap's base (PDS heap, 0x17_0000_0000)",
	     heaps[1].base == 0x1700000000ULL ? vm_map(vm.handle, bo.handle, heaps[1].base) : -1, 0);
	step("VM_MAP at GPU VA 0x15_0000_0000 (kernel data pages, outside the heaps)",
	     vm_map(vm.handle, bo.handle, 0x1500000000ULL), -EINVAL);
	step("VM_MAP at GPU VA 0x11_0000_0000 (kernel shader page, outside the heaps)",
	     vm_map(vm.handle, bo.handle, 0x1100000000ULL), -EINVAL);
	step("VM_UNMAP general heap", vm_unmap(vm.handle, heaps[0].base), 0);
	step("VM_UNMAP USC code heap", vm_unmap(vm.handle, heaps[2].base), 0);
	step("VM_UNMAP state data heap", vm_unmap(vm.handle, heaps[1].base), 0);

	/* Apple contexts (K2c-4, K4a): render and compute, no transfer */
	for (i = 0; i < 3; i++) {
		static const char *const what[3] = { "CREATE_CONTEXT render", "CREATE_CONTEXT compute",
						     "CREATE_CONTEXT transfer (none on the A11)" };
		struct x_pvr_destroy_context_args dc = { 0, 0 };
		long err;

		ctx.type = i;
		ctx.vm_context_handle = vm.handle;
		err = xioctl(X_IOCTL_PVR_CREATE_CONTEXT, &ctx);
		step(what[i], err, i < 2 ? 0 : -EINVAL);
		if (!err) {
			dc.handle = ctx.handle;
			step("DESTROY_CONTEXT", xioctl(X_IOCTL_PVR_DESTROY_CONTEXT, &dc), 0);
		}
	}

	sys6(SYS_munmap, map, BO_SIZE, 0, 0, 0, 0);
	cl.handle = bo.handle;
	step("GEM_CLOSE", xioctl(X_IOCTL_GEM_CLOSE, &cl), 0);
	step("DESTROY_VM_CONTEXT", xioctl(X_IOCTL_PVR_DESTROY_VM_CONTEXT, &vm), 0);
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);

	out(1, bad ? "pvr-test: FAILED\n" : "pvr-test: all checks passed\n");
	quit(bad ? 1 : 0);
}

ENTRY(run);
