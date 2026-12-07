/*
 * xd-ios-file: the iOS side of persistent userdata (docs/STORAGE.md).
 * Runs on jailbroken iOS (palera1n -l); built and ad-hoc signed by
 * tools/userdata/build.sh. Everything it writes goes through iOS's own
 * APFS driver, into one file named on the command line.
 *
 *   xd-ios-file extents FILE        physical extents as iOS sees them
 *                                   (F_LOG2PHYS_EXT), "EXT logical physical
 *                                   length" in bytes, like xd-userdata fiemap
 *   xd-ios-file create FILE BYTES   new file, BYTES of zeros, fully written
 *                                   and F_FULLFSYNC'd; refuses an existing
 *                                   file
 *   xd-ios-file patch FILE          applies the record stream on stdin
 *                                   (scripts/host/userdata-image.py) inside
 *                                   the file's current size, never past it
 *   xd-ios-file sha256 FILE         SHA-256 of the whole file
 *   xd-ios-file delete-volume --probe | /dev/diskNsM
 *                                   APFS.framework's APFSVolumeDelete (iOS 16
 *                                   ships no apfs_deletefs); --probe only checks
 *                                   that it can be found. The caller
 *                                   (userdata-ios.sh) checks the volume's marker
 *                                   file first.
 */
#include <dlfcn.h>
#include <CommonCrypto/CommonDigest.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHUNK (1u << 20)

static void die(const char *msg, const char *arg)
{
	fprintf(stderr, "xd-ios-file: %s%s%s%s%s\n", msg, arg ? ": " : "", arg ? arg : "",
		errno ? ": " : "", errno ? strerror(errno) : "");
	exit(2);
}

static uint64_t u64arg(const char *s)
{
	char *end;
	errno = 0;
	unsigned long long v = strtoull(s, &end, 0);
	if (errno || *end || end == s)
		die("not a number", s);
	return v;
}

static int cmd_extents(const char *path)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		die("open", path);
	struct stat st;
	if (fstat(fd, &st))
		die("fstat", path);
	uint64_t size = st.st_size, off = 0, n = 0;
	uint64_t cl = 0, cp = 0, clen = 0;
	printf("file %s size %" PRIu64 " allocated %" PRIu64 "\n", path, size, (uint64_t)st.st_blocks * 512);
	while (off < size) {
		struct log2phys l2p = {0};
		l2p.l2p_contigbytes = (off_t)(size - off);
		l2p.l2p_devoffset = (off_t)off;
		if (fcntl(fd, F_LOG2PHYS_EXT, &l2p) == -1)
			die("F_LOG2PHYS_EXT", path);
		if (l2p.l2p_contigbytes <= 0) {
			errno = 0;
			die("no mapping (hole?) in", path);
		}
		uint64_t phys = l2p.l2p_devoffset, len = l2p.l2p_contigbytes;
		if (clen && cl + clen == off && cp + clen == phys) {
			clen += len;
		} else {
			if (clen) {
				printf("EXT %" PRIu64 " %" PRIu64 " %" PRIu64 "\n", cl, cp, clen);
				n++;
			}
			cl = off;
			cp = phys;
			clen = len;
		}
		off += len;
	}
	if (clen) {
		printf("EXT %" PRIu64 " %" PRIu64 " %" PRIu64 "\n", cl, cp, clen);
		n++;
	}
	printf("extents %" PRIu64 "\n", n);
	close(fd);
	return 0;
}

static int cmd_create(const char *path, uint64_t bytes)
{
	if (!bytes || bytes % 4096) {
		errno = 0;
		die("size must be a non-zero multiple of 4096", NULL);
	}
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0)
		die("create (must not exist yet)", path);
	char *z = calloc(1, CHUNK);
	if (!z)
		die("calloc", NULL);
	/* Ask for contiguous space first; plain writes follow either way. */
	fstore_t fst = {F_ALLOCATECONTIG | F_ALLOCATEALL, F_PEOFPOSMODE, 0, (off_t)bytes, 0};
	if (fcntl(fd, F_PREALLOCATE, &fst) == -1) {
		fst.fst_flags = F_ALLOCATEALL;
		fcntl(fd, F_PREALLOCATE, &fst);
	}
	for (uint64_t off = 0; off < bytes;) {
		size_t n = bytes - off < CHUNK ? (size_t)(bytes - off) : CHUNK;
		ssize_t w = pwrite(fd, z, n, (off_t)off);
		if (w <= 0)
			die("write", path);
		off += (uint64_t)w;
		if ((off & ((1ull << 30) - 1)) == 0)
			fprintf(stderr, "  %" PRIu64 " MiB\n", off >> 20);
	}
	if (fcntl(fd, F_FULLFSYNC) == -1)
		die("F_FULLFSYNC", path);
	close(fd);
	printf("created %s: %" PRIu64 " bytes\n", path, bytes);
	return 0;
}

