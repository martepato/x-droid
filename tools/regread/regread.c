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

typedef unsigned long u64;
typedef unsigned int u32;

#define SYS_openat	56
#define SYS_close	57
#define SYS_write	64
#define SYS_exit	93
#define SYS_munmap	215
#define SYS_mmap	222

#define AT_FDCWD	(-100)
#define O_RDONLY	0
#define O_SYNC		04010000
#define PROT_READ	1
#define MAP_SHARED	1
/* A multiple of every arm64 page size (4K, 16K, 64K). */
#define MAP_ALIGN	0x10000UL
#define MAX_COUNT	256

static long sys6(long n, long a, long b, long c, long d, long e, long f)
{
	register long x8 __asm__("x8") = n;
	register long x0 __asm__("x0") = a;
	register long x1 __asm__("x1") = b;
	register long x2 __asm__("x2") = c;
	register long x3 __asm__("x3") = d;
	register long x4 __asm__("x4") = e;
	register long x5 __asm__("x5") = f;

	__asm__ volatile("svc #0"
			 : "+r"(x0)
			 : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
			 : "memory");
	return x0;
}

static u64 slen(const char *s)
{
	u64 n = 0;

	while (s[n])
		n++;
	return n;
}

static void out(int fd, const char *s)
{
	sys6(SYS_write, fd, (long)s, (long)slen(s), 0, 0, 0);
}

static void __attribute__((noreturn)) quit(int code)
{
	sys6(SYS_exit, code, 0, 0, 0, 0, 0);
	for (;;)
		;
}

static void __attribute__((noreturn)) fail(const char *msg)
{
	out(2, "regread: ");
	out(2, msg);
	out(2, "\n");
	quit(1);
}

/* Accepts hex with 0x, or decimal. Returns 0 on a parse error. */
static int parse(const char *s, u64 *v)
{
	u64 r = 0;
	int base = 10, digits = 0;

	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		base = 16;
		s += 2;
	}
	for (; *s; s++, digits++) {
		u64 d;

		if (*s >= '0' && *s <= '9')
			d = *s - '0';
		else if (base == 16 && *s >= 'a' && *s <= 'f')
			d = *s - 'a' + 10;
		else if (base == 16 && *s >= 'A' && *s <= 'F')
			d = *s - 'A' + 10;
		else
			return 0;
		if (r > (~0UL - d) / base)
			return 0;
		r = r * base + d;
	}
	*v = r;
	return digits > 0;
}

static void hex(char *buf, u64 v, int width)
{
	static const char digits[] = "0123456789abcdef";
	int i;

	buf[0] = '0';
	buf[1] = 'x';
	for (i = 0; i < width; i++)
		buf[2 + i] = digits[(v >> (4 * (width - 1 - i))) & 0xf];
	buf[2 + width] = 0;
}

static void run(int argc, char **argv)
{
	u64 addr, count = 1, base, span, i;
	volatile u32 *regs;
	long fd, map;
	char a[20], v[12];

	if (argc < 2 || argc > 3)
		fail("usage: regread <phys addr> [count]");
	if (!parse(argv[1], &addr) || (addr & 3))
		fail("address must be a 4-byte aligned number");
	if (argc == 3 && (!parse(argv[2], &count) || count == 0 || count > MAX_COUNT))
		fail("count must be 1..256");

	base = addr & ~(MAP_ALIGN - 1);
	span = ((addr + count * 4 - base) + MAP_ALIGN - 1) & ~(MAP_ALIGN - 1);

	fd = sys6(SYS_openat, AT_FDCWD, (long)"/dev/mem", O_RDONLY | O_SYNC, 0, 0, 0);
	if (fd < 0)
		fail("cannot open /dev/mem (CONFIG_DEVMEM, STRICT_DEVMEM?)");
	map = sys6(SYS_mmap, 0, (long)span, PROT_READ, MAP_SHARED, fd, (long)base);
	if (map < 0 && map > -4096)
		fail("mmap of /dev/mem failed");

	regs = (volatile u32 *)(map + (addr - base));
	for (i = 0; i < count; i++) {
		hex(a, addr + i * 4, 9);
		hex(v, regs[i], 8);
		out(1, a);
		out(1, ": ");
		out(1, v);
		out(1, "\n");
	}
	sys6(SYS_munmap, map, (long)span, 0, 0, 0, 0);
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
}

/* The kernel enters with sp -> argc, argv[0..], NULL, envp... */
void cmain(long *sp)
{
	run((int)sp[0], (char **)(sp + 1));
	quit(0);
}

__asm__(".text\n"
	".global _start\n"
	"_start:\n"
	"	mov	x0, sp\n"
	"	bl	cmain\n");
