/*
 * xd-userdata: test tool for persistent userdata (docs/STORAGE.md).
 *
 * Built twice by tools/userdata/build.sh: static for the phone (aarch64
 * Linux, musl) and natively for the Mac. One source, so the test pattern is
 * generated and checked by the same code on both sides.
 *
 *   xd-userdata gen FILE BLOCKS SEED          write a pattern file (Mac)
 *   xd-userdata check PATH BLOCKS SEED[,SEED] count blocks of each pattern
 *   xd-userdata fiemap FILE [--dev BLKDEV] [--table]
 *                                             extents of FILE, checked;
 *                                             --table prints dmctl targets
 *   xd-userdata write DEV BLOCKS SEED --from SEED[,SEED] [--forever SEED2]
 *                                             pattern write, only to the
 *                                             dm device named xd-utest
 *   xd-userdata sb DEV                        ext4 magic and UUID
 *
 * Pattern: every 4 KiB block starts with "XDUDPAT1", its block index, the
 * seed and the block count (little endian u64 each), followed by a
 * splitmix64 stream keyed by seed and index. A block belongs to a seed only
 * if all 4096 bytes match.
 *
 * Nothing here writes anywhere except `write`, and `write` refuses unless
 * the target is the device-mapper device "xd-utest" of exactly BLOCKS
 * blocks and every one of its blocks already holds one of the --from
 * patterns (so the mapping is proven before the first byte is written).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/fiemap.h>
#include <linux/fs.h>
#endif

#define BS 4096
#define MAXSEEDS 8

static void die(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
#include <stdarg.h>
static void die(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "xd-userdata: ");
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
	exit(2);
}

static uint64_t u64arg(const char *s)
{
	char *end;
	errno = 0;
	unsigned long long v = strtoull(s, &end, 0);
	if (errno || *end || end == s)
		die("not a number: %s", s);
	return v;
}

static void put64(uint8_t *p, uint64_t v)
{
	for (int i = 0; i < 8; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

static void make_block(uint8_t *b, uint64_t index, uint64_t seed, uint64_t total)
{
	memcpy(b, "XDUDPAT1", 8);
	put64(b + 8, index);
	put64(b + 16, seed);
	put64(b + 24, total);
	uint64_t x = seed * 0x9E3779B97F4A7C15ull ^ (index + 1) * 0xD1B54A32D192ED03ull;
	for (int off = 32; off < BS; off += 8) {
		uint64_t z = (x += 0x9E3779B97F4A7C15ull);
		z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
		z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
		put64(b + off, z ^ (z >> 31));
	}
}

static int parse_seeds(const char *s, uint64_t *seeds)
{
	int n = 0;
	char buf[256];
	snprintf(buf, sizeof(buf), "%s", s);
	for (char *t = strtok(buf, ","); t; t = strtok(NULL, ",")) {
		if (n == MAXSEEDS)
			die("too many seeds");
		seeds[n++] = u64arg(t);
	}
	if (!n)
		die("no seed");
	return n;
}

static int full_pread(int fd, void *buf, size_t len, off_t off)
{
	size_t done = 0;
	while (done < len) {
		ssize_t r = pread(fd, (char *)buf + done, len - done, off + done);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return -1;
		done += r;
	}
	return 0;
}

static int full_pwrite(int fd, const void *buf, size_t len, off_t off)
{
	size_t done = 0;
	while (done < len) {
		ssize_t r = pwrite(fd, (const char *)buf + done, len - done, off + done);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return -1;
		done += r;
	}
	return 0;
}

static uint64_t dev_or_file_size(int fd)
{
	struct stat st;
	if (fstat(fd, &st))
		die("fstat: %s", strerror(errno));
	if (S_ISREG(st.st_mode))
		return st.st_size;
#ifdef __linux__
	if (S_ISBLK(st.st_mode)) {
		uint64_t sz;
		if (ioctl(fd, BLKGETSIZE64, &sz))
			die("BLKGETSIZE64: %s", strerror(errno));
		return sz;
	}
#endif
	die("not a regular file or block device");
}

/* ---- gen ---------------------------------------------------------------- */

