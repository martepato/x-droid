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
//   capture OUTDIR [W H] [--draw] [--vbuf] [--vary] [--tex] [--load] [--dontcare] [--all] [--fmt rgba8|rgba16f|bgr10a2|r8|...]
//           [--cube nearest|linear|trilinear] [--face 0-5]
//           [--depth d32|d16|d32s8] [--depth-load] [--depth-dontcare] [--depth-clear Z]
//           [--depth-pattern SCALE] [--stencil-half] [--stencil-test]
//           [--fragdepth Z] [--vis] [--vstex] [--mrt | --mrt4 | --mrtu4 | --mrtf2 | --mrt8]
//           [--msaa N] [--stencil-sep] [--instanced] [--restart] [--aniso N]
//           [--texfmt astc4|etc2|eac]
//
// --depth attaches a depth texture (private storage): cleared to Z
// (default 0.5) or loaded (--depth-load), stored or not (--depth-dontcare);
// with --draw the triangle (at depth 0.25) is depth-tested (less) and
// written. The depth texture's first values are copied to a buffer and
// printed after the pass. --depth-pattern SCALE: instead of the triangle a
// full-screen draw writes every pixel's index times SCALE as its depth
// (depth test always), so the captured depth memory shows where each pixel
// is stored. --stencil-half (d32s8): the stencil is cleared to 0x5a, and a
// quad over the left half replaces it with 0xa5. --stencil-test (d32s8):
// the triangle is drawn with stencil compare equal to 0x5a, then
// increment-wrap on pass, invert on depth fail, replace on stencil fail.
//
// --fragdepth Z: the triangle's fragment function also writes depth Z
// ([[depth(any)]]), for the state iOS sets for such pipelines; with
// --depth d32 the triangle (interpolated depth 0.25) is tested less against
// the clear (0.5), so Z above the clear must leave the pixel and the depth
// as they were.
//
// --vis: the visibility test (occlusion queries) through a 64-byte buffer
// filled with 0xa5: Boolean at offset 8 (the triangle), Counting at 16 (the
// same triangle), Counting at 24 (a triangle outside the target), Disabled
// (the triangle again); the buffer is printed after the pass.
//
// --vstex: --tex's texture and sampler bound to the vertex stage instead
// (setVertexTexture): the vertex function samples them at level 0 and
// passes the colour on, for the vertex stage's texture state loads.
//
// --fmt with an integer format (rgba8ui, rgba16ui, rgba32ui, rg32ui,
// r32ui, rgba32si, r32si) draws with a fragment function returning
// uint4(1, 2, 3, 4) (int4(-1, 2, -3, 4) for the signed ones).
//
// --mrt: four colour attachments, RGBA8Unorm, RGBA32Uint, RGBA16Float and
// R32Float, written by one fragment function ([[color(0..3)]]); --mrt4:
// four RGBA8Unorm. Each attachment's centre pixel is printed.
//
// --mrtu4: four RGBA32Uint (64 bytes per pixel); --mrtf2: two RGBA32Float;
// --mrt8: eight RGBA8Unorm.
//
// --msaa N: the target drawn as an N-sample texture, resolved into the
// single-sample one (storeAction MultisampleResolve); with --depth the
// depth texture is N-sample too.
//
// --stencil-sep (with --depth d32): a separate Stencil8 texture, the
// triangle drawn with stencil replace (reference 0xa5).
// --instanced: five instances from base instance 2, each moved by its
// instance id. --restart: an indexed triangle strip with a restart index
// (16-bit 0xffff) in the middle.
// --aniso N (with --tex): the sampler's maxAnisotropy. --texfmt (with
// --tex): the 4x4 texture as one ASTC 4x4 / ETC2 RGB8 / EAC R11 block.
//
// --cube draws dEQP's cube-map quad (one face, GL's face order, 64x64 RGBA8
// with every level, each face and level a solid colour) with nearest or
// linear minification, mip nearest (trilinear: mip linear), magnification
// nearest, and writes the whole target to OUTDIR/pixels.bin.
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
    "  V o; o.pos = float4(p[vid], 0.25, 1.0); return o; }\n"
    "vertex V vbuf(uint vid [[vertex_id]], const device float2 *p [[buffer(0)]]) {\n"
    "  V o; o.pos = float4(p[vid], 0.0, 1.0); return o; }\n"
    "fragment half4 fmain(V in [[stage_in]]) { return half4(FCOLOR); }\n"
    // integer targets, several targets
    "fragment uint4 fmainu(V in [[stage_in]]) { return uint4(1, 2, 3, 4); }\n"
    "fragment int4 fmaini(V in [[stage_in]]) { return int4(-1, 2, -3, 4); }\n"
    "struct MO { float4 c0 [[color(0)]]; uint4 c1 [[color(1)]]; half4 c2 [[color(2)]];\n"
    "            float c3 [[color(3)]]; };\n"
    "fragment MO fmrt(V in [[stage_in]]) { MO o; o.c0 = float4(0.0, 1.0, 0.0, 1.0);\n"
    "  o.c1 = uint4(1, 2, 3, 4); o.c2 = half4(0.5h, 0.25h, 2.0h, 1.0h); o.c3 = 1.5; return o; }\n"
    "struct M4 { float4 c0 [[color(0)]]; float4 c1 [[color(1)]]; float4 c2 [[color(2)]];\n"
    "            float4 c3 [[color(3)]]; };\n"
    "fragment M4 fmrt4(V in [[stage_in]]) { M4 o; o.c0 = float4(1, 0, 0, 1); o.c1 = float4(0, 1, 0, 1);\n"
    "  o.c2 = float4(0, 0, 1, 1); o.c3 = float4(1, 1, 0, 1); return o; }\n"
    "struct MU { uint4 c0 [[color(0)]]; uint4 c1 [[color(1)]]; uint4 c2 [[color(2)]]; uint4 c3 [[color(3)]]; };\n"
    "fragment MU fmrtu4(V in [[stage_in]]) { MU o; o.c0 = uint4(1, 2, 3, 4); o.c1 = uint4(5, 6, 7, 8);\n"
    "  o.c2 = uint4(9, 10, 11, 12); o.c3 = uint4(13, 14, 15, 16); return o; }\n"
    "struct MF { float4 c0 [[color(0)]]; float4 c1 [[color(1)]]; };\n"
    "fragment MF fmrtf2(V in [[stage_in]]) { MF o; o.c0 = float4(0.5, 1.5, 2.5, 3.5); o.c1 = float4(-1, -2, -3, -4); return o; }\n"
    "struct M8 { float4 c0 [[color(0)]]; float4 c1 [[color(1)]]; float4 c2 [[color(2)]]; float4 c3 [[color(3)]];\n"
    "            float4 c4 [[color(4)]]; float4 c5 [[color(5)]]; float4 c6 [[color(6)]]; float4 c7 [[color(7)]]; };\n"
    "fragment M8 fmrt8(V in [[stage_in]]) { M8 o; o.c0 = float4(1, 0, 0, 1); o.c1 = float4(0, 1, 0, 1);\n"
    "  o.c2 = float4(0, 0, 1, 1); o.c3 = float4(1, 1, 0, 1); o.c4 = float4(1, 0, 1, 1); o.c5 = float4(0, 1, 1, 1);\n"
    "  o.c6 = float4(1, 1, 1, 1); o.c7 = float4(0.5, 0.5, 0.5, 1); return o; }\n"
    // --instanced: each instance moved right by 0.1 per instance id
    "vertex V vinst(uint vid [[vertex_id]], uint iid [[instance_id]]) {\n"
    "  float2 p[3] = { float2(-0.5, -0.5), float2(0.5, -0.5), float2(0.0, 0.5) };\n"
    "  V o; o.pos = float4(p[vid] * 0.3 + float2(0.1 * float(iid) - 0.6, 0.0), 0.25, 1.0); return o; }\n"
    // --fragdepth: the colour and a depth from buffer 0
    "struct DO { half4 c [[color(0)]]; float d [[depth(any)]]; };\n"
    "fragment DO fdep(V in [[stage_in]], constant float &z [[buffer(0)]]) {\n"
    "  DO o; o.c = half4(FCOLOR); o.d = z; return o; }\n"
    // --vary: per-vertex colour (x, y, r, g, b, a per vertex in buffer 0)
    "struct VIn { packed_float2 pos; packed_float4 col; };\n"
    "struct VC { float4 pos [[position]]; float4 col; };\n"
    "vertex VC vcol(uint vid [[vertex_id]], const device VIn *v [[buffer(0)]]) {\n"
    "  VC o; o.pos = float4(v[vid].pos, 0.0, 1.0); o.col = v[vid].col; return o; }\n"
    "fragment half4 fcol(VC in [[stage_in]]) { return half4(in.col); }\n"
    // --tex: a 4x4 texture sampled through a uv varying (x, y, u, v per vertex)
    "struct VT { float4 pos [[position]]; float2 uv; };\n"
    "vertex VT vtex(uint vid [[vertex_id]], const device float4 *v [[buffer(0)]]) {\n"
    "  VT o; o.pos = float4(v[vid].xy, 0.0, 1.0); o.uv = v[vid].zw; return o; }\n"
    // --vstex: the vertex stage samples (level 0), the colour goes on as a varying
    "vertex VC vstex(uint vid [[vertex_id]], const device float4 *v [[buffer(0)]],\n"
    "                texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {\n"
    "  VC o; o.pos = float4(v[vid].xy, 0.0, 1.0); o.col = t.sample(s, v[vid].zw, level(0)); return o; }\n"
    "fragment half4 ftex(VT in [[stage_in]], texture2d<half> t [[texture(0)]],\n"
    "                    sampler s [[sampler(0)]]) { return t.sample(s, in.uv); }\n"
    // --depth-pattern: every pixel's index (y * w + x) * scale as its depth
    "vertex V vfull(uint vid [[vertex_id]]) {\n"
    "  float2 p[3] = { float2(-1.0, -1.0), float2(3.0, -1.0), float2(-1.0, 3.0) };\n"
    "  V o; o.pos = float4(p[vid], 0.5, 1.0); return o; }\n"
    "struct PO { half4 c [[color(0)]]; float d [[depth(any)]]; };\n"
    "fragment PO fpat(V in [[stage_in]], constant float2 &ws [[buffer(0)]]) {\n"
    "  uint x = uint(in.pos.x), y = uint(in.pos.y);\n"
    "  PO o; o.c = half4(0.0h, 0.0h, 1.0h, 1.0h); o.d = float(y * uint(ws.x) + x) * ws.y; return o; }\n"
    // --stencil-half: a quad over the left half
    "vertex V vhalf(uint vid [[vertex_id]]) {\n"
    "  float2 p[6] = { float2(-1.0, -1.0), float2(0.0, -1.0), float2(0.0, 1.0),\n"
    "                  float2(-1.0, -1.0), float2(0.0, 1.0), float2(-1.0, 1.0) };\n"
    "  V o; o.pos = float4(p[vid], 0.5, 1.0); return o; }\n"
    // --cube: a cube map sampled through a direction varying (x, y, dx, dy, dz per vertex)
    "struct VQ { float4 pos [[position]]; float3 d; };\n"
    "vertex VQ vcube(uint vid [[vertex_id]], const device float *v [[buffer(0)]]) {\n"
    "  VQ o; o.pos = float4(v[5 * vid], v[5 * vid + 1], 0.0, 1.0);\n"
    "  o.d = float3(v[5 * vid + 2], v[5 * vid + 3], v[5 * vid + 4]); return o; }\n"
    "fragment half4 fcube(VQ in [[stage_in]], texturecube<half> t [[texture(0)]],\n"
    "                     sampler s [[sampler(0)]]) { return t.sample(s, in.d); }\n";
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
        BOOL draw = NO, vbuf = NO, vary = NO, vtex = NO, load = NO, dontcare = NO;
        int cube = 0, cubeface = 4;   // --cube nearest|linear|trilinear (1-3), --face 0-5
        MTLPixelFormat dfmt = MTLPixelFormatInvalid;   // --depth
        BOOL dload = NO, ddontcare = NO, shalf = NO, stest = NO;
        double dclear = 0.5, dscale = 0;
        float fragz = -1;   // --fragdepth Z (-1: off)
        BOOL vis = NO;      // --vis
        BOOL vstex = NO;    // --vstex
        int fint = 0;       // --fmt: 1 uint, 2 sint target
        int mrt = 0;        // --mrt 1 (mixed), --mrt4 2
        NSUInteger msaa = 0;   // --msaa N
        BOOL ssep = NO, inst = NO, restart = NO;   // --stencil-sep, --instanced, --restart
        NSUInteger aniso = 0;  // --aniso N
        const char *texfmt = NULL;   // --texfmt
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
                else if (!strcmp(f, "b5g6r5")) { fmt = MTLPixelFormatB5G6R5Unorm; bpp = 2; }
                else if (!strcmp(f, "abgr4")) { fmt = MTLPixelFormatABGR4Unorm; bpp = 2; }
                else if (!strcmp(f, "a1bgr5")) { fmt = MTLPixelFormatA1BGR5Unorm; bpp = 2; }
                else if (!strcmp(f, "bgr5a1")) { fmt = MTLPixelFormatBGR5A1Unorm; bpp = 2; }
                else if (!strcmp(f, "rgba8ui")) { fmt = MTLPixelFormatRGBA8Uint; fint = 1; }
                else if (!strcmp(f, "rgba16ui")) { fmt = MTLPixelFormatRGBA16Uint; bpp = 8; fint = 1; }
                else if (!strcmp(f, "rgba32ui")) { fmt = MTLPixelFormatRGBA32Uint; bpp = 16; fint = 1; }
                else if (!strcmp(f, "rg32ui")) { fmt = MTLPixelFormatRG32Uint; bpp = 8; fint = 1; }
                else if (!strcmp(f, "r32ui")) { fmt = MTLPixelFormatR32Uint; fint = 1; }
                else if (!strcmp(f, "rgba32si")) { fmt = MTLPixelFormatRGBA32Sint; bpp = 16; fint = 2; }
                else if (!strcmp(f, "r32si")) { fmt = MTLPixelFormatR32Sint; fint = 2; }
                else if (!strcmp(f, "rgba32f")) { fmt = MTLPixelFormatRGBA32Float; bpp = 16; }
                else { fprintf(stderr, "unknown format %s\n", f); return 1; }
            } else if (!strcmp(argv[i], "--fcolor") && i + 1 < argc) {
                float c[4] = {0};
                sscanf(argv[++i], "%f,%f,%f,%f", &c[0], &c[1], &c[2], &c[3]);
                snprintf(g_fcolor, sizeof g_fcolor, "%.6fh, %.6fh, %.6fh, %.6fh", c[0], c[1], c[2], c[3]);
            } else if (!strcmp(argv[i], "--depth") && i + 1 < argc) {
                const char *f = argv[++i];
                if (!strcmp(f, "d32")) dfmt = MTLPixelFormatDepth32Float;
                else if (!strcmp(f, "d16")) dfmt = MTLPixelFormatDepth16Unorm;
                else if (!strcmp(f, "d32s8")) dfmt = MTLPixelFormatDepth32Float_Stencil8;
                else { fprintf(stderr, "unknown depth format %s\n", f); return 1; }
            } else if (!strcmp(argv[i], "--depth-load"))
                dload = YES;
            else if (!strcmp(argv[i], "--depth-dontcare"))
                ddontcare = YES;
            else if (!strcmp(argv[i], "--depth-clear") && i + 1 < argc)
                dclear = atof(argv[++i]);
            else if (!strcmp(argv[i], "--depth-pattern") && i + 1 < argc) {
                dscale = atof(argv[++i]);
                draw = YES;
            } else if (!strcmp(argv[i], "--stencil-half"))
                shalf = draw = YES;
            else if (!strcmp(argv[i], "--stencil-test"))
                stest = draw = YES;
            else if (!strcmp(argv[i], "--draw"))
                draw = YES;
            else if (!strcmp(argv[i], "--fragdepth") && i + 1 < argc) {
                fragz = atof(argv[++i]);
                draw = YES;
            } else if (!strcmp(argv[i], "--vis"))   // visibility results (vbuf's pipeline)
                vis = vbuf = draw = YES;
            else if (!strcmp(argv[i], "--vbuf"))       // draw from a vertex buffer (vbuf, buffer 0)
                draw = vbuf = YES;
            else if (!strcmp(argv[i], "--vary"))       // per-vertex colour varying (vcol/fcol)
                draw = vary = YES;
            else if (!strcmp(argv[i], "--tex"))        // texture through a uv varying (vtex/ftex)
                draw = vtex = YES;
            else if (!strcmp(argv[i], "--mrt"))
                mrt = 1, draw = YES;
            else if (!strcmp(argv[i], "--mrt4"))
                mrt = 2, draw = YES;
            else if (!strcmp(argv[i], "--mrtu4"))
                mrt = 3, draw = YES;
            else if (!strcmp(argv[i], "--mrtf2"))
                mrt = 4, draw = YES;
            else if (!strcmp(argv[i], "--mrt8"))
                mrt = 5, draw = YES;
            else if (!strcmp(argv[i], "--stencil-sep"))
                ssep = draw = YES;
            else if (!strcmp(argv[i], "--instanced"))
                inst = draw = YES;
            else if (!strcmp(argv[i], "--restart"))
                restart = draw = YES;
            else if (!strcmp(argv[i], "--aniso") && i + 1 < argc)
                aniso = (NSUInteger)atoi(argv[++i]);
            else if (!strcmp(argv[i], "--texfmt") && i + 1 < argc)
                texfmt = argv[++i];
            else if (!strcmp(argv[i], "--msaa") && i + 1 < argc) {
                msaa = (NSUInteger)atoi(argv[++i]);
                draw = YES;
            } else if (!strcmp(argv[i], "--vstex"))      // the texture in the vertex stage (vstex/fcol)
                draw = vtex = vstex = YES;
            else if (!strcmp(argv[i], "--cube") && i + 1 < argc) {   // cube map (vcube/fcube)
                const char *m = argv[++i];
                cube = !strcmp(m, "trilinear") ? 3 : !strcmp(m, "linear") ? 2 : 1;
                draw = YES;
            } else if (!strcmp(argv[i], "--face") && i + 1 < argc)
                cubeface = atoi(argv[++i]);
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
        // --mrt: attachments 1-3 (attachment 0 is tex, RGBA8Unorm for --mrt)
