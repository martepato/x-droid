// Find iOS's own 3D command for one Metal render in kernel memory, reading
// only WHOLE leaf entries of the kernel map (mach_vm_region_recurse bounds),
// so vm_map_copyin never clips an entry (kscan.m's partial reads clipped an
// atomic entry and panicked, docs/GPU.md). Run with the user's OK only: a
// wrong read still panics iOS.
//
// 1. Render a W x H clear (default 72 x 40: tan(15deg)/W and /H, which the
//    3D command carries next to each other, are then values no other render
//    has).
// 2. Walk the kernel map's leaf entries; read an entry only if it is
//    readable, every page is resident, and it is at most 16 MiB; each entry
//    is logged (and synced) before it is read.
// 3. Search each for the two floats side by side; save each hit's entry
//    (up to 64 KiB around the hit) to OUTDIR.
//
//   kscan2 OUTDIR [W H [MAXMB [MODE [WORDS]]]]   MODE: plain (default), msaa4
//   (a 4-sample target resolved), mrtu4 (four RGBA32Uint targets): clears
//   only. WORDS: the pattern instead, 32-bit words in hex, comma-separated
//   (e.g. 00270047: PPP_SCREEN of a 72x40 render, for the tiler command)
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
extern kern_return_t task_for_pid(mach_port_t, int, mach_port_t *);
extern kern_return_t mach_vm_region_recurse(vm_map_t, uint64_t *, uint64_t *, natural_t *,
                                            vm_region_recurse_info_t, mach_msg_type_number_t *);
extern kern_return_t mach_vm_read_overwrite(vm_map_t, uint64_t, uint64_t, uint64_t, uint64_t *);
extern kern_return_t mach_vm_allocate(vm_map_t, uint64_t *, uint64_t, int);

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc < 2) { fprintf(stderr, "usage: %s OUTDIR [W H [MAXMB]]\n", argv[0]); return 2; }
        const char *dir = argv[1];
        NSUInteger w = argc > 3 ? (NSUInteger)atoi(argv[2]) : 72;
        NSUInteger h = argc > 3 ? (NSUInteger)atoi(argv[3]) : 40;
        uint64_t maxsz = (argc > 4 ? (uint64_t)atoi(argv[4]) : 16) << 20;
        const char *mode = argc > 5 ? argv[5] : "plain";
        mkdir(dir, 0755);
        setvbuf(stdout, NULL, _IONBF, 0);
        const float fx = (float)(0.267949 / (double)w), fy = (float)(0.267949 / (double)h);
        uint8_t pat[32];
        unsigned patlen = 8;
        memcpy(pat, &fx, 4);
        memcpy(pat + 4, &fy, 4);
        if (argc > 6) {   /* words given */
            patlen = 0;
            for (char *t = strtok(argv[6], ","); t && patlen < sizeof pat; t = strtok(NULL, ",")) {
                uint32_t v = (uint32_t)strtoul(t, NULL, 16);
                memcpy(pat + patlen, &v, 4);
                patlen += 4;
            }
        }
        printf("pattern of %u bytes, first word %08x\n", patlen, *(uint32_t *)pat);

        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (!dev) { printf("no Metal device\n"); return 1; }
        const int mrt = !strcmp(mode, "mrtu4"), ms = !strcmp(mode, "msaa4");
        MTLTextureDescriptor *td = [MTLTextureDescriptor
            texture2DDescriptorWithPixelFormat:mrt ? MTLPixelFormatRGBA32Uint : MTLPixelFormatBGRA8Unorm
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
        for (int k = 1; mrt && k < 4; k++) {
            rp.colorAttachments[k].texture = [dev newTextureWithDescriptor:td];
            rp.colorAttachments[k].loadAction = MTLLoadActionClear;
            rp.colorAttachments[k].storeAction = MTLStoreActionStore;
        }
        if (ms) {
            MTLTextureDescriptor *md = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
            md.textureType = MTLTextureType2DMultisample;
            md.sampleCount = 4;
            md.usage = MTLTextureUsageRenderTarget;
            md.storageMode = MTLStorageModePrivate;
            rp.colorAttachments[0].texture = [dev newTextureWithDescriptor:md];
            rp.colorAttachments[0].resolveTexture = tex;
            rp.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
        }
        printf("mode %s\n", mode);
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        [enc endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        printf("command buffer status %ld\n", (long)cb.status);

        mach_port_t kt = MACH_PORT_NULL;
        if (task_for_pid(mach_task_self(), 0, &kt) || !kt) { printf("no kernel task port\n"); return 1; }
        char path[512];
        snprintf(path, sizeof path, "%s/scan.log", dir);
        FILE *log = fopen(path, "w");
        uint64_t buf = 0;
        if (mach_vm_allocate(mach_task_self(), &buf, maxsz, VM_FLAGS_ANYWHERE)) { printf("no buffer\n"); return 1; }
        uint64_t addr = 0xffffffd000000000ull, scanned = 0, entries = 0, readn = 0;
        natural_t depth = 0;
        int hits = 0;
        while (addr < 0xfffffff000000000ull) {
            uint64_t size = 0;
            vm_region_submap_info_data_64_t info;
            mach_msg_type_number_t cnt = VM_REGION_SUBMAP_INFO_COUNT_64;
            natural_t d = depth;
            const uint64_t want = addr;
            if (mach_vm_region_recurse(kt, &addr, &size, &d, (vm_region_recurse_info_t)&info, &cnt))
                break;
            /* a submap: look into it from where the walk is, not from its
             * start (the call moves addr back to the submap's start) */
            if (info.is_submap) {
                depth = d + 1;
                if (addr < want)
                    addr = want;
                continue;
            }
            if (addr + size <= want) {   /* an entry behind the walk: next one */
                addr = want;
                depth = 0;
                continue;
            }
            entries++;
            const uint64_t pages = size / 0x4000;
            /* tags 129 and 118: reading one gave this process a bus error
             * (device memory, presumably; 2026-11-28) */
            const int ok = pages && size <= maxsz && info.pages_resident == pages &&
                           (info.protection & VM_PROT_READ) && addr < 0xfffffff000000000ull &&
                           info.user_tag != 129 && info.user_tag != 118;
            if (ok) {
                fprintf(log, "read %#llx %#llx tag %u\n", (unsigned long long)addr,
                        (unsigned long long)size, info.user_tag);
                fflush(log);
                fsync(fileno(log));
                uint64_t got = 0;
                if (!mach_vm_read_overwrite(kt, addr, size, buf, &got) && got == size) {
                    readn++;
                    scanned += size;
                    const uint8_t *p = (const uint8_t *)(uintptr_t)buf;
                    int saved = 0;
                    for (uint64_t i = 0; i + patlen <= size; i += 4) {
                        if (memcmp(p + i, pat, patlen))
                            continue;
                        if (!saved) {   /* the whole entry, once */
                            snprintf(path, sizeof path, "%s/entry-%016llx.bin", dir,
                                     (unsigned long long)addr);
                            FILE *f = fopen(path, "wb");
                            if (f) { fwrite(p, 1, size, f); fclose(f); }
                            saved = 1;
                        }
                        printf("hit at %#llx (entry %#llx size %#llx tag %u)\n",
                               (unsigned long long)(addr + i), (unsigned long long)addr,
                               (unsigned long long)size, info.user_tag);
                        hits++;
                    }
                }
            }
            addr += size;
        }
        fclose(log);
        printf("%llu entries, %llu read, %llu MiB, %d hits\n", (unsigned long long)entries,
               (unsigned long long)readn, (unsigned long long)(scanned >> 20), hits);
    }
    return 0;
}
