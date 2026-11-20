// Find iOS's firmware 3D command for a Metal clear in kernel memory.
//
// 1. Encode and run a render pass clearing a W x H texture (as capture.m).
// 2. Find this process's render record (16 KiB page starting with
//    {0x10000, 0x800, 4}; record = page + 0x18) and take its background
//    program pair at record +0x508 (16 bytes: {counts, USC offset}).
// 3. Walk the kernel map (task_for_pid(0), palera1n) and read ONLY regions
//    whose pages are all resident (ordinary wired memory; device mappings
//    have no resident vm pages), searching for that 16-byte pair. Every
//    region is logged before it is read. Each hit is saved with 0x2000 bytes
//    before and after to OUTDIR/hit-<kaddr>.bin.
//
// Never reads an address outside such a region: reading an unmapped kernel
// address panics iOS 16.
//
//   kscan OUTDIR [W H]

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

extern kern_return_t task_for_pid(mach_port_t, int, mach_port_t *);
extern kern_return_t mach_vm_region(vm_map_t, uint64_t *, uint64_t *, vm_region_flavor_t,
                                    vm_region_info_t, mach_msg_type_number_t *, mach_port_t *);
extern kern_return_t mach_vm_read_overwrite(vm_map_t, uint64_t, uint64_t, uint64_t, uint64_t *);

static int find_record(uint8_t pair[16]) {
    static const uint32_t hdr[3] = {0x10000, 0x800, 4};
    vm_address_t addr = 0;
    for (;;) {
        vm_size_t size = 0;
        natural_t depth = 1;
        vm_region_submap_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
        if (vm_region_recurse_64(mach_task_self(), &addr, &size, &depth,
                                 (vm_region_recurse_info_t)&info, &count))
            return -1;
        if (info.is_submap) { depth++; continue; }
        if (info.user_tag == 100 && (info.protection & VM_PROT_READ)) {
            for (vm_size_t off = 0; off < size; off += 0x4000) {
                const uint8_t *p = (const uint8_t *)(uintptr_t)(addr + off);
                if (!memcmp(p, hdr, 12)) {
                    memcpy(pair, p + 0x18 + 0x508, 16);
                    printf("record at %#lx\n", (unsigned long)(addr + off + 0x18));
                    return 0;
                }
            }
        }
        addr += size;
    }
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc < 2) { fprintf(stderr, "usage: %s OUTDIR [W H]\n", argv[0]); return 2; }
        const char *dir = argv[1];
        NSUInteger w = argc > 3 ? (NSUInteger)atoi(argv[2]) : 64;
        NSUInteger h = argc > 3 ? (NSUInteger)atoi(argv[3]) : 64;
        mkdir(dir, 0755);
        setvbuf(stdout, NULL, _IONBF, 0);

        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (!dev) { printf("no Metal device\n"); return 1; }
        MTLTextureDescriptor *td =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                               width:w height:h mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget;
        td.storageMode = MTLStorageModeShared;
        id<MTLTexture> tex = [dev newTextureWithDescriptor:td];
        id<MTLCommandQueue> q = [dev newCommandQueue];
        id<MTLCommandBuffer> cb = [q commandBuffer];
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = tex;
        rp.colorAttachments[0].loadAction = MTLLoadActionClear;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        rp.colorAttachments[0].clearColor = MTLClearColorMake(0.25, 0.5, 0.75, 1.0);
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        [enc endEncoding];

        uint8_t pair[16];
        if (find_record(pair)) { printf("render record not found\n"); return 1; }
        uint64_t a, b;
        memcpy(&a, pair, 8); memcpy(&b, pair + 8, 8);
        printf("background pair %#llx %#llx\n", (unsigned long long)a, (unsigned long long)b);
        if (!a || !b) { printf("empty pair\n"); return 1; }

        [cb commit];
        [cb waitUntilCompleted];
        printf("command buffer status %ld\n", (long)cb.status);

        mach_port_t kt = MACH_PORT_NULL;
        if (task_for_pid(mach_task_self(), 0, &kt) || !kt) { printf("no kernel task port\n"); return 1; }
        char path[512];
        snprintf(path, sizeof path, "%s/scan.log", dir);
        FILE *log = fopen(path, "w");
        static uint8_t buf[0x100000];
        uint64_t addr = 0xffffffe000000000ull, size = 0, scanned = 0;
        int hits = 0;
        for (int n = 0; n < 20000; n++) {
            vm_region_extended_info_data_t info;
            mach_msg_type_number_t cnt = VM_REGION_EXTENDED_INFO_COUNT;
            mach_port_t obj;
            if (mach_vm_region(kt, &addr, &size, VM_REGION_EXTENDED_INFO, (vm_region_info_t)&info,
                               &cnt, &obj))
                break;
            if (addr >= 0xfffffff000000000ull)
                break;
            uint64_t pages = size / 0x4000;
            int full = pages && info.pages_resident == pages && (info.protection & VM_PROT_READ);
            fprintf(log, "%#llx %#llx tag %u res %u/%llu %s\n", (unsigned long long)addr,
                    (unsigned long long)size, info.user_tag, info.pages_resident,
                    (unsigned long long)pages, full ? "scan" : "skip");
            fflush(log);
            if (full && size <= (256ull << 20)) {
                for (uint64_t off = 0; off < size; off += sizeof buf) {
                    uint64_t len = size - off < sizeof buf ? size - off : sizeof buf, got = 0;
                    if (mach_vm_read_overwrite(kt, addr + off, len, (uint64_t)buf, &got) || got != len)
                        break;
                    scanned += len;
                    for (uint64_t i = 0; i + 16 <= len; i += 8) {
                        if (memcmp(buf + i, pair, 16))
                            continue;
                        uint64_t hit = addr + off + i;
                        uint64_t lo = hit - 0x2000 < addr ? addr : hit - 0x2000;
                        uint64_t hi = hit + 0x2000 > addr + size ? addr + size : hit + 0x2000;
                        static uint8_t ctx[0x4000];
                        uint64_t g = 0;
                        if (!mach_vm_read_overwrite(kt, lo, hi - lo, (uint64_t)ctx, &g)) {
                            snprintf(path, sizeof path, "%s/hit-%016llx-from-%016llx.bin", dir,
                                     (unsigned long long)hit, (unsigned long long)lo);
                            FILE *f = fopen(path, "wb");
                            if (f) { fwrite(ctx, 1, g, f); fclose(f); }
                        }
                        printf("hit at %#llx (region %#llx tag %u)\n", (unsigned long long)hit,
                               (unsigned long long)addr, info.user_tag);
                        hits++;
                    }
                }
            }
            addr += size;
        }
        fclose(log);
        printf("scanned %llu MiB, %d hits\n", (unsigned long long)(scanned >> 20), hits);
    }
    return 0;
}
