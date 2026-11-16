/* SPDX-License-Identifier: MIT */
/*
 * Shared by regread and gfx-power: raw aarch64 Linux syscalls and a few
 * helpers, so the tools need no libc. Header-only; every file that includes
 * it defines PROG (its name, for error messages).
 */
#ifndef XDROID_TOOLS_SYS_H
#define XDROID_TOOLS_SYS_H

typedef unsigned long u64;
typedef unsigned int u32;

#define SYS_openat	56
#define SYS_close	57
#define SYS_write	64
#define SYS_exit	93
#define SYS_nanosleep	101
#define SYS_munmap	215
#define SYS_mmap	222

#define AT_FDCWD	(-100)
#define O_RDONLY	0
#define O_RDWR		2
#define O_SYNC		04010000
#define PROT_READ	1
#define PROT_WRITE	2
#define MAP_SHARED	1
/* A multiple of every arm64 page size (4K, 16K, 64K). */
#define MAP_ALIGN	0x10000UL

static inline long sys6(long n, long a, long b, long c, long d, long e, long f)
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

static inline u64 slen(const char *s)
{
	u64 n = 0;

	while (s[n])
		n++;
	return n;
}

static inline int seq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static inline void out(int fd, const char *s)
{
	sys6(SYS_write, fd, (long)s, (long)slen(s), 0, 0, 0);
}

static inline void __attribute__((noreturn)) quit(int code)
{
	sys6(SYS_exit, code, 0, 0, 0, 0, 0);
	for (;;)
		;
}

static inline void __attribute__((noreturn)) fail(const char *msg)
{
	out(2, PROG ": ");
	out(2, msg);
	out(2, "\n");
	quit(1);
}

static inline void sleep_us(long us)
{
	long ts[2] = { us / 1000000, (us % 1000000) * 1000 };

	sys6(SYS_nanosleep, (long)ts, 0, 0, 0, 0, 0);
}

/* Accepts hex with 0x, or decimal. Returns 0 on a parse error. */
static inline int parse(const char *s, u64 *v)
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

/* "0x" + width hex digits + NUL into buf (at least width + 3 bytes). */
static inline void hex(char *buf, u64 v, int width)
{
	static const char digits[] = "0123456789abcdef";
	int i;

	buf[0] = '0';
	buf[1] = 'x';
	for (i = 0; i < width; i++)
		buf[2 + i] = digits[(v >> (4 * (width - 1 - i))) & 0xf];
	buf[2 + width] = 0;
}

/*
 * Map [addr, addr + len) of physical memory through /dev/mem. Returns a
 * pointer to addr; *map_base and *map_len are what munmap needs.
 */
static inline volatile u32 *map_phys(u64 addr, u64 len, int writable, long *map_base,
			      u64 *map_len)
{
	u64 base = addr & ~(MAP_ALIGN - 1);
	u64 span = ((addr + len - base) + MAP_ALIGN - 1) & ~(MAP_ALIGN - 1);
	long fd, map;

	fd = sys6(SYS_openat, AT_FDCWD, (long)"/dev/mem",
		  (writable ? O_RDWR : O_RDONLY) | O_SYNC, 0, 0, 0);
	if (fd < 0)
		fail("cannot open /dev/mem (CONFIG_DEVMEM, STRICT_DEVMEM?)");
	map = sys6(SYS_mmap, 0, (long)span,
		   PROT_READ | (writable ? PROT_WRITE : 0), MAP_SHARED, fd, (long)base);
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	if (map < 0 && map > -4096)
		fail("mmap of /dev/mem failed");
	*map_base = map;
	*map_len = span;
	return (volatile u32 *)(map + (addr - base));
}

/* The kernel enters with sp -> argc, argv[0..], NULL, envp... */
#define ENTRY(run)							\
	void cmain(long *sp)						\
	{								\
		run((int)sp[0], (char **)(sp + 1));			\
		quit(0);						\
	}								\
	__asm__(".text\n"						\
		".global _start\n"					\
		"_start:\n"						\
		"	mov	x0, sp\n"				\
		"	bl	cmain\n")

#endif
