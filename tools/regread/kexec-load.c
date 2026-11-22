// SPDX-License-Identifier: MIT
/*
 * kexec-load: boot another kernel from the running one, without iBoot,
 * pongoOS or m1n1 (x-droid's development loop, scripts/host/kexec.sh).
 *
 *   kexec-load IMAGE INITRD "COMMAND LINE"
 *
 * IMAGE is an uncompressed arm64 Image (arm64's kexec_file loader takes no
 * Image.gz), INITRD the ramdisk (gzip'd cpio is fine). The new kernel gets
 * the running kernel's device tree (m1n1's), with the new command line and
 * ramdisk. Needs CONFIG_KEXEC_FILE and a kernel booted with nr_cpus=1: the
 * A11's secondary CPUs start through spin tables and can never be stopped
 * again, so arm64 refuses to kexec while more than one CPU is known.
 *
 * Loads with kexec_file_load(2), then reboot(2) with LINUX_REBOOT_CMD_KEXEC:
 * drivers shut down (powervr stops the GPU firmware) and the new kernel
 * starts. Does not return on success.
 *
 * Freestanding: raw aarch64 Linux syscalls, no libc, static.
 */

#define PROG "kexec-load"
#include "sys.h"

#define SYS_sync		81
#define SYS_reboot		142
#define SYS_kexec_file_load	294

#define LINUX_REBOOT_MAGIC1	0xfee1dead
#define LINUX_REBOOT_MAGIC2	672274793
#define LINUX_REBOOT_CMD_KEXEC	0x45584543

static void put_err(const char *what, long err)
{
	char buf[8];

	hex(buf, (u64)-err, 2);
	out(2, PROG ": ");
	out(2, what);
	out(2, " failed: error -");
	out(2, buf);
	out(2, "\n");
}

static void run(int argc, char **argv)
{
	long kfd, ifd, err;

	if (argc != 4)
		fail("usage: kexec-load IMAGE INITRD \"COMMAND LINE\"");
	kfd = sys6(SYS_openat, AT_FDCWD, (long)argv[1], O_RDONLY, 0, 0, 0);
	if (kfd < 0)
		fail("cannot open the image");
	ifd = sys6(SYS_openat, AT_FDCWD, (long)argv[2], O_RDONLY, 0, 0, 0);
	if (ifd < 0)
		fail("cannot open the ramdisk");

	out(1, PROG ": loading\n");
	err = sys6(SYS_kexec_file_load, kfd, ifd, (long)slen(argv[3]) + 1, (long)argv[3], 0, 0);
	if (err) {
		put_err("kexec_file_load", err);
		if (err == -38)
			out(2, PROG ": this kernel has no CONFIG_KEXEC_FILE\n");
		else if (err == -16 || err == -22)
			out(2, PROG ": with more than one CPU known arm64 refuses: boot with nr_cpus=1\n");
		quit(1);
	}
	sys6(SYS_close, kfd, 0, 0, 0, 0, 0);
	sys6(SYS_close, ifd, 0, 0, 0, 0, 0);
	out(1, PROG ": loaded, starting the new kernel\n");
	sys6(SYS_sync, 0, 0, 0, 0, 0, 0);
	err = sys6(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, LINUX_REBOOT_CMD_KEXEC, 0,
		   0, 0);
	put_err("reboot(KEXEC)", err);
	quit(1);
}

ENTRY(run);