#define RGBA8 MTLPixelFormatRGBA8Unorm
        static const MTLPixelFormat mrtf[5][8] = {
            { RGBA8, MTLPixelFormatRGBA32Uint, MTLPixelFormatRGBA16Float, MTLPixelFormatR32Float },
            { RGBA8, RGBA8, RGBA8, RGBA8 },
            { MTLPixelFormatRGBA32Uint, MTLPixelFormatRGBA32Uint, MTLPixelFormatRGBA32Uint,
              MTLPixelFormatRGBA32Uint },
            { MTLPixelFormatRGBA32Float, MTLPixelFormatRGBA32Float },
            { RGBA8, RGBA8, RGBA8, RGBA8, RGBA8, RGBA8, RGBA8, RGBA8 } };
        static const NSUInteger mrtb[5][8] = { { 4, 16, 8, 4 }, { 4, 4, 4, 4 }, { 16, 16, 16, 16 },
                                               { 16, 16 }, { 4, 4, 4, 4, 4, 4, 4, 4 } };
        static const int mrtn[5] = { 4, 4, 4, 2, 8 };
        id<MTLTexture> mtex[8] = { nil };
        if (mrt) {
            fmt = mrtf[mrt - 1][0];
            td.pixelFormat = fmt;
            tex = [dev newTextureWithDescriptor:td];
            mtex[0] = tex;
            for (int k = 1; k < mrtn[mrt - 1]; k++) {
                MTLTextureDescriptor *t2 = [MTLTextureDescriptor
                    texture2DDescriptorWithPixelFormat:mrtf[mrt - 1][k] width:w height:h mipmapped:NO];
                t2.usage = MTLTextureUsageRenderTarget;
                t2.storageMode = MTLStorageModeShared;
                mtex[k] = [dev newTextureWithDescriptor:t2];
            }
        }
        if (mrt)
            bpp = mrtb[mrt - 1][0];
        id<MTLTexture> mstex = nil;   // --msaa: the multisample target
        if (msaa) {
            MTLTextureDescriptor *md = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:fmt width:w height:h mipmapped:NO];
            md.textureType = MTLTextureType2DMultisample;
            md.sampleCount = msaa;
            md.usage = MTLTextureUsageRenderTarget;
            md.storageMode = MTLStorageModePrivate;
            mstex = [dev newTextureWithDescriptor:md];
            printf("multisample texture: %lu samples\n", (unsigned long)msaa);
        }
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
            pd.vertexFunction = [lib newFunctionWithName:cube ? @"vcube" : dscale ? @"vfull" : shalf ? @"vhalf"
                                                         : vary ? @"vcol" : vstex ? @"vstex" : vtex ? @"vtex"
                                                         : inst ? @"vinst"
                                                         : vbuf ? @"vbuf" : @"vmain"];
            pd.fragmentFunction = [lib newFunctionWithName:cube ? @"fcube" : dscale ? @"fpat" : vary ? @"fcol"
                                                           : vstex ? @"fcol" : vtex ? @"ftex"
                                                           : fragz >= 0 ? @"fdep"
                                                           : mrt == 1 ? @"fmrt" : mrt == 2 ? @"fmrt4"
                                                           : mrt == 3 ? @"fmrtu4" : mrt == 4 ? @"fmrtf2"
                                                           : mrt == 5 ? @"fmrt8"
                                                           : fint == 1 ? @"fmainu" : fint == 2 ? @"fmaini"
                                                           : @"fmain"];
            pd.colorAttachments[0].pixelFormat = fmt;
            for (int k = 1; mrt && k < mrtn[mrt - 1]; k++)
                pd.colorAttachments[k].pixelFormat = mrtf[mrt - 1][k];
            if (ssep)
                pd.stencilAttachmentPixelFormat = MTLPixelFormatStencil8;
            if (msaa)
                pd.rasterSampleCount = msaa;
            if (dfmt != MTLPixelFormatInvalid) {
                pd.depthAttachmentPixelFormat = dfmt;
                if (dfmt == MTLPixelFormatDepth32Float_Stencil8)
                    pd.stencilAttachmentPixelFormat = dfmt;
            }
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
        for (int k = 1; mrt && k < mrtn[mrt - 1]; k++) {
            rp.colorAttachments[k].texture = mtex[k];
            rp.colorAttachments[k].loadAction = MTLLoadActionClear;
            rp.colorAttachments[k].storeAction = MTLStoreActionStore;
            rp.colorAttachments[k].clearColor = MTLClearColorMake(0.125 * k, 0.25, 0.5, 1.0);
        }
        if (msaa) {
            rp.colorAttachments[0].texture = mstex;
            rp.colorAttachments[0].resolveTexture = tex;
            rp.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
        }
        id<MTLTexture> dtex = nil;
        if (dfmt != MTLPixelFormatInvalid) {
            MTLTextureDescriptor *dd = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:dfmt width:w height:h mipmapped:NO];
            dd.usage = MTLTextureUsageRenderTarget;
            dd.storageMode = MTLStorageModePrivate;
            if (msaa) {
                dd.textureType = MTLTextureType2DMultisample;
                dd.sampleCount = msaa;
            }
            dtex = [dev newTextureWithDescriptor:dd];
            printf("depth texture: format %lu, gpuResourceID 0x%llx\n", (unsigned long)dfmt,
                   (unsigned long long)dtex.gpuResourceID._impl);
            rp.depthAttachment.texture = dtex;
            rp.depthAttachment.loadAction = dload ? MTLLoadActionLoad : MTLLoadActionClear;
            rp.depthAttachment.storeAction = ddontcare ? MTLStoreActionDontCare : MTLStoreActionStore;
            rp.depthAttachment.clearDepth = dclear;
            if (dfmt == MTLPixelFormatDepth32Float_Stencil8) {
                rp.stencilAttachment.texture = dtex;
                rp.stencilAttachment.loadAction = dload ? MTLLoadActionLoad : MTLLoadActionClear;
                rp.stencilAttachment.storeAction = ddontcare ? MTLStoreActionDontCare : MTLStoreActionStore;
                rp.stencilAttachment.clearStencil = 0x5a;
            }
        }
        id<MTLTexture> stex = nil;
        if (ssep) {   // a separate Stencil8 texture
            MTLTextureDescriptor *sdd = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:MTLPixelFormatStencil8 width:w height:h mipmapped:NO];
            sdd.usage = MTLTextureUsageRenderTarget;
            sdd.storageMode = MTLStorageModePrivate;
            stex = [dev newTextureWithDescriptor:sdd];
            rp.stencilAttachment.texture = stex;
            rp.stencilAttachment.loadAction = MTLLoadActionClear;
            rp.stencilAttachment.storeAction = MTLStoreActionStore;
            rp.stencilAttachment.clearStencil = 0x5a;
            printf("separate stencil texture: gpuResourceID 0x%llx\n",
                   (unsigned long long)stex.gpuResourceID._impl);
        }
        id<MTLBuffer> visbuf = nil;
        if (vis) {
            visbuf = [dev newBufferWithLength:64 options:MTLResourceStorageModeShared];
            memset(visbuf.contents, 0xa5, 64);
            rp.visibilityResultBuffer = visbuf;
            printf("visibility buffer: gpuAddress 0x%llx\n", (unsigned long long)visbuf.gpuAddress);
        }
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        if (draw) {
            [enc setRenderPipelineState:pso];
            if (dtex) {
                MTLDepthStencilDescriptor *dsd = [MTLDepthStencilDescriptor new];
                dsd.depthCompareFunction = dscale || shalf ? MTLCompareFunctionAlways
                                                           : MTLCompareFunctionLess;
                dsd.depthWriteEnabled = YES;
                if (ssep) {
                    MTLStencilDescriptor *st = [MTLStencilDescriptor new];
                    st.stencilCompareFunction = MTLCompareFunctionAlways;
                    st.depthStencilPassOperation = MTLStencilOperationReplace;
                    dsd.frontFaceStencil = st;
                    dsd.backFaceStencil = st;
                }
                if (shalf || stest) {
                    MTLStencilDescriptor *st = [MTLStencilDescriptor new];
                    st.stencilCompareFunction = shalf ? MTLCompareFunctionAlways
                                                      : MTLCompareFunctionEqual;
                    st.depthStencilPassOperation = shalf ? MTLStencilOperationReplace
                                                         : MTLStencilOperationIncrementWrap;
                    st.depthFailureOperation = MTLStencilOperationInvert;
                    st.stencilFailureOperation = MTLStencilOperationReplace;
                    st.readMask = 0xff;
                    st.writeMask = 0xff;
                    dsd.frontFaceStencil = st;
                    dsd.backFaceStencil = st;
                }
                [enc setDepthStencilState:[dev newDepthStencilStateWithDescriptor:dsd]];
                if (shalf || stest || ssep)
                    [enc setStencilReferenceValue:shalf || ssep ? 0xa5 : 0x5a];
            }
            if (fragz >= 0)
                [enc setFragmentBytes:&fragz length:sizeof fragz atIndex:0];
            if (dscale) {
                float ws[2] = { (float)w, (float)dscale };
                [enc setFragmentBytes:ws length:sizeof ws atIndex:0];
            }
            if (vis) {
                // Boolean at 8, Counting at 16, Counting at 24 (outside), Disabled
                static const float in[6] = { -0.5f, -0.5f, 0.5f, -0.5f, 0.0f, 0.5f };
                static const float out[6] = { 2.5f, 2.5f, 3.5f, 2.5f, 3.0f, 3.5f };
                const struct { MTLVisibilityResultMode m; NSUInteger off; const float *v; } seq[4] = {
                    { MTLVisibilityResultModeBoolean, 8, in },
                    { MTLVisibilityResultModeCounting, 16, in },
                    { MTLVisibilityResultModeCounting, 24, out },
                    { MTLVisibilityResultModeDisabled, 0, in } };
                for (int k = 0; k < 4; k++) {
                    [enc setVisibilityResultMode:seq[k].m offset:seq[k].off];
                    [enc setVertexBytes:seq[k].v length:6 * sizeof(float) atIndex:0];
                    [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                }
                vbuf = NO;   // drawn already
            }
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
            if (vary) {
                // red, green, blue corners, then a marker tail
                static const float v[22] = { -0.5f, -0.5f, 1, 0, 0, 1,   0.5f, -0.5f, 0, 1, 0, 1,
                                              0.0f,  0.5f, 0, 0, 1, 1,   1234.5f, 2345.5f, 3456.5f, 4567.5f };
                id<MTLBuffer> vb = [dev newBufferWithBytes:v length:sizeof v
                                                   options:MTLResourceStorageModeShared];
                printf("vertex buffer: gpuAddress 0x%llx\n", (unsigned long long)vb.gpuAddress);
                [enc setVertexBuffer:vb offset:0 atIndex:0];
            }
            if (vtex) {
                // uv = position + 0.5; a 4x4 RGBA8 texture whose texel (x, y) = (0x10x, 0x20y, 0x5a, 0xff)
                static const float v[16] = { -0.5f, -0.5f, 0.0f, 1.0f,   0.5f, -0.5f, 1.0f, 1.0f,
                                              0.0f,  0.5f, 0.5f, 0.0f,   1234.5f, 2345.5f, 3456.5f, 4567.5f };
                id<MTLBuffer> vb = [dev newBufferWithBytes:v length:sizeof v
                                                   options:MTLResourceStorageModeShared];
                printf("vertex buffer: gpuAddress 0x%llx\n", (unsigned long long)vb.gpuAddress);
                [enc setVertexBuffer:vb offset:0 atIndex:0];
                MTLTextureDescriptor *t4 = [MTLTextureDescriptor
                    texture2DDescriptorWithPixelFormat:!texfmt ? MTLPixelFormatRGBA8Unorm
                                                       : !strcmp(texfmt, "astc4") ? MTLPixelFormatASTC_4x4_LDR
                                                       : !strcmp(texfmt, "etc2") ? MTLPixelFormatETC2_RGB8
                                                       : MTLPixelFormatEAC_R11Unorm
                                                width:4 height:4 mipmapped:NO];
                id<MTLTexture> tx = [dev newTextureWithDescriptor:t4];
                uint8_t texels[64];
                for (int y = 0; y < 4; y++)
                    for (int x = 0; x < 4; x++) {
                        uint8_t *p = texels + 4 * (4 * y + x);
                        p[0] = 0x10 * (x + 1); p[1] = 0x20 * (y + 1); p[2] = 0x5a; p[3] = 0xff;
                    }
                if (texfmt)   // one compressed block (16 bytes ASTC, 8 ETC2/EAC) of the texels' bytes
                    [tx replaceRegion:MTLRegionMake2D(0, 0, 4, 4) mipmapLevel:0 withBytes:texels
                          bytesPerRow:!strcmp(texfmt, "astc4") ? 16 : 8];
                else
                    [tx replaceRegion:MTLRegionMake2D(0, 0, 4, 4) mipmapLevel:0 withBytes:texels bytesPerRow:16];
                printf("texture: gpuResourceID 0x%llx\n", (unsigned long long)tx.gpuResourceID._impl);
                MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];   // nearest, clamp to edge
                if (aniso) {   // anisotropic: linear filters with mipmaps, as Metal needs
                    sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterLinear;
                    sd.mipFilter = MTLSamplerMipFilterLinear;
                    sd.maxAnisotropy = aniso;
                }
                id<MTLSamplerState> ss = [dev newSamplerStateWithDescriptor:sd];
                if (vstex) {
                    [enc setVertexTexture:tx atIndex:0];
                    [enc setVertexSamplerState:ss atIndex:0];
                } else {
                    [enc setFragmentTexture:tx atIndex:0];
                    [enc setFragmentSamplerState:ss atIndex:0];
                }
            }
            if (cube) {
                // dEQP's quad (gluTextureTestUtil renderQuad: corners (-1,-1) (-1,1) (1,-1)
                // (1,1), triangles 0 1 2 and 2 1 3) with computeQuadTexCoordCube's
                // directions for the face (GL order +X -X +Y -Y +Z -Z)
                static const float dirs[6][12] = {
                    { +1, 1, 1,  +1, -1, 1,  +1, 1, -1,  +1, -1, -1 },
                    { -1, 1, -1, -1, -1, -1, -1, 1, 1,   -1, -1, 1 },
                    { -1, +1, -1, -1, +1, 1, 1, +1, -1,  1, +1, 1 },
                    { -1, -1, 1, -1, -1, -1, 1, -1, 1,   1, -1, -1 },
                    { -1, 1, +1, -1, -1, +1, 1, 1, +1,   1, -1, +1 },
                    { 1, 1, -1,  1, -1, -1,  -1, 1, -1,  -1, -1, -1 } };
                static const float pos[4][2] = { { -1, -1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
                static const int idx[6] = { 0, 1, 2, 2, 1, 3 };
                float v[30];
                const int f = cubeface % 6;
                for (int k = 0; k < 6; k++) {
                    v[5 * k] = pos[idx[k]][0];
                    v[5 * k + 1] = pos[idx[k]][1];
                    for (int c = 0; c < 3; c++)
                        v[5 * k + 2 + c] = dirs[f][3 * idx[k] + c];
                }
                [enc setVertexBytes:v length:sizeof v atIndex:0];
                // 64x64 RGBA8, every level; face f, level l solid (40 f + 20, 36 l, 0x80 + 16 l)
                MTLTextureDescriptor *cd = [MTLTextureDescriptor
                    textureCubeDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm size:64 mipmapped:YES];
                id<MTLTexture> ct = [dev newTextureWithDescriptor:cd];
                static uint8_t texels[64 * 64 * 4];
                for (NSUInteger l = 0; l < cd.mipmapLevelCount; l++)
                    for (int fc = 0; fc < 6; fc++) {
                        const NSUInteger sz = 64 >> l;
                        for (NSUInteger k = 0; k < sz * sz; k++) {
                            texels[4 * k] = (uint8_t)(40 * fc + 20);
                            texels[4 * k + 1] = (uint8_t)(36 * l);
                            texels[4 * k + 2] = (uint8_t)(0x80 + 16 * l);
                            texels[4 * k + 3] = 0xff;
                        }
                        [ct replaceRegion:MTLRegionMake2D(0, 0, sz, sz) mipmapLevel:l slice:fc
                                withBytes:texels bytesPerRow:4 * sz bytesPerImage:4 * sz * sz];
                    }
                printf("cube texture: %lu levels, gpuResourceID 0x%llx\n",
                       (unsigned long)cd.mipmapLevelCount, (unsigned long long)ct.gpuResourceID._impl);
                MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
                sd.minFilter = cube >= 2 ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
                sd.magFilter = MTLSamplerMinMagFilterNearest;
                sd.mipFilter = cube == 3 ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest;
                [enc setFragmentTexture:ct atIndex:0];
                [enc setFragmentSamplerState:[dev newSamplerStateWithDescriptor:sd] atIndex:0];
            }
            if (restart) {   // strip 0 1 2, restart, 2 1 0
                static const uint16_t ix[7] = { 0, 1, 2, 0xffff, 2, 1, 0 };
                id<MTLBuffer> ib = [dev newBufferWithBytes:ix length:sizeof ix
                                                   options:MTLResourceStorageModeShared];
                printf("index buffer: gpuAddress 0x%llx\n", (unsigned long long)ib.gpuAddress);
                [enc drawIndexedPrimitives:MTLPrimitiveTypeTriangleStrip indexCount:7
                                 indexType:MTLIndexTypeUInt16 indexBuffer:ib indexBufferOffset:0];
            } else if (inst) {
                [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3
                      instanceCount:5 baseInstance:2];
            } else if (!vis)
                [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0
                        vertexCount:cube || shalf ? 6 : 3];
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

        if (dtex && !ddontcare && dfmt != MTLPixelFormatDepth32Float_Stencil8) {
            // the stored depth: a row through the middle, copied out by a blit
            NSUInteger bpr = w * (dfmt == MTLPixelFormatDepth16Unorm ? 2 : 4);
            id<MTLBuffer> db = [dev newBufferWithLength:bpr * h options:MTLResourceStorageModeShared];
            id<MTLCommandBuffer> cb2 = [q commandBuffer];
            id<MTLBlitCommandEncoder> bl = [cb2 blitCommandEncoder];
            [bl copyFromTexture:dtex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                     sourceSize:MTLSizeMake(w, h, 1) toBuffer:db destinationOffset:0
                     destinationBytesPerRow:bpr destinationBytesPerImage:bpr * h];
            [bl endEncoding];
            [cb2 commit];
            [cb2 waitUntilCompleted];
            const uint8_t *d = db.contents;
            printf("depth row 0 [0..3]:");
            for (int k = 0; k < 4; k++)
                printf(" %08x", dfmt == MTLPixelFormatDepth16Unorm ? ((const uint16_t *)d)[k]
                                                                     : ((const uint32_t *)d)[k]);
            printf("\ndepth centre: %08x\n", dfmt == MTLPixelFormatDepth16Unorm
                   ? ((const uint16_t *)(d + bpr * (h / 2)))[w / 2]
                   : ((const uint32_t *)(d + bpr * (h / 2)))[w / 2]);
        }
        if (visbuf) {
            const uint32_t *vr = visbuf.contents;
            printf("visibility buffer:");
            for (int k = 0; k < 16; k++)
                printf("%s %08x", k % 2 ? "" : " |", vr[k]);
            printf("\n");
        }
        uint32_t px[4] = {0};
        [tex getBytes:px bytesPerRow:w * bpp fromRegion:MTLRegionMake2D(0, 0, 16 / bpp, 1) mipmapLevel:0];
        printf("pixel[0..3] = %08x %08x %08x %08x\n", px[0], px[1], px[2], px[3]);
        if (draw) {
            uint32_t c[2] = {0};
            [tex getBytes:c bytesPerRow:w * bpp fromRegion:MTLRegionMake2D(w / 2, h / 2, 1, 1)
                mipmapLevel:0];
            printf("pixel[centre] = %08x %08x\n", c[0], c[1]);
            for (int k = 1; mrt && k < mrtn[mrt - 1]; k++) {
                uint32_t m[4] = {0};
                [mtex[k] getBytes:m bytesPerRow:w * mrtb[mrt - 1][k]
                       fromRegion:MTLRegionMake2D(w / 2, h / 2, 1, 1) mipmapLevel:0];
                printf("attachment %d centre = %08x %08x %08x %08x\n", k, m[0], m[1], m[2], m[3]);
            }
        }

        if (cube) {   // the whole target, top row first
            NSMutableData *all = [NSMutableData dataWithLength:w * h * bpp];
            [tex getBytes:all.mutableBytes bytesPerRow:w * bpp fromRegion:MTLRegionMake2D(0, 0, w, h)
              mipmapLevel:0];
            char pp[512];
            snprintf(pp, sizeof pp, "%s/pixels.bin", dir);
            [all writeToFile:@(pp) atomically:NO];
            printf("pixels written to %s\n", pp);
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
