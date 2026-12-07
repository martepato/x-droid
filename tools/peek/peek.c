/* peek ADDR [COUNT] [VALUE]: read COUNT 32-bit words of physical memory
 * (MMIO) through /dev/mem, or write VALUE to ADDR. Freestanding, static,
 * no libc: for the test ramdisk, whose busybox has no devmem.
 * Build: tools/peek/build.sh (clang + ld.lld, aarch64-linux). */
typedef unsigned long u64;
typedef unsigned int u32;

static long sys(long n, long a, long b, long c, long d, long e, long f)
{
	register long x8 asm("x8") = n, x0 asm("x0") = a, x1 asm("x1") = b,
		x2 asm("x2") = c, x3 asm("x3") = d, x4 asm("x4") = e, x5 asm("x5") = f;
	asm volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
	return x0;
}

static u64 num(const char *s)
{
	u64 v = 0;
	int base = 10;
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
	for (; *s; s++) {
		int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10
			: *s >= 'A' && *s <= 'F' ? *s - 'A' + 10 : -1;
		if (d < 0 || d >= base) break;
		v = v * base + d;
	}
	return v;
}

static void hex(char *p, u64 v, int n)
{
	for (int i = n - 1; i >= 0; i--, v >>= 4)
		p[i] = "0123456789abcdef"[v & 15];
}

void start_c(long *sp)
{
	long argc = sp[0];
	char **argv = (char **)(sp + 1);
	char devmem[9];
	devmem[0] = '/'; devmem[1] = 'd'; devmem[2] = 'e'; devmem[3] = 'v'; devmem[4] = '/';
	devmem[5] = 'm'; devmem[6] = 'e'; devmem[7] = 'm'; devmem[8] = 0;
	if (argc < 2)
		sys(93, 2, 0, 0, 0, 0, 0);
	u64 addr = num(argv[1]) & ~3UL;
	u64 count = argc > 2 ? num(argv[2]) : 1;
	long fd = sys(56, -100, (long)devmem, 2 | 0x101000 /* O_RDWR|O_SYNC */, 0, 0, 0);
	if (fd < 0)
		sys(93, 3, 0, 0, 0, 0, 0);
	u64 base = addr & ~0x3fffUL, len = ((addr - base) + 4 * count + 0x3fff) & ~0x3fffUL;
	long map = sys(222, 0, len, 3, 1 /* MAP_SHARED */, fd, base);
	if (map < 0 && map > -4096)
		sys(93, 4, 0, 0, 0, 0, 0);
	volatile u32 *w = (volatile u32 *)(map + (addr - base));
	if (argc > 3) {
		w[0] = (u32)num(argv[3]);
		count = 1;
	}
	char line[32];
	for (u64 i = 0; i < count; i++) {
		hex(line, addr + 4 * i, 9);
		line[9] = ':'; line[10] = ' ';
		hex(line + 11, w[i], 8);
		line[19] = '\n';
		sys(64, 1, (long)line, 20, 0, 0, 0);
	}
	sys(93, 0, 0, 0, 0, 0, 0);
}

asm(".globl _start\n_start:\n mov x0, sp\n bl start_c\n");
