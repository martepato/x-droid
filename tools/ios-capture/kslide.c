// Kernel load address from a stackshot (libsystem_kernel's stackshot_* API):
// prints every 8-byte value stored right before the kernel / kernelcache UUID.
// Reads no kernel memory itself.
#include <dlfcn.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
int main(void) {
    void *(*cfg_create)(void) = dlsym(RTLD_DEFAULT, "stackshot_config_create");
    int (*set_flags)(void *, uint64_t) = dlsym(RTLD_DEFAULT, "stackshot_config_set_flags");
    int (*set_pid)(void *, int) = dlsym(RTLD_DEFAULT, "stackshot_config_set_pid");
    int (*capture)(void *) = dlsym(RTLD_DEFAULT, "stackshot_capture_with_config");
    void *(*get_buf)(void *) = dlsym(RTLD_DEFAULT, "stackshot_config_get_stackshot_buffer");
    uint32_t (*get_size)(void *) = dlsym(RTLD_DEFAULT, "stackshot_config_get_stackshot_size");
    if (!cfg_create || !capture) { printf("no stackshot API\n"); return 1; }
    void *c = cfg_create();
    set_pid(c, 0);   // the kernel task only
    // KCDATA format | save load info | save kext load info
    set_flags(c, 0x10000 | 0x2 | 0x8);
    int r = capture(c);
    printf("capture = %d\n", r);
    if (r) return 1;
    uint8_t *b = get_buf(c); uint32_t n = get_size(c);
    printf("stackshot %u bytes\n", n);
    // kernelcache UUID E09E5765-86F5-D38F-D2D6-E47C8DE2C734, kernel UUID 407C5101-7F5C-3681-B232-52284C867A99
    const uint8_t kc[16] = {0xE0,0x9E,0x57,0x65,0x86,0xF5,0xD3,0x8F,0xD2,0xD6,0xE4,0x7C,0x8D,0xE2,0xC7,0x34};
    const uint8_t k[16] = {0x40,0x7C,0x51,0x01,0x7F,0x5C,0x36,0x81,0xB2,0x32,0x52,0x28,0x4C,0x86,0x7A,0x99};
    for (uint32_t i = 8; i + 16 <= n; i++) {
        if (!memcmp(b + i, kc, 16) || !memcmp(b + i, k, 16)) {
            uint64_t before, after = 0;
            memcpy(&before, b + i - 8, 8);
            if (i + 24 <= n) memcpy(&after, b + i + 16, 8);
            for (int j = -32; j < 48; j += 8) {
                uint64_t v = 0; if (i + j + 8 <= n) memcpy(&v, b + i + j, 8);
                printf("   %+3d: %016llx\n", j, (unsigned long long)v);
            }
            printf("%s UUID at %u: before %#llx after %#llx\n", !memcmp(b + i, kc, 16) ? "kernelcache" : "kernel",
                   i, (unsigned long long)before, (unsigned long long)after);
        }
    }
    return 0;
}
