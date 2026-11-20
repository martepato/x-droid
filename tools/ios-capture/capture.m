// Capture what iOS's Metal driver hands the GPU kernel driver for one render
// pass, on a jailbroken iPhone (palera1n -l; see docs/GPU.md).
//
// Encodes a render pass that clears a W x H BGRA8 texture to a known colour
// (optionally drawing one triangle), commits it, waits for completion, then
// dumps this process's IOKit-shared memory regions (the command buffers the
// driver wrote: AGXRenderCommandRec and its streams) to OUTDIR as
// region-<address>-tag<N>.bin plus an index. Offline, scripts/host/
// ios-capture-scan.py finds the render record by its markers (tan(60)/W,
// the clear colour, the texture's GPU address).
//
//   capture OUTDIR [W H] [--draw]
//
// No Apple code or data; build with tools/ios-capture/build.sh.

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static const char *kShader =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct V { float4 pos [[position]]; };\n"
    "vertex V vmain(uint vid [[vertex_id]]) {\n"
    "  float2 p[3] = { float2(-0.5, -0.5), float2(0.5, -0.5), float2(0.0, 0.5) };\n"
    "  V o; o.pos = float4(p[vid], 0.0, 1.0); return o; }\n"
    "fragment half4 fmain(V in [[stage_in]]) { return half4(0.0h, 1.0h, 0.0h, 1.0h); }\n";

static int dump_regions(const char *dir, FILE *index) {
    vm_address_t addr = 0;
    int n = 0;
    for (;;) {
        vm_size_t size = 0;
        natural_t depth = 1;
        vm_region_submap_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
        kern_return_t kr = vm_region_recurse_64(mach_task_self(), &addr, &size, &depth,
                                                (vm_region_recurse_info_t)&info, &count);
        if (kr != KERN_SUCCESS)
            break;
        if (info.is_submap) {
            depth++;
            continue;
        }
        unsigned tag = info.user_tag;
        fprintf(index, "%016llx %10llx tag %3u prot %d/%d share %d\n", (unsigned long long)addr,
                (unsigned long long)size, tag, info.protection, info.max_protection,
                info.share_mode);
        // IOKit (21), IOAccelerator (85), IOSurface (86) mappings, readable, < 64 MiB
        if ((tag == 21 || tag == 85 || tag == 86) && (info.protection & VM_PROT_READ) &&
            size <= (64ull << 20)) {
            char path[512];
            snprintf(path, sizeof path, "%s/region-%016llx-tag%u.bin", dir,
                     (unsigned long long)addr, tag);
            FILE *f = fopen(path, "wb");
            if (f) {
                fwrite((const void *)(uintptr_t)addr, 1, (size_t)size, f);
                fclose(f);
                n++;
            }
        }
        addr += size;
    }
    return n;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc < 2) {
            fprintf(stderr, "usage: %s OUTDIR [W H] [--draw]\n", argv[0]);
            return 2;
        }
        const char *dir = argv[1];
        NSUInteger w = argc > 3 ? (NSUInteger)atoi(argv[2]) : 64;
        NSUInteger h = argc > 3 ? (NSUInteger)atoi(argv[3]) : 64;
        BOOL draw = argc > 4 && !strcmp(argv[4], "--draw");
        mkdir(dir, 0755);

        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (!dev) {
            fprintf(stderr, "no Metal device\n");
            return 1;
        }
        printf("device: %s\n", dev.name.UTF8String);
        MTLTextureDescriptor *td =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                               width:w height:h mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget;
        td.storageMode = MTLStorageModeShared;
        id<MTLTexture> tex = [dev newTextureWithDescriptor:td];
        if ([tex respondsToSelector:@selector(gpuResourceID)])
            printf("texture created\n");

        id<MTLRenderPipelineState> pso = nil;
        if (draw) {
            NSError *err = nil;
            id<MTLLibrary> lib = [dev newLibraryWithSource:@(kShader) options:nil error:&err];
            if (!lib) {
                fprintf(stderr, "compile: %s\n", err.description.UTF8String);
                return 1;
            }
            MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
            pd.vertexFunction = [lib newFunctionWithName:@"vmain"];
            pd.fragmentFunction = [lib newFunctionWithName:@"fmain"];
            pd.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
            pso = [dev newRenderPipelineStateWithDescriptor:pd error:&err];
            if (!pso) {
                fprintf(stderr, "pipeline: %s\n", err.description.UTF8String);
                return 1;
            }
        }

        id<MTLCommandQueue> q = [dev newCommandQueue];
        id<MTLCommandBuffer> cb = [q commandBuffer];
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = tex;
        rp.colorAttachments[0].loadAction = MTLLoadActionClear;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        rp.colorAttachments[0].clearColor = MTLClearColorMake(0.25, 0.5, 0.75, 1.0);
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        if (draw) {
            [enc setRenderPipelineState:pso];
            [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        }
        [enc endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        printf("command buffer status %ld, error %s\n", (long)cb.status,
               cb.error ? cb.error.description.UTF8String : "none");

        uint32_t px[4] = {0};
        [tex getBytes:px bytesPerRow:w * 4 fromRegion:MTLRegionMake2D(0, 0, 4, 1) mipmapLevel:0];
        printf("pixel[0..3] = %08x %08x %08x %08x\n", px[0], px[1], px[2], px[3]);
        if (draw) {
            uint32_t c;
            [tex getBytes:&c bytesPerRow:w * 4 fromRegion:MTLRegionMake2D(w / 2, h / 2, 1, 1)
                mipmapLevel:0];
            printf("pixel[centre] = %08x\n", c);
        }

        char path[512];
        snprintf(path, sizeof path, "%s/regions.txt", dir);
        FILE *index = fopen(path, "w");
        if (!index) {
            perror(path);
            return 1;
        }
        fprintf(index, "W %lu H %lu draw %d\n", (unsigned long)w, (unsigned long)h, draw);
        int n = dump_regions(dir, index);
        fclose(index);
        printf("dumped %d regions to %s\n", n, dir);
    }
    return 0;
}