static int cmd_gen(int argc, char **argv)
{
	if (argc != 5)
		die("usage: gen FILE BLOCKS SEED");
	uint64_t blocks = u64arg(argv[3]), seed = u64arg(argv[4]);
	int fd = open(argv[2], O_WRONLY | O_CREAT | O_EXCL, 0644);
	if (fd < 0)
		die("%s: %s (it must not exist yet)", argv[2], strerror(errno));
	static uint8_t b[BS * 64];
	for (uint64_t i = 0; i < blocks;) {
		uint64_t n = blocks - i < 64 ? blocks - i : 64;
		for (uint64_t j = 0; j < n; j++)
			make_block(b + j * BS, i + j, seed, blocks);
		if (full_pwrite(fd, b, n * BS, (off_t)(i * BS)))
			die("write: %s", strerror(errno));
		i += n;
	}
	if (fsync(fd) || close(fd))
		die("fsync: %s", strerror(errno));
	printf("wrote %s: %" PRIu64 " blocks, seed %" PRIu64 "\n", argv[2], blocks, seed);
	return 0;
}

/* ---- check -------------------------------------------------------------- */

static int cmd_check(int argc, char **argv)
{
	if (argc != 5)
		die("usage: check PATH BLOCKS SEED[,SEED...]");
	uint64_t blocks = u64arg(argv[3]), seeds[MAXSEEDS], count[MAXSEEDS] = {0}, bad = 0;
	int ns = parse_seeds(argv[4], seeds);
	int fd = open(argv[2], O_RDONLY);
	if (fd < 0)
		die("%s: %s", argv[2], strerror(errno));
	uint64_t size = dev_or_file_size(fd);
	if (size != blocks * BS)
		printf("WARNING: size %" PRIu64 " is not %" PRIu64 " blocks\n", size, blocks);
#ifdef POSIX_FADV_DONTNEED
	posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
#endif
	static uint8_t got[BS * 64], want[BS];
	for (uint64_t i = 0; i < blocks;) {
		uint64_t n = blocks - i < 64 ? blocks - i : 64;
		if (full_pread(fd, got, n * BS, (off_t)(i * BS)))
			die("read at block %" PRIu64 ": %s", i, strerror(errno));
		for (uint64_t j = 0; j < n; j++) {
			int k;
			for (k = 0; k < ns; k++) {
				make_block(want, i + j, seeds[k], blocks);
				if (!memcmp(got + j * BS, want, BS))
					break;
			}
			if (k < ns) {
				count[k]++;
			} else {
				if (bad < 10) {
					const uint8_t *g = got + j * BS;
					printf("BAD block %" PRIu64 ": starts %02x%02x%02x%02x%02x%02x%02x%02x\n",
					       i + j, g[0], g[1], g[2], g[3], g[4], g[5], g[6], g[7]);
				}
				bad++;
			}
		}
		i += n;
	}
	close(fd);
	for (int k = 0; k < ns; k++)
		printf("seed %" PRIu64 ": %" PRIu64 " blocks\n", seeds[k], count[k]);
	printf("bad: %" PRIu64 " of %" PRIu64 " blocks\n", bad, blocks);
	printf(bad ? "RESULT: FAIL\n" : "RESULT: OK\n");
	return bad ? 1 : 0;
}

/* ---- sb ----------------------------------------------------------------- */