static int read_full(void *buf, size_t len)
{
	size_t done = 0;
	while (done < len) {
		ssize_t r = read(0, (char *)buf + done, len - done);
		if (r <= 0)
			return -1;
		done += (size_t)r;
	}
	return 0;
}

static uint64_t get64(const uint8_t *p)
{
	uint64_t v = 0;
	for (int i = 7; i >= 0; i--)
		v = v << 8 | p[i];
	return v;
}

static int cmd_patch(const char *path)
{
	int fd = open(path, O_RDWR);
	if (fd < 0)
		die("open", path);
	struct stat st;
	if (fstat(fd, &st))
		die("fstat", path);
	uint64_t size = st.st_size, records = 0, bytes = 0;
	uint8_t hdr[16];
	if (read_full(hdr, 8) || memcmp(hdr, "XDPATCH1", 8)) {
		errno = 0;
		die("stdin is not an XDPATCH1 stream", NULL);
	}
	uint64_t image = 0;
	if (read_full(hdr, 8)) {
		errno = 0;
		die("short stream", NULL);
	}
	image = get64(hdr);
	if (image != size) {
		errno = 0;
		fprintf(stderr, "stream is for %" PRIu64 " bytes, file has %" PRIu64 "\n", image, size);
		die("size mismatch, nothing written", NULL);
	}
	uint8_t *buf = malloc(CHUNK);
	if (!buf)
		die("malloc", NULL);
	for (;;) {
		if (read_full(hdr, 12)) {
			errno = 0;
			die("short stream (no end record)", NULL);
		}
		uint64_t off = get64(hdr);
		uint32_t len = hdr[8] | hdr[9] << 8 | hdr[10] << 16 | (uint32_t)hdr[11] << 24;
		if (len == 0 && off == UINT64_MAX)
			break;
		if (len == 0 || len > CHUNK || off % 4096 || len % 4096 || off + len > size || off + len < off) {
			errno = 0;
			die("bad record (outside the file or unaligned); file may be partly patched", NULL);
		}
		if (read_full(buf, len)) {
			errno = 0;
			die("short record", NULL);
		}
		if (pwrite(fd, buf, len, (off_t)off) != (ssize_t)len)
			die("write", path);
		records++;
		bytes += len;
	}
	if (fcntl(fd, F_FULLFSYNC) == -1)
		die("F_FULLFSYNC", path);
	close(fd);
	printf("patched %s: %" PRIu64 " records, %" PRIu64 " bytes\n", path, records, bytes);
	return 0;
}

static int cmd_sha256(const char *path)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		die("open", path);
	CC_SHA256_CTX c;
	CC_SHA256_Init(&c);
	uint8_t *buf = malloc(CHUNK), md[CC_SHA256_DIGEST_LENGTH];
	if (!buf)
		die("malloc", NULL);
	ssize_t r;
	while ((r = read(fd, buf, CHUNK)) > 0)
		CC_SHA256_Update(&c, buf, (CC_LONG)r);
	if (r < 0)
		die("read", path);
	CC_SHA256_Final(md, &c);
	for (int i = 0; i < CC_SHA256_DIGEST_LENGTH; i++)
		printf("%02x", md[i]);
	printf("  %s\n", path);
	close(fd);
	return 0;
}

static int cmd_delete_volume(const char *arg)
{
	void *h = dlopen("/System/Library/PrivateFrameworks/APFS.framework/APFS", RTLD_NOW);
	int (*del)(const char *) = h ? (int (*)(const char *))dlsym(h, "APFSVolumeDelete") : NULL;
	if (!del) {
		fprintf(stderr, "xd-ios-file: APFSVolumeDelete not found: %s\n", dlerror());
		return 1;
	}
	if (!strcmp(arg, "--probe")) {
		printf("APFSVolumeDelete found\n");
		return 0;
	}
	const char *name = arg;
	if (!strncmp(name, "/dev/", 5))
		name += 5;
	unsigned a, b;
	char end;
	if (sscanf(name, "disk%us%u%c", &a, &b, &end) != 2) {
		errno = 0;
		die("not a volume device (diskNsM)", arg);
	}
	int r = del(name);
	printf("APFSVolumeDelete(%s) = %d\n", name, r);
	return r ? 1 : 0;
}

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "extents"))
		return cmd_extents(argv[2]);
	if (argc == 4 && !strcmp(argv[1], "create"))
		return cmd_create(argv[2], u64arg(argv[3]));
	if (argc == 3 && !strcmp(argv[1], "patch"))
		return cmd_patch(argv[2]);
	if (argc == 3 && !strcmp(argv[1], "sha256"))
		return cmd_sha256(argv[2]);
	if (argc == 3 && !strcmp(argv[1], "delete-volume"))
		return cmd_delete_volume(argv[2]);
	fprintf(stderr, "usage: xd-ios-file extents FILE | create FILE BYTES | patch FILE | sha256 FILE |\n"
			"       delete-volume --probe|/dev/diskNsM\n");
	return 2;
}
