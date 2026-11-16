// SPDX-License-Identifier: MIT
/*
 * regread: print 32-bit hardware registers through /dev/mem, read-only.
 *
 *   regread <phys addr> [count]     e.g.  regread 0x204d01000 4
 *
 * Built into the phase 1 test ramdisk (scripts/build/build-bootchain.sh) for
 * the GPU bring-up (docs/GPU.md); busybox there has no devmem, and reading
 * device memory with read() on /dev/mem is not safe on arm64. There is
 * deliberately no write mode.
 *
 * Reading a block whose power or clock is off can stop the bus and take the
 * kernel down (SError): read only addresses docs/GPU.md lists as safe.
 *
 * Freestanding: raw aarch64 Linux syscalls, no libc, static.
 */

#define PROG "regread"
#include "sys.h"

#define MAX_COUNT	256

static void run(int argc, char **argv)
{
	u64 addr, count = 1, map_len, i;
	volatile u32 *regs;
	long map_base;
	char a[20], v[12];

	if (argc < 2 || argc > 3)
		fail("usage: regread <phys addr> [count]");
	if (!parse(argv[1], &addr) || (addr & 3))
		fail("address must be a 4-byte aligned number");
	if (argc == 3 && (!parse(argv[2], &count) || count == 0 || count > MAX_COUNT))
		fail("count must be 1..256");

	regs = map_phys(addr, count * 4, 0, &map_base, &map_len);
	for (i = 0; i < count; i++) {
		hex(a, addr + i * 4, 9);
		hex(v, regs[i], 8);
		out(1, a);
		out(1, ": ");
		out(1, v);
		out(1, "\n");
	}
	sys6(SYS_munmap, map_base, (long)map_len, 0, 0, 0, 0);
}

ENTRY(run);
