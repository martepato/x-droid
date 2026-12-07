// Kernel base/slide on palera1n: libkrw's kbase() (dlopen'd), then a check
// read of the Mach-O magic at that address (a mapped address by definition).
#include <dlfcn.h>
#include <stdio.h>
#include <stdint.h>
int main(int argc, char **argv) {
    void *h = dlopen("/var/jb/usr/lib/libkrw.0.dylib", RTLD_NOW);
    if (!h) { printf("dlopen: %s\n", dlerror()); return 1; }
    int (*kbase)(uint64_t *) = dlsym(h, "kbase");
    int (*kread)(uint64_t, void *, size_t) = dlsym(h, "kread");
    if (!kbase) { printf("no kbase\n"); return 1; }
    uint64_t base = 0;
    int r = kbase(&base);
    printf("kbase = %d base %#llx slide %#llx\n", r, (unsigned long long)base,
           (unsigned long long)(base - 0xfffffff007004000ull));
    if (!r && base && kread && argc > 1) {
        uint32_t magic = 0;
        r = kread(base, &magic, 4);
        printf("kread(base) = %d magic %#x\n", r, magic);
    }
    return 0;
}