static int cmd_sb(int argc, char **argv)
{
	if (argc != 3)
		die("usage: sb DEV");
	int fd = open(argv[2], O_RDONLY);
	if (fd < 0)
		die("%s: %s", argv[2], strerror(errno));
	uint8_t sb[1024];
	if (full_pread(fd, sb, sizeof(sb), 1024))
		die("read: %s", strerror(errno));
	unsigned magic = sb[0x38] | sb[0x39] << 8;
	const uint8_t *u = sb + 0x68;
	printf("magic %04x%s\n", magic, magic == 0xef53 ? " (ext4)" : " (not ext4)");
	printf("uuid %02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x\n",
	       u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12],
	       u[13], u[14], u[15]);
	return magic == 0xef53 ? 0 : 1;
}

#ifdef __linux__
/* ---- fiemap ------------------------------------------------------------- */

struct ext {
	uint64_t logical, physical, length;
};

static int cmp_phys(const void *a, const void *b)
{
	const struct ext *x = a, *y = b;
	return x->physical < y->physical ? -1 : x->physical > y->physical;
}

static int cmd_fiemap(int argc, char **argv)
{
	const char *file = NULL, *dev = NULL;
	int table = 0;
	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "--dev") && i + 1 < argc)
			dev = argv[++i];
		else if (!strcmp(argv[i], "--table"))
			table = 1;
		else if (!file)
			file = argv[i];
		else
			die("usage: fiemap FILE [--dev BLKDEV] [--table]");
	}
	if (!file)
		die("usage: fiemap FILE [--dev BLKDEV] [--table]");
	if (table && !dev)
		die("--table needs --dev");

	int fd = open(file, O_RDONLY);
	if (fd < 0)
		die("%s: %s", file, strerror(errno));
	struct stat st;
	if (fstat(fd, &st))
		die("fstat: %s", strerror(errno));
	int errors = 0;
#define FAILED(...) do { fprintf(stdout, "CHECK FAILED: " __VA_ARGS__); fputc('\n', stdout); errors++; } while (0)
	if (!S_ISREG(st.st_mode))
		FAILED("not a regular file");
	uint64_t size = st.st_size;
	if (size % BS)
		FAILED("size %" PRIu64 " not a multiple of 4096", size);
	if ((uint64_t)st.st_blocks * 512 < size)
		FAILED("not fully allocated: %" PRIu64 " of %" PRIu64 " bytes", (uint64_t)st.st_blocks * 512, size);
#ifdef STATX_ATTR_COMPRESSED
	{
		struct statx sx;
		if (!statx(fd, "", AT_EMPTY_PATH, STATX_BASIC_STATS, &sx) &&
		    (sx.stx_attributes_mask & STATX_ATTR_COMPRESSED) &&
		    (sx.stx_attributes & STATX_ATTR_COMPRESSED))
			FAILED("file is compressed");
	}
