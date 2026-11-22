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
//   capture OUTDIR [W H] [--draw] [--vbuf] [--load] [--dontcare] [--all] [--fmt rgba8|rgba16f|bgr10a2|r8|...]
//
// No Apple code or data; build with tools/ios-capture/build.sh.

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <stdio.h>
#include <IOKit/IOKitLib.h>
#include <mach/task_policy.h>
#include <sys/resource.h>
#include <string.h>
#include <sys/stat.h>

static const char *kShader =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct V { float4 pos [[position]]; };\n"
    "vertex V vmain(uint vid [[vertex_id]]) {\n"
    "  float2 p[3] = { float2(-0.5, -0.5), float2(0.5, -0.5), float2(0.0, 0.5) };\n"
    "  V o; o.pos = float4(p[vid], 0.0, 1.0); return o; }\n"
    "vertex V vbuf(uint vid [[vertex_id]], const device float2 *p [[buffer(0)]]) {\n"
    "  V o; o.pos = float4(p[vid], 0.0, 1.0); return o; }\n"
    "fragment half4 fmain(V in [[stage_in]]) { return half4(FCOLOR); }\n";
static char g_fcolor[128] = "0.0h, 1.0h, 0.0h, 1.0h";   // --fcolor r,g,b,a

static int g_all = 0;   // --all: also every other readable+writable region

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
        // IOKit (21), IOAccelerator (85), IOSurface (86), IOGPU (100) mappings, readable, < 64 MiB
        int gpu = tag == 21 || tag == 85 || tag == 86 || tag == 100;
        int rw = (info.protection & (VM_PROT_READ | VM_PROT_WRITE)) == (VM_PROT_READ | VM_PROT_WRITE);
        if ((gpu || (g_all && rw)) && (info.protection & VM_PROT_READ) &&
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
            fprintf(stderr, "usage: %s OUTDIR [W H] [--draw] [--load] [--dontcare]\n", argv[0]);
            return 2;
        }
        const char *dir = argv[1];
        NSUInteger w = 64, h = 64;
        BOOL draw = NO, vbuf = NO, load = NO, dontcare = NO;
        MTLPixelFormat fmt = MTLPixelFormatBGRA8Unorm;   // --fmt NAME: the render target's format
        NSUInteger bpp = 4;
        int pos = 0;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--fmt") && i + 1 < argc) {
                const char *f = argv[++i];
                if (!strcmp(f, "rgba8")) fmt = MTLPixelFormatRGBA8Unorm;
                else if (!strcmp(f, "bgra8")) fmt = MTLPixelFormatBGRA8Unorm;
                else if (!strcmp(f, "rgba16f")) { fmt = MTLPixelFormatRGBA16Float; bpp = 8; }
                else if (!strcmp(f, "bgr10a2")) fmt = MTLPixelFormatBGR10A2Unorm;
                else if (!strcmp(f, "rgb10a2")) fmt = MTLPixelFormatRGB10A2Unorm;
                else if (!strcmp(f, "r8")) { fmt = MTLPixelFormatR8Unorm; bpp = 1; }
                else if (!strcmp(f, "rg16f")) fmt = MTLPixelFormatRG16Float;
                else if (!strcmp(f, "r32f")) fmt = MTLPixelFormatR32Float;
                else { fprintf(stderr, "unknown format %s\n", f); return 1; }
            } else if (!strcmp(argv[i], "--fcolor") && i + 1 < argc) {
                float c[4] = {0};
                sscanf(argv[++i], "%f,%f,%f,%f", &c[0], &c[1], &c[2], &c[3]);
                snprintf(g_fcolor, sizeof g_fcolor, "%.6fh, %.6fh, %.6fh, %.6fh", c[0], c[1], c[2], c[3]);
            } else if (!strcmp(argv[i], "--draw"))
                draw = YES;
            else if (!strcmp(argv[i], "--vbuf"))       // draw from a vertex buffer (vbuf, buffer 0)
                draw = vbuf = YES;
            else if (!strcmp(argv[i], "--load"))       // loadAction Load instead of Clear
                load = YES;
            else if (!strcmp(argv[i], "--all"))        // dump every read/write region too
                g_all = 1;
            else if (!strcmp(argv[i], "--dontcare"))   // storeAction DontCare instead of Store
                dontcare = YES;
            else if (pos++ == 0)
                w = (NSUInteger)atoi(argv[i]);
            else
                h = (NSUInteger)atoi(argv[i]);
        }
        mkdir(dir, 0755);

        // A process started by a daemon (SSH) runs with a background task
        // role, and IOGPU refuses GPU connections to GPU-denied tasks
        // (kIOReturnNotPermitted): ask for a foreground role first.
        {
            task_category_policy_data_t cur = {0};
            mach_msg_type_number_t cnt = TASK_CATEGORY_POLICY_COUNT;
            boolean_t def = 0;
            task_policy_get(mach_task_self(), TASK_CATEGORY_POLICY, (task_policy_t)&cur, &cnt, &def);
            printf("task role before: %d (default %d)\n", cur.role, def);
            setpriority(PRIO_DARWIN_PROCESS, 0, 0);
            task_category_policy_data_t fg = {TASK_FOREGROUND_APPLICATION};
            kern_return_t kr = task_policy_set(mach_task_self(), TASK_CATEGORY_POLICY,
                                               (task_policy_t)&fg, TASK_CATEGORY_POLICY_COUNT);
            printf("task_policy_set(foreground) = %#x\n", kr);
        }
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (!dev) {
            fprintf(stderr, "no Metal device\n");
            const char *names[] = {"IOGPU", "IOAccelerator", "AGXAccelerator", "AGXAcceleratorG10P"};
            for (int i = 0; i < 4; i++) {
                io_service_t svc = IOServiceGetMatchingService(0, IOServiceMatching(names[i]));
                fprintf(stderr, "  %s: service %#x", names[i], svc);
                if (svc) {
                    for (uint32_t t = 0; t < 4; t++) {
                        io_connect_t c = 0;
                        kern_return_t kr = IOServiceOpen(svc, mach_task_self(), t, &c);
                        fprintf(stderr, " open(type %u) = %#x", t, kr);
                        if (c)
                            IOServiceClose(c);
                    }
                }
                fprintf(stderr, "\n");
            }
            return 1;
        }
        printf("device: %s\n", dev.name.UTF8String);
        MTLTextureDescriptor *td =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt
                                                               width:w height:h mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget;
        td.storageMode = MTLStorageModeShared;
        id<MTLTexture> tex = [dev newTextureWithDescriptor:td];
        if ([tex respondsToSelector:@selector(gpuResourceID)])
            printf("texture created\n");

        id<MTLRenderPipelineState> pso = nil;
        if (draw) {
            NSError *err = nil;
            NSString *src = [@(kShader) stringByReplacingOccurrencesOfString:@"FCOLOR"
                                                                   withString:@(g_fcolor)];
            id<MTLLibrary> lib = [dev newLibraryWithSource:src options:nil error:&err];
            if (!lib) {
                fprintf(stderr, "compile: %s\n", err.description.UTF8String);
                return 1;
            }
            MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
            pd.vertexFunction = [lib newFunctionWithName:vbuf ? @"vbuf" : @"vmain"];
            pd.fragmentFunction = [lib newFunctionWithName:@"fmain"];
            pd.colorAttachments[0].pixelFormat = fmt;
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
        rp.colorAttachments[0].loadAction = load ? MTLLoadActionLoad : MTLLoadActionClear;
        rp.colorAttachments[0].storeAction = dontcare ? MTLStoreActionDontCare : MTLStoreActionStore;
        rp.colorAttachments[0].clearColor = MTLClearColorMake(0.25, 0.5, 0.75, 1.0);
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        if (draw) {
            [enc setRenderPipelineState:pso];
            if (vbuf) {
                // the capture shader's triangle, then a marker tail to find the buffer
                static const float v[16] = { -0.5f, -0.5f, 0.5f, -0.5f, 0.0f, 0.5f,
                                             1234.5f, 2345.5f, 3456.5f, 4567.5f };
                id<MTLBuffer> vb = [dev newBufferWithBytes:v length:sizeof v
                                                   options:MTLResourceStorageModeShared];
                printf("vertex buffer: gpuAddress 0x%llx cpu %p\n",
                       (unsigned long long)vb.gpuAddress, vb.contents);
                [enc setVertexBuffer:vb offset:0 atIndex:0];
            }
            [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        }
        [enc endEncoding];
        {   // the encoded command buffer, before the driver submits it
            char pre[512], path[512];
            snprintf(pre, sizeof pre, "%s/pre", dir);
            mkdir(pre, 0755);
            snprintf(path, sizeof path, "%s/regions.txt", pre);
            FILE *index = fopen(path, "w");
            if (index) {
                fprintf(index, "W %lu H %lu draw %d\n", (unsigned long)w, (unsigned long)h, draw);
                printf("pre-commit: dumped %d regions\n", dump_regions(pre, index));
                fclose(index);
            }
        }
        [cb commit];
        [cb waitUntilCompleted];
        printf("command buffer status %ld, error %s\n", (long)cb.status,
               cb.error ? cb.error.description.UTF8String : "none");

        uint32_t px[4] = {0};
        [tex getBytes:px bytesPerRow:w * bpp fromRegion:MTLRegionMake2D(0, 0, 16 / bpp, 1) mipmapLevel:0];
        printf("pixel[0..3] = %08x %08x %08x %08x\n", px[0], px[1], px[2], px[3]);
        if (draw) {
            uint32_t c[2] = {0};
            [tex getBytes:c bytesPerRow:w * bpp fromRegion:MTLRegionMake2D(w / 2, h / 2, 1, 1)
                mipmapLevel:0];
            printf("pixel[centre] = %08x %08x\n", c[0], c[1]);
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