#endif
	uint64_t devsize = 0;
	if (dev) {
		int dfd = open(dev, O_RDONLY);
		if (dfd < 0)
			die("%s: %s", dev, strerror(errno));
		devsize = dev_or_file_size(dfd);
		close(dfd);
	}

	size_t cap = 1024, n = 0;
	struct ext *e = malloc(cap * sizeof(*e));
	const unsigned per = 256;
	struct fiemap *fm = calloc(1, sizeof(*fm) + per * sizeof(struct fiemap_extent));
	if (!e || !fm)
		die("out of memory");
	uint64_t start = 0, expect = 0;
	int last = 0;
	while (!last && start < size) {
		memset(fm, 0, sizeof(*fm));
		fm->fm_start = start;
		fm->fm_length = size - start;
		fm->fm_flags = FIEMAP_FLAG_SYNC;
		fm->fm_extent_count = per;
		if (ioctl(fd, FS_IOC_FIEMAP, fm))
			die("FS_IOC_FIEMAP: %s", strerror(errno));
		if (!fm->fm_mapped_extents)
			break;
		for (unsigned i = 0; i < fm->fm_mapped_extents; i++) {
			struct fiemap_extent *x = &fm->fm_extents[i];
			uint32_t odd = x->fe_flags & ~(FIEMAP_EXTENT_LAST | FIEMAP_EXTENT_MERGED);
			if (odd)
				FAILED("extent at %llu has flags 0x%x", (unsigned long long)x->fe_logical, x->fe_flags);
			if (x->fe_logical != expect)
				FAILED("hole or overlap: extent at %llu, expected %" PRIu64,
				       (unsigned long long)x->fe_logical, expect);
			if ((x->fe_physical | x->fe_length | x->fe_logical) % BS)
				FAILED("extent at %llu not 4 KiB aligned", (unsigned long long)x->fe_logical);
			if (dev && x->fe_physical + x->fe_length > devsize)
				FAILED("extent at %llu ends past the end of %s", (unsigned long long)x->fe_logical, dev);
			if (!x->fe_physical)
				FAILED("extent at %llu at physical 0", (unsigned long long)x->fe_logical);
			expect = x->fe_logical + x->fe_length;
			if (n && e[n - 1].logical + e[n - 1].length == x->fe_logical &&
			    e[n - 1].physical + e[n - 1].length == x->fe_physical) {
				e[n - 1].length += x->fe_length;
			} else {
				if (n == cap && !(e = realloc(e, (cap *= 2) * sizeof(*e))))
					die("out of memory");
				e[n++] = (struct ext){x->fe_logical, x->fe_physical, x->fe_length};
			}
			if (x->fe_flags & FIEMAP_EXTENT_LAST)
				last = 1;
		}
		start = expect;
	}
	if (expect != size)
		FAILED("extents cover %" PRIu64 " of %" PRIu64 " bytes", expect, size);
	if (!last)
		FAILED("no extent flagged LAST");
	struct ext *s = malloc(n * sizeof(*s));
	if (!s)
		die("out of memory");
	memcpy(s, e, n * sizeof(*s));
	qsort(s, n, sizeof(*s), cmp_phys);
	for (size_t i = 1; i < n; i++)
		if (s[i - 1].physical + s[i - 1].length > s[i].physical)
			FAILED("extents overlap on disk at %" PRIu64, s[i].physical);
	free(s);

	if (table) {
		if (errors)
			die("%d check(s) failed, no table", errors);
		for (size_t i = 0; i < n; i++)
			printf("%slinear %" PRIu64 " %" PRIu64 " %s %" PRIu64, i ? " " : "",
			       e[i].logical / 512, e[i].length / 512, dev, e[i].physical / 512);
		printf("\n");
		return 0;
	}
	printf("file %s size %" PRIu64 " extents %zu\n", file, size, n);
	for (size_t i = 0; i < n; i++)
		printf("EXT %" PRIu64 " %" PRIu64 " %" PRIu64 "\n", e[i].logical, e[i].physical, e[i].length);
	printf(errors ? "RESULT: FAIL (%d)\n" : "RESULT: OK\n", errors);
	return errors ? 1 : 0;
}

/* ---- write -------------------------------------------------------------- */

static void require_xd_utest(const char *path, uint64_t blocks)
{
	char real[PATH_MAX], sys[PATH_MAX], name[64] = "";
	if (!realpath(path, real))
		die("%s: %s", path, strerror(errno));
	const char *base = strrchr(real, '/');
	base = base ? base + 1 : real;
	if (strncmp(base, "dm-", 3))
		die("%s is %s, not a device-mapper device", path, real);
	snprintf(sys, sizeof(sys), "/sys/block/%s/dm/name", base);
	FILE *f = fopen(sys, "r");
	if (!f || !fgets(name, sizeof(name), f))
		die("cannot read %s", sys);
	fclose(f);
	name[strcspn(name, "\n")] = 0;
	if (strcmp(name, "xd-utest"))
		die("%s is dm device \"%s\", not xd-utest: refusing to write", real, name);
	int fd = open(real, O_RDONLY);
	if (fd < 0)
		die("%s: %s", real, strerror(errno));
	uint64_t sz = dev_or_file_size(fd);
	close(fd);
	if (sz != blocks * BS)
		die("%s has %" PRIu64 " bytes, not %" PRIu64 " blocks: refusing to write", real, sz, blocks);
}

static int verify_all(int fd, uint64_t blocks, const uint64_t *seeds, int ns)
{
	static uint8_t got[BS * 64], want[BS];
	for (uint64_t i = 0; i < blocks;) {
		uint64_t n = blocks - i < 64 ? blocks - i : 64;
		if (full_pread(fd, got, n * BS, (off_t)(i * BS)))
			die("read at block %" PRIu64 ": %s", i, strerror(errno));
		for (uint64_t j = 0; j < n; j++) {
			int k;
			for (k = 0; k < ns; k++) {
				make_block(want, i + j, seeds[k], blocks);
				if (!memcmp(got + j * BS, want, BS))
					break;
			}
			if (k == ns) {
				printf("block %" PRIu64 " holds none of the --from patterns\n", i + j);
				return -1;
			}
		}
		i += n;
	}
	return 0;
}

static void write_pass(int fd, uint64_t blocks, uint64_t seed)
{
	static uint8_t b[BS * 64];
	for (uint64_t i = 0; i < blocks;) {
		uint64_t n = blocks - i < 64 ? blocks - i : 64;
		for (uint64_t j = 0; j < n; j++)
			make_block(b + j * BS, i + j, seed, blocks);
		if (full_pwrite(fd, b, n * BS, (off_t)(i * BS)))
			die("write at block %" PRIu64 ": %s", i, strerror(errno));
		i += n;
	}
	if (fsync(fd))
		die("fsync: %s", strerror(errno));
}

static int cmd_write(int argc, char **argv)
{
	if (argc < 7 || strcmp(argv[5], "--from"))
		die("usage: write DEV BLOCKS SEED --from SEED[,SEED] [--forever SEED2]");
	const char *dev = argv[2];
	uint64_t blocks = u64arg(argv[3]), seed = u64arg(argv[4]), from[MAXSEEDS], seed2 = 0;
	int ns = parse_seeds(argv[6], from), forever = 0;
	if (argc == 9 && !strcmp(argv[7], "--forever")) {
		forever = 1;
		seed2 = u64arg(argv[8]);
	} else if (argc != 7) {
		die("usage: write DEV BLOCKS SEED --from SEED[,SEED] [--forever SEED2]");
	}
	require_xd_utest(dev, blocks);
	int fd = open(dev, O_RDWR);
	if (fd < 0)
		die("%s: %s", dev, strerror(errno));
	printf("verifying all %" PRIu64 " blocks before writing\n", blocks);
	if (verify_all(fd, blocks, from, ns))
		die("pre-check failed: nothing written");
	printf("pre-check OK, writing seed %" PRIu64 "\n", seed);
	write_pass(fd, blocks, seed);
	printf("wrote and synced seed %" PRIu64 "\n", seed);
	if (forever) {
		/* Until killed or the phone is reset: the forced-reset test. */
		for (uint64_t pass = 1;; pass++) {
			uint64_t s = pass & 1 ? seed2 : seed;
			write_pass(fd, blocks, s);
			printf("pass %" PRIu64 ": seed %" PRIu64 " synced\n", pass, s);
			fflush(stdout);
		}
	}
	close(fd);
	return 0;
}
#endif

int main(int argc, char **argv)
{
	if (argc < 2)
		die("usage: gen | check | fiemap | write | sb (see the source)");
	if (!strcmp(argv[1], "gen"))
		return cmd_gen(argc, argv);
	if (!strcmp(argv[1], "check"))
		return cmd_check(argc, argv);
	if (!strcmp(argv[1], "sb"))
		return cmd_sb(argc, argv);
#ifdef __linux__
	if (!strcmp(argv[1], "fiemap"))
		return cmd_fiemap(argc, argv);
	if (!strcmp(argv[1], "write"))
		return cmd_write(argc, argv);
#endif
	die("unknown command %s", argv[1]);
}
