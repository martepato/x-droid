#!/usr/bin/env python3
"""Vertex and fragment programs from x-droid's A11 compiler against Apple's.

Each test is one render pipeline written twice: Metal (Apple's compiler,
scripts/host/g10-compile.py) and Vulkan-style GLSL (glslang -> SPIR-V ->
xd_compile --stage vert|frag). tools/re/g10emu.py runs both:

  vertex    64 vertices from the same buffer (vertex_id in r5); every
            output slot must match (position in 0-3, then the varyings
            packed in declaration order, docs/G10-ISA.md "Graphics I/O");
  fragment  64 fragments with the same random varyings (slot 1 + packed
            offset, the same layout on both sides); the colour each stores
            to the tile must match.

Buffers: buffer(i) in Metal is push-constant address i (byte offset 8i) in
GLSL; both arrive in uniforms 4i..4i+3. Floats must match bit for bit
unless a test allows ulps (fma fusion differs).

Colour attachments (docs/G10-TILE-STORES.md; --mrt runs these instead):
each attachment's store (format, offset, mask, register values) must
match, the tile reads returning the same made-up contents on both sides
(g10emu.tile_value). Options "formats" {i: MTLPixelFormat} for Apple's
pipeline, "xd" [xd_compile options] (--rt, --blend, --fetch) for ours.

    tools/re/g10gfx.py [NAME...] [-v] [--mrt]
"""
import os
import random
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import g10emu  # noqa: E402
import g10test  # noqa: E402
from g10isa import g10_len  # noqa: E402

CACHE = os.path.join(g10test.CACHE, "gfx")
N = 64

METAL_HEAD = """#include <metal_stdlib>
using namespace metal;
struct V { float4 pos [[position]]; float2 uv; float4 col; };
struct P { float4 pos [[position]]; float4 col; };
struct Q { float4 pos [[position]]; };
"""
GLSL_VERT_HEAD = """#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_16bit_storage : require
layout(buffer_reference, std430) readonly buffer Vec4s { vec4 v[]; };
layout(buffer_reference, std430) readonly buffer Mat4s { mat4 m; };
"""
GLSL_FRAG_HEAD = ("#version 450\n"
                  "#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require\n"
                  "#extension GL_EXT_shader_16bit_storage : require\n")

UV_COL_OUT = "layout(location = 0) out vec2 uv;\nlayout(location = 1) out vec4 col;\n"
UV_COL_IN = "layout(location = 0) in vec2 uv;\nlayout(location = 1) in vec4 col;\n"
COL_OUT = "layout(location = 0) out vec4 col;\n"
COL_IN = "layout(location = 0) in vec4 col;\n"
FRAG_OUT = "layout(location = 0) out vec4 o;\n"
PUSH1 = "layout(push_constant) uniform PC { Vec4s p; } pc;\n"
MT = "texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]"
# linked GLSL (Mesa's linker drops varyings the fragment program does not
# read, as Apple's pipeline compiler does): uv only, col only
GVS_UV = (PUSH1 + "layout(location = 0) out vec2 uv;\n"
          "void main() { vec4 q = pc.p.v[gl_VertexIndex]; gl_Position = q; uv = q.xy; }\n")
GFS_UV = "layout(location = 0) in vec2 uv;\n"
GVS_COL3 = (PUSH1 + "layout(location = 1) out vec4 col;\n"
            "void main() { gl_Position = pc.p.v[gl_VertexIndex]; col = pc.p.v[gl_VertexIndex + 3]; }\n")
GFS_COL = "layout(location = 1) in vec4 col;\n"
MD = "depth2d<float> t [[texture(0)]], sampler s [[sampler(0)]]"
GD = "layout(set = 0, binding = 0) uniform sampler2DShadow t;\n"
MA = "texture2d_array<float> t [[texture(0)]], sampler s [[sampler(0)]]"
GA = "layout(set = 0, binding = 0) uniform sampler2DArray t;\n"
FS_TEX = "fragment float4 fs_t(V in [[stage_in]], %s) { %s }\n"
VS_POS = ("vertex Q vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
          "   Q v; v.pos = p[vid]; return v; }\n")
GVS_POS = PUSH1 + "void main() { gl_Position = pc.p.v[gl_VertexIndex]; }\n"
# texture sizes: Apple's driver puts width, height in u0, u1 (halves 0-3);
# ours: push constant byte 256 (half 128): width, height, depth, levels
TEXINFO = {"uints": [(0, [37, 19]), (128, [37, 19, 1, 6])]}
GT = "layout(set = 0, binding = 0) uniform sampler2D t;\n"
# a small constant buffer: its contents in uniforms (Apple preloads Metal's
# `constant T &x [[buffer(1)]]` there, from half 8; std430 puts the mat4 at
# byte 16 = half 8 too)
PUSH_MAT = "layout(push_constant) uniform PC { Vec4s p; mat4 m; } pc;\n"

VS_UVCOL = (
    "vertex V vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
    "   V v; v.pos = p[vid]; v.uv = p[vid].xy; v.col = p[vid + 3]; return v; }\n",
    PUSH1 + UV_COL_OUT +
    "void main() { vec4 q = pc.p.v[gl_VertexIndex]; gl_Position = q; uv = q.xy;\n"
    "   col = pc.p.v[gl_VertexIndex + 3]; }\n")

# (name, varying components, Metal vertex, Metal fragment, GLSL vertex,
#  GLSL fragment, buffers [floats per buffer], options)
TESTS = [
    ("col", 4,
     "vertex P vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
     "   P v; v.pos = p[vid]; v.col = p[vid + 1]; return v; }\n",
     "fragment float4 fs_t(P in [[stage_in]]) { return in.col; }\n",
     PUSH1 + COL_OUT +
     "void main() { gl_Position = pc.p.v[gl_VertexIndex]; col = pc.p.v[gl_VertexIndex + 1]; }\n",
     COL_IN + FRAG_OUT + "void main() { o = col; }\n",
     [4 * (N + 1)], {}),
    ("const", 0,
     "vertex Q vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
     "   Q v; v.pos = p[vid] * 0.5; return v; }\n",
     "fragment float4 fs_t() { return float4(0.25, 0.5, 0.75, 1.0); }\n",
     PUSH1 + "void main() { gl_Position = pc.p.v[gl_VertexIndex] * 0.5; }\n",
     FRAG_OUT + "void main() { o = vec4(0.25, 0.5, 0.75, 1.0); }\n",
     [4 * N], {}),
    ("mul", 6, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]]) { return in.col * float4(in.uv, 1, 1); }\n",
     VS_UVCOL[1],
     UV_COL_IN + FRAG_OUT + "void main() { o = col * vec4(uv, 1.0, 1.0); }\n",
     [4 * (N + 3)], {}),
    ("uv", 2, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]]) { return float4(in.uv, 0, 1); }\n",
     PUSH1 + "layout(location = 0) out vec2 uv;\n"
     "void main() { vec4 q = pc.p.v[gl_VertexIndex]; gl_Position = q; uv = q.xy; }\n",
     # col unused by the fragment program: linked away (Mesa's GLSL linker)
     UV_COL_IN.replace("layout(location = 1) in vec4 col;\n", "") + FRAG_OUT +
     "void main() { o = vec4(uv, 0.0, 1.0); }\n",
     [4 * (N + 3)], {}),
    ("select", 6, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]]) {\n"
     "   return in.uv.x < in.uv.y ? in.col * 2.0 : float4(in.uv, in.uv.y - in.uv.x, 1); }\n",
     VS_UVCOL[1],
     UV_COL_IN + FRAG_OUT +
     "void main() { o = uv.x < uv.y ? col * 2.0 : vec4(uv, uv.y - uv.x, 1.0); }\n",
     [4 * (N + 3)], {}),
    ("fragcoord", 4,
     "vertex P vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
     "   P v; v.pos = p[vid]; v.col = p[vid + 1]; return v; }\n",
     "fragment float4 fs_t(P in [[stage_in]]) {\n"
     "   return float4(in.pos.xy * 0.001, in.pos.z, 1) * in.col; }\n",
     PUSH1 + COL_OUT +
     "void main() { gl_Position = pc.p.v[gl_VertexIndex]; col = pc.p.v[gl_VertexIndex + 1]; }\n",
     COL_IN + FRAG_OUT +
     "void main() { o = vec4(gl_FragCoord.xy * 0.001, gl_FragCoord.z, 1.0) * col; }\n",
     [4 * (N + 1)], {"z": True}),
    ("fragz", 0,
     "vertex Q vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
     "   Q v; v.pos = p[vid]; return v; }\n",
     "fragment float4 fs_t(Q in [[stage_in]]) {\n"
     "   return float4(in.pos.xy * 0.001, in.pos.z, 1); }\n",
     PUSH1 + "void main() { gl_Position = pc.p.v[gl_VertexIndex]; }\n",
     FRAG_OUT + "void main() { o = vec4(gl_FragCoord.xy * 0.001, gl_FragCoord.z, 1.0); }\n",
     [4 * N], {"z": True}),
    ("discard", 6, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]]) {\n"
     "   if (in.uv.x < in.uv.y) discard_fragment(); return in.col; }\n",
     VS_UVCOL[1],
     UV_COL_IN + FRAG_OUT + "void main() { if (uv.x < uv.y) discard; o = col; }\n",
     [4 * (N + 3)], {}),
    ("discard2", 6, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]]) {\n"
     "   float4 c = in.col * 2.0; if (c.x > c.y) { if (in.uv.x > 0.0) discard_fragment(); }\n"
     "   return c + float4(in.uv, 0, 0); }\n",
     VS_UVCOL[1],
     UV_COL_IN + FRAG_OUT +
     "void main() { vec4 c = col * 2.0; if (c.x > c.y) { if (uv.x > 0.0) discard; }\n"
     "   o = c + vec4(uv, 0.0, 0.0); }\n",
     [4 * (N + 3)], {}),
    ("half", 4,
     "vertex P vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
     "   P v; v.pos = p[vid]; v.col = p[vid + 1]; return v; }\n",
     "fragment half4 fs_t(P in [[stage_in]]) { return half4(in.col * 0.25); }\n",
     PUSH1 + COL_OUT +
     "void main() { gl_Position = pc.p.v[gl_VertexIndex]; col = pc.p.v[gl_VertexIndex + 1]; }\n",
     COL_IN + "layout(location = 0) out f16vec4 o;\n"
     "void main() { o = f16vec4(col * 0.25); }\n",
     [4 * (N + 1)], {}),
    # textures (Apple numbers the textures and samplers a program uses from
    # 0, in declaration order; ours are the GLSL bindings)
    ("tex", 2, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], " + MT + ") { return t.sample(s, in.uv); }\n",
     GVS_UV, GFS_UV + GT + FRAG_OUT + "void main() { o = texture(t, uv); }\n",
     [4 * (N + 3)], {}),
    ("texmul", 6, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], " + MT + ") {\n"
     "   return t.sample(s, in.uv * 2.0) * in.col; }\n",
     VS_UVCOL[1], UV_COL_IN + GT + FRAG_OUT + "void main() { o = texture(t, uv * 2.0) * col; }\n",
     [4 * (N + 3)], {}),
    ("texlod", 6, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], " + MT + ") {\n"
     "   return t.sample(s, in.uv, level(in.col.x)); }\n",
     VS_UVCOL[1], UV_COL_IN + GT + FRAG_OUT + "void main() { o = textureLod(t, uv, col.x); }\n",
     [4 * (N + 3)], {}),
    ("texlod0", 2, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], " + MT + ") {\n"
     "   return t.sample(s, in.uv, level(0.0)); }\n",
     GVS_UV, GFS_UV + GT + FRAG_OUT + "void main() { o = textureLod(t, uv, 0.0); }\n",
     [4 * (N + 3)], {}),
    ("texbias", 6, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], " + MT + ") {\n"
     "   return t.sample(s, in.uv, bias(in.col.x)); }\n",
     VS_UVCOL[1], UV_COL_IN + GT + FRAG_OUT + "void main() { o = texture(t, uv, col.x); }\n",
     [4 * (N + 3)], {}),
    ("texfetch", 2, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], texture2d<float> t [[texture(0)]]) {\n"
     "   return t.read(uint2(abs(in.uv))); }\n",
     GVS_UV, GFS_UV + GT + FRAG_OUT +
     "void main() { o = texelFetch(t, ivec2(abs(uv)), 0); }\n",
     [4 * (N + 3)], {}),
    ("tex2", 6, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], texture2d<float> t0 [[texture(0)]],\n"
     "   texture2d<float> t1 [[texture(1)]], sampler s0 [[sampler(0)]], sampler s1 [[sampler(1)]]) {\n"
     "   return t0.sample(s0, in.uv) + t1.sample(s1, in.col.zw); }\n",
     VS_UVCOL[1], UV_COL_IN +
     "layout(set = 0, binding = 0) uniform sampler2D t0;\n"
     "layout(set = 0, binding = 1) uniform sampler2D t1;\n" + FRAG_OUT +
     "void main() { o = texture(t0, uv) + texture(t1, col.zw); }\n",
     [4 * (N + 3)], {}),
    ("texxy", 2, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], " + MT + ") {\n"
     "   float4 c = t.sample(s, in.uv); return float4(c.xy, 0, 1); }\n",
     GVS_UV, GFS_UV + GT + FRAG_OUT +
     "void main() { vec4 c = texture(t, uv); o = vec4(c.xy, 0.0, 1.0); }\n",
     [4 * (N + 3)], {}),
    ("texcube", 4, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], texturecube<float> t [[texture(0)]],\n"
     "   sampler s [[sampler(0)]]) { return t.sample(s, in.col.xyz); }\n",
     GVS_COL3, GFS_COL + "layout(set = 0, binding = 0) uniform samplerCube t;\n" +
     FRAG_OUT + "void main() { o = texture(t, col.xyz); }\n",
     [4 * (N + 3)], {}),
    ("tex3d", 4, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], texture3d<float> t [[texture(0)]],\n"
     "   sampler s [[sampler(0)]]) { return t.sample(s, in.col.xyz); }\n",
     GVS_COL3, GFS_COL + "layout(set = 0, binding = 0) uniform sampler3D t;\n" +
     FRAG_OUT + "void main() { o = texture(t, col.xyz); }\n",
     [4 * (N + 3)], {}),
    ("texcmp", 6, VS_UVCOL[0], FS_TEX % (MD, "return float4(t.sample_compare(s, in.uv, in.col.x));"),
     VS_UVCOL[1], UV_COL_IN + GD + FRAG_OUT +
     "void main() { o = vec4(texture(t, vec3(uv, col.x))); }\n", [4 * (N + 3)], {}),
    ("texoff", 2, VS_UVCOL[0], FS_TEX % (MT, "return t.sample(s, in.uv, int2(1, -2));"),
     GVS_UV, GFS_UV + GT + FRAG_OUT + "void main() { o = textureOffset(t, uv, ivec2(1, -2)); }\n",
     [4 * (N + 3)], {}),
    ("texoff2", 2, VS_UVCOL[0], FS_TEX % (MT, "return t.sample(s, in.uv, int2(-8, 7));"),
     GVS_UV, GFS_UV + GT + FRAG_OUT + "void main() { o = textureOffset(t, uv, ivec2(-8, 7)); }\n",
     [4 * (N + 3)], {}),
    ("texlodoff", 6, VS_UVCOL[0],
     FS_TEX % (MT, "return t.sample(s, in.uv, level(in.col.x), int2(3, 1));"),
     VS_UVCOL[1], UV_COL_IN + GT + FRAG_OUT +
     "void main() { o = textureLodOffset(t, uv, col.x, ivec2(3, 1)); }\n", [4 * (N + 3)], {}),
    ("texgrad", 6, VS_UVCOL[0],
     FS_TEX % (MT, "return t.sample(s, in.uv, gradient2d(in.col.xy, in.col.zw));"),
     VS_UVCOL[1], UV_COL_IN + GT + FRAG_OUT +
     "void main() { o = textureGrad(t, uv, col.xy, col.zw); }\n", [4 * (N + 3)], {}),
    ("gather", 2, VS_UVCOL[0], FS_TEX % (MT, "return t.gather(s, in.uv);"),
     GVS_UV, GFS_UV + GT + FRAG_OUT + "void main() { o = textureGather(t, uv); }\n",
     [4 * (N + 3)], {}),
    ("gather1", 2, VS_UVCOL[0], FS_TEX % (MT, "return t.gather(s, in.uv, int2(0), component::y);"),
     GVS_UV, GFS_UV + GT + FRAG_OUT + "void main() { o = textureGather(t, uv, 1); }\n",
     [4 * (N + 3)], {}),
    ("gather3", 2, VS_UVCOL[0], FS_TEX % (MT, "return t.gather(s, in.uv, int2(0), component::w);"),
     GVS_UV, GFS_UV + GT + FRAG_OUT + "void main() { o = textureGather(t, uv, 3); }\n",
     [4 * (N + 3)], {}),
    ("gatheroff", 2, VS_UVCOL[0], FS_TEX % (MT, "return t.gather(s, in.uv, int2(2, -1));"),
     GVS_UV, GFS_UV + GT + FRAG_OUT + "void main() { o = textureGatherOffset(t, uv, ivec2(2, -1)); }\n",
     [4 * (N + 3)], {}),
    ("gathercmp", 6, VS_UVCOL[0], FS_TEX % (MD, "return t.gather_compare(s, in.uv, in.col.x);"),
     VS_UVCOL[1], UV_COL_IN + GD + FRAG_OUT +
     "void main() { o = textureGather(t, uv, col.x); }\n", [4 * (N + 3)], {}),
    ("texarr", 6, VS_UVCOL[0],
     FS_TEX % (MA, "return t.sample(s, in.uv, uint(abs(in.col.x) + 0.5));"),
     VS_UVCOL[1], UV_COL_IN + GA + FRAG_OUT +
     "void main() { o = texture(t, vec3(uv, abs(col.x))); }\n", [4 * (N + 3)], {}),
    ("texarrlod", 6, VS_UVCOL[0],
     FS_TEX % (MA, "return t.sample(s, in.uv, uint(abs(in.col.x) + 0.5), level(in.col.y));"),
     VS_UVCOL[1], UV_COL_IN + GA + FRAG_OUT +
     "void main() { o = textureLod(t, vec3(uv, abs(col.x)), col.y); }\n", [4 * (N + 3)], {}),
    ("texcubelod", 4, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], texturecube<float> t [[texture(0)]],\n"
     "   sampler s [[sampler(0)]]) { return t.sample(s, in.col.xyz, level(in.col.w)); }\n",
     GVS_COL3, GFS_COL + "layout(set = 0, binding = 0) uniform samplerCube t;\n" + FRAG_OUT +
     "void main() { o = textureLod(t, col.xyz, col.w); }\n", [4 * (N + 3)], {}),
    ("texcmpoff", 6, VS_UVCOL[0],
     FS_TEX % (MD, "return float4(t.sample_compare(s, in.uv, in.col.x, int2(1, -2)));"),
     VS_UVCOL[1], UV_COL_IN + GD + FRAG_OUT +
     "void main() { o = vec4(textureOffset(t, vec3(uv, col.x), ivec2(1, -2))); }\n",
     [4 * (N + 3)], {}),
    ("texcmplod", 6, VS_UVCOL[0],
     FS_TEX % (MD, "return float4(t.sample_compare(s, in.uv, in.col.x, level(in.col.y)));"),
     VS_UVCOL[1], UV_COL_IN + GD + FRAG_OUT +
     "void main() { o = vec4(textureLod(t, vec3(uv, col.x), col.y)); }\n", [4 * (N + 3)], {}),
    ("texgradoff", 6, VS_UVCOL[0],
     FS_TEX % (MT, "return t.sample(s, in.uv, gradient2d(in.col.xy, in.col.zw), int2(2, 3));"),
     VS_UVCOL[1], UV_COL_IN + GT + FRAG_OUT +
     "void main() { o = textureGradOffset(t, uv, col.xy, col.zw, ivec2(2, 3)); }\n",
     [4 * (N + 3)], {}),
    ("texgrad3d", 6, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], texture3d<float> t [[texture(0)]],\n"
     "   sampler s [[sampler(0)]]) { return t.sample(s, in.col.xyz,\n"
     "   gradient3d(float3(in.uv, in.col.w), float3(in.col.w, in.uv))); }\n",
     VS_UVCOL[1], UV_COL_IN + "layout(set = 0, binding = 0) uniform sampler3D t;\n" + FRAG_OUT +
     "void main() { o = textureGrad(t, col.xyz, vec3(uv, col.w), vec3(col.w, uv)); }\n",
     [4 * (N + 3)], {}),
    ("texgradcube", 6, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], texturecube<float> t [[texture(0)]],\n"
     "   sampler s [[sampler(0)]]) { return t.sample(s, in.col.xyz,\n"
     "   gradientcube(float3(in.uv, in.col.w), float3(in.col.w, in.uv))); }\n",
     VS_UVCOL[1], UV_COL_IN + "layout(set = 0, binding = 0) uniform samplerCube t;\n" + FRAG_OUT +
     "void main() { o = textureGrad(t, col.xyz, vec3(uv, col.w), vec3(col.w, uv)); }\n",
     [4 * (N + 3)], {}),
    ("texoff3d", 4, VS_UVCOL[0],
     "fragment float4 fs_t(V in [[stage_in]], texture3d<float> t [[texture(0)]],\n"
     "   sampler s [[sampler(0)]]) { return t.sample(s, in.col.xyz, int3(1, -1, 2)); }\n",
     GVS_COL3, GFS_COL + "layout(set = 0, binding = 0) uniform sampler3D t;\n" + FRAG_OUT +
     "void main() { o = textureOffset(t, col.xyz, ivec3(1, -1, 2)); }\n", [4 * (N + 3)], {}),
    ("texsize", 0, VS_POS,
     "fragment float4 fs_t(Q in [[stage_in]], texture2d<float> t [[texture(0)]]) {\n"
     "   return float4(t.get_width(), t.get_height(), 0, 1); }\n",
     GVS_POS, GT + FRAG_OUT + "void main() { o = vec4(textureSize(t, 0), 0.0, 1.0); }\n",
     [4 * N], TEXINFO),
    ("texsize1", 0, VS_POS,
     "fragment float4 fs_t(Q in [[stage_in]], texture2d<float> t [[texture(0)]]) {\n"
     "   return float4(t.get_width(1), t.get_height(1), 0, 1); }\n",
     GVS_POS, GT + FRAG_OUT + "void main() { o = vec4(textureSize(t, 1), 0.0, 1.0); }\n",
     [4 * N], TEXINFO),
    ("vtex", 4,
     "vertex P vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]],\n"
     "   texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {\n"
     "   P v; v.pos = p[vid] + t.sample(s, p[vid].xy, level(0.0)); v.col = p[vid + 1]; return v; }\n",
     "fragment float4 fs_t(P in [[stage_in]]) { return in.col; }\n",
     PUSH1 + COL_OUT + "layout(set = 0, binding = 0) uniform sampler2D t;\n"
     "void main() { vec4 q = pc.p.v[gl_VertexIndex]; gl_Position = q + textureLod(t, q.xy, 0.0);\n"
     "   col = pc.p.v[gl_VertexIndex + 1]; }\n",
     COL_IN + FRAG_OUT + "void main() { o = col; }\n", [4 * (N + 1)], {}),
] + [
    # interpolation qualifiers and varying types: (name, Metal qualifier,
    # GLSL qualifier, Metal type, GLSL type, use uv, conversion to float)
    (name, 6 if uv else 4,
     "struct W { float4 pos [[position]]; %s; %s col%s; };\n"
     "vertex W vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
     "   W v; v.pos = p[vid]; %s v.col = %s(p[vid + 3]); return v; }\n"
     % ("float2 uv" if uv else "float pad_", mty, mq, "v.uv = p[vid].xy;" if uv else "", mty),
     "fragment float4 fs_t(W in [[stage_in]]) { return float4(in.col)%s; }\n"
     % (" * float4(in.uv, 1, 1)" if uv else ""),
     PUSH1 + ("layout(location = 0) out vec2 uv;\n" if uv else "") +
     "layout(location = 1) %s out %s col;\n" % (gq, gty) +
     "void main() { vec4 q = pc.p.v[gl_VertexIndex]; gl_Position = q; %s col = %s(pc.p.v[gl_VertexIndex + 3]); }\n"
     % ("uv = q.xy;" if uv else "", gty),
     ("layout(location = 0) in vec2 uv;\n" if uv else "") +
     "layout(location = 1) %s in %s col;\n" % (gq, gty) + FRAG_OUT +
     "void main() { o = vec4(col)%s; }\n" % (" * vec4(uv, 1.0, 1.0)" if uv else ""),
     [4 * (N + 3)], {})
    for name, mq, gq, mty, gty, uv in [
        ("flat", " [[flat]]", "flat", "float4", "vec4", True),
        ("noper", " [[center_no_perspective]]", "noperspective", "float4", "vec4", True),
        ("centroid", " [[centroid_perspective]]", "centroid", "float4", "vec4", True),
        ("sample", " [[sample_perspective]]", "sample", "float4", "vec4", True),
        ("flatonly", " [[flat]]", "flat", "float4", "vec4", False),
        ("noperonly", " [[center_no_perspective]]", "noperspective", "float4", "vec4", False),
        ("centonly", " [[centroid_perspective]]", "centroid", "float4", "vec4", False),
        ("halfvary", "", "", "half4", "f16vec4", True),  # values: see "halfvals"
        ("intvary", " [[flat]]", "flat", "int4", "ivec4", True),
    ]
] + [
    ("flatz", 4,
     "struct W { float4 pos [[position]]; float4 col [[flat]]; };\n"
     "vertex W vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
     "   W v; v.pos = p[vid]; v.col = p[vid + 3]; return v; }\n",
     "fragment float4 fs_t(W in [[stage_in]]) { return in.col * in.pos.z; }\n",
     PUSH1 + "layout(location = 1) flat out vec4 col;\n"
     "void main() { gl_Position = pc.p.v[gl_VertexIndex]; col = pc.p.v[gl_VertexIndex + 3]; }\n",
     "layout(location = 1) flat in vec4 col;\n" + FRAG_OUT +
     "void main() { o = col * gl_FragCoord.z; }\n", [4 * (N + 3)], {"zflat": True}),
] + [
    # sixteen vec4 varyings: vertex slots 4-67 and fragment slots past 63
    # (the varying instructions' slot bit 6); max is exact in any order. With
    # z and the last one flat, its components are read one by one from 62-65
    (name, 64,
     "struct W { float4 pos [[position]];\n" +
     "".join("   float4 v%d%s;\n" % (i, " [[flat]]" if fz and i == 15 else "") for i in range(16)) +
     "};\nvertex W vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
     "   W v; v.pos = p[vid];\n" +
     "".join("   v.v%d = p[vid + %d];\n" % (i, i + 1) for i in range(16)) + "   return v; }\n",
     "fragment float4 fs_t(W in [[stage_in]]) {\n   float4 m = in.v0;\n" +
     "".join("   m = max(m, in.v%d);\n" % i for i in range(1, 16)) +
     ("   return m * in.pos.z; }\n" if fz else "   return m; }\n"),
     PUSH1 + "".join("layout(location = %d) %sout vec4 v%d;\n" % (i, "flat " if fz and i == 15 else "", i)
                     for i in range(16)) +
     "void main() { gl_Position = pc.p.v[gl_VertexIndex];\n" +
     "".join("   v%d = pc.p.v[gl_VertexIndex + %d];\n" % (i, i + 1) for i in range(16)) + "}\n",
     "".join("layout(location = %d) %sin vec4 v%d;\n" % (i, "flat " if fz and i == 15 else "", i)
             for i in range(16)) + FRAG_OUT +
     "void main() { vec4 m = v0;\n" + "".join("   m = max(m, v%d);\n" % i for i in range(1, 16)) +
     ("   o = m * gl_FragCoord.z; }\n" if fz else "   o = m; }\n"),
     [4 * (N + 16)], {"z": True} if fz else {})
    for name, fz in [("vary16", False), ("vary16fz", True)]
] + [
    # gl_FragDepth (Apple's [[depth(any)]]: 41 fe RR 23 after wait_pix 01),
    # alone, with discard, and with control flow; values kept inside [0, 1]
    # (ES 3.0 clamps, so ours always saturates)
    (name, 4,
     "struct W { float4 pos [[position]]; float4 col; };\n"
     "struct O { float4 c [[color(0)]]; float d [[depth(any)]]; };\n"
     "vertex W vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {\n"
     "   W v; v.pos = p[vid]; v.col = p[vid + 1]; return v; }\n",
     "fragment O fs_t(W in [[stage_in]]) { O o; %s }\n" % mbody,
     PUSH1 + COL_OUT +
     "void main() { gl_Position = pc.p.v[gl_VertexIndex]; col = pc.p.v[gl_VertexIndex + 1]; }\n",
     COL_IN + FRAG_OUT + "void main() { %s }\n" % gbody,
     [4 * (N + 1)], {"ulp": 1})                   # Apple fuses the multiply-add
    for name, mbody, gbody in [
        ("depth", "o.c = in.col; o.d = saturate(in.col.w * 0.004 + 0.5); return o;",
         "o = col; gl_FragDepth = clamp(col.w * 0.004 + 0.5, 0.0, 1.0);"),
        ("depthdisc", "if (in.col.x > in.col.y) discard_fragment(); o.c = in.col;\n"
         "   o.d = saturate(in.col.w * 0.004 + 0.5); return o;",
         "if (col.x > col.y) discard; o = col; gl_FragDepth = clamp(col.w * 0.004 + 0.5, 0.0, 1.0);"),
        ("depthcf", "o.c = in.col; float d = 0.25; if (in.col.z > 0.0) d = saturate(in.col.w * 0.004 + 0.5);\n"
         "   o.d = d; return o;",
         "o = col; float d = 0.25; if (col.z > 0.0) d = clamp(col.w * 0.004 + 0.5, 0.0, 1.0);\n"
         "   gl_FragDepth = d;"),
    ]
] + [
    ("mvp", 4,
     "vertex P vs_t(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]],\n"
     "              constant float4x4 &m [[buffer(1)]]) {\n"
     "   P v; v.pos = m * p[vid]; v.col = p[vid + 1]; return v; }\n",
     "fragment float4 fs_t(P in [[stage_in]]) { return in.col * in.col.w; }\n",
     PUSH_MAT + COL_OUT +
     "void main() { gl_Position = pc.m * pc.p.v[gl_VertexIndex];\n"
     "   col = pc.p.v[gl_VertexIndex + 1]; }\n",
     COL_IN + FRAG_OUT + "void main() { o = col * col.w; }\n",
     [4 * (N + 1)], {"fint": True, "udata": (8, 16)}),
]


# colour attachments of several formats (docs/G10-TILE-STORES.md): Apple's
# pipeline with these MTLPixelFormats, ours with xd_compile's --rt I=F,
# OFFSET,COMPONENTS,INT (the driver's layout: index order, each attachment
# aligned to its component size) and --fetch I:MASK (colour mask: the
# masked-out components are read back from the tile)
VS_COL = TESTS[0][2]
GVS_COL = TESTS[0][4]


def mrt_test(name, mfs, formats, gouts, gmain, xd):
    gfs = COL_IN + "".join("layout(location = %d) out %s o%d;\n" % (i, t, i)
                           for i, t in sorted(gouts.items())) + "void main() { %s }\n" % gmain
    return (name, 4, VS_COL, METAL_MRT + mfs, GVS_COL, gfs, [4 * (N + 1)],
            {"formats": formats, "xd": xd})


def rts(*specs):
    return sum([["--rt", "%d=%s" % (i, sp)] for i, sp in enumerate(specs) if sp], [])


METAL_MRT = """struct F4 { float4 a [[color(0)]]; float4 b [[color(1)]]; float4 c [[color(2)]];
            float4 d [[color(3)]]; };
struct FM { float4 a [[color(0)]]; uint4 b [[color(1)]]; half4 c [[color(2)]];
            float d [[color(3)]]; };
struct FMf { float4 a [[color(0)]]; uint4 b [[color(1)]]; float4 c [[color(2)]];
             float d [[color(3)]]; };
struct FI { uint4 a [[color(0)]]; int4 b [[color(1)]]; uint2 c [[color(2)]]; };
struct F5 { float4 a [[color(0)]]; float4 b [[color(1)]]; float4 c [[color(2)]];
            float4 d [[color(3)]]; float4 e [[color(4)]]; };
"""
RGBA8_4 = {i: "RGBA8Unorm" for i in range(4)}
FM_FORMATS = {0: "RGBA8Unorm", 1: "RGBA32Uint", 2: "RGBA16Float", 3: "R32Float"}
FM_RT = rts("4,0,4,0", "2,4,4,1", "1,20,4,0", "2,28,1,0")
V4 = "vec4"
MRT_TESTS = [
    mrt_test("mrt_rgba16f", "fragment float4 fs_t(P in [[stage_in]]) { return in.col; }\n",
             {0: "RGBA16Float"}, {0: V4}, "o0 = col;", rts("1,0,4,0")),
    mrt_test("mrt_rg32f", "fragment float4 fs_t(P in [[stage_in]]) { return in.col; }\n",
             {0: "RG32Float"}, {0: V4}, "o0 = col;", rts("2,0,2,0")),
    mrt_test("mrt_srgb", "fragment float4 fs_t(P in [[stage_in]]) { return in.col; }\n",
             {0: "RGBA8Unorm_sRGB"}, {0: V4}, "o0 = col;", rts("10,0,4,0")),
    mrt_test("mrt_rgb10a2", "fragment float4 fs_t(P in [[stage_in]]) { return in.col; }\n",
             {0: "RGB10A2Unorm"}, {0: V4}, "o0 = col;", rts("8,0,4,0")),
    mrt_test("mrt_4", "fragment F4 fs_t(P in [[stage_in]]) { F4 o; o.a = in.col;\n"
             "   o.b = in.col * 2.0; o.c = in.col * 3.0; o.d = in.col * 4.0; return o; }\n",
             RGBA8_4, {i: V4 for i in range(4)},
             "o0 = col; o1 = col * 2.0; o2 = col * 3.0; o3 = col * 4.0;",
             rts("4,0,4,0", "4,4,4,0", "4,8,4,0", "4,12,4,0")),
    mrt_test("mrt_mixed", "fragment FMf fs_t(P in [[stage_in]]) { FMf o; o.a = in.col;\n"
             "   o.b = uint4(in.col * 255.0); o.c = in.col * 3.0; o.d = in.col.x * 4.0; return o; }\n",
             FM_FORMATS, {0: V4, 1: "uvec4", 2: V4, 3: "float"},
             "o0 = col; o1 = uvec4(col * 255.0); o2 = col * 3.0; o3 = col.x * 4.0;", FM_RT),
    mrt_test("mrt_ints", "fragment FI fs_t(P in [[stage_in]]) { FI o; o.a = uint4(in.col * 255.0);\n"
             "   o.b = int4(in.col * 255.0); o.c = uint2(in.col.xy * 1000.0); return o; }\n",
             {0: "RGBA8Uint", 1: "RGBA16Sint", 2: "RG32Uint"}, {0: "uvec4", 1: "ivec4", 2: "uvec2"},
             "o0 = uvec4(col * 255.0); o1 = ivec4(col * 255.0); o2 = uvec2(col.xy * 1000.0);",
             rts("0,0,4,1", "1,4,4,2", "2,12,2,1")),
    mrt_test("mrt_disc4", "fragment F4 fs_t(P in [[stage_in]]) { if (in.col.x > 0.5) discard_fragment();\n"
             "   F4 o; o.a = in.col; o.b = in.col * 2.0; o.c = in.col * 3.0; o.d = in.col * 4.0;\n"
             "   return o; }\n", RGBA8_4, {i: V4 for i in range(4)},
             "if (col.x > 0.5) discard; o0 = col; o1 = col * 2.0; o2 = col * 3.0; o3 = col * 4.0;",
             rts("4,0,4,0", "4,4,4,0", "4,8,4,0", "4,12,4,0")),
    mrt_test("mrt_fetch16f", "fragment float4 fs_t(P in [[stage_in]], float4 d [[color(0)]]) {\n"
             "   return float4(in.col.rgb, d.a); }\n", {0: "RGBA16Float"}, {0: V4}, "o0 = col;",
             rts("1,0,4,0") + ["--fetch", "0:7"]),
    mrt_test("mrt_fetch8i", "fragment int4 fs_t(P in [[stage_in]], int4 d [[color(0)]]) {\n"
             "   return int4(int3(in.col.rgb * 255.0 - 128.0), d.a); }\n", {0: "RGBA8Sint"},
             {0: "ivec4"}, "o0 = ivec4(col * 255.0 - 128.0);", rts("0,0,4,2") + ["--fetch", "0:7"]),
    mrt_test("mrt_fetch4", "fragment FMf fs_t(P in [[stage_in]], float4 a [[color(0)]],\n"
             "      uint4 b [[color(1)]], float4 c [[color(2)]]) { FMf o;\n"
             "   o.a = float4(in.col.rgb, a.a); o.b = uint4(uint3(in.col.rgb * 255.0), b.a);\n"
             "   o.c = float4(in.col.rgb, c.a); o.d = in.col.x; return o; }\n",
             FM_FORMATS, {0: V4, 1: "uvec4", 2: V4, 3: "float"},
             "o0 = col; o1 = uvec4(col * 255.0); o2 = col; o3 = col.x;",
             FM_RT + ["--fetch", "0:7", "--fetch", "1:7", "--fetch", "2:7"]),
    mrt_test("mrt_fetch34", "fragment F5 fs_t(P in [[stage_in]], float4 d [[color(3)]],\n"
             "      float4 e [[color(4)]]) { F5 o; o.a = in.col; o.b = in.col * 2.0;\n"
             "   o.c = in.col * 3.0; o.d = float4(in.col.rgb, d.a); o.e = float4(in.col.rgb, e.a);\n"
             "   return o; }\n", {i: "RGBA8Unorm" for i in range(5)}, {i: V4 for i in range(5)},
             "o0 = col; o1 = col * 2.0; o2 = col * 3.0; o3 = col; o4 = col;",
             rts(*["4,%d,4,0" % (4 * i) for i in range(5)]) + ["--fetch", "3:7", "--fetch", "4:7"]),
]


def apple_pair(name, vs, fs, formats=None):
    src = METAL_HEAD + vs + fs
    import hashlib
    h = hashlib.sha256((src + repr(sorted((formats or {}).items()))).encode()).hexdigest()[:16]
    os.makedirs(CACHE, exist_ok=True)
    paths = [os.path.join(CACHE, "%s-%s.apple.%s" % (name, h, k)) for k in ("vs", "fs")]
    if not all(os.path.exists(p) for p in paths):
        gc = g10test.load_g10_compile()
        msrc = os.path.join(CACHE, "%s-%s.metal" % (name, h))
        with open(msrc, "w") as f:
            f.write(src)
        tmp = os.path.join(CACHE, "%s-%s.exe" % (name, h))
        objs = gc.compile_render(msrc, "vs_t", "fs_t", tmp, color_formats=formats)
        for p, k in zip(paths, ("vertex", "fragment")):
            with open(p, "wb") as f:
                f.write(gc.sections(objs[k])[("__TEXT", "__text")][1])
    return [open(p, "rb").read() for p in paths]


def our_pair(name, vert, frag, xd=()):
    os.makedirs(CACHE, exist_ok=True)
    out = []
    for st, body, head in (("vert", vert, GLSL_VERT_HEAD), ("frag", frag, GLSL_FRAG_HEAD)):
        base = os.path.join(CACHE, "%s.%s" % (name, st))
        with open(base, "w") as f:
            f.write(head + body)
        r = subprocess.run(["glslangValidator", "-V", "--target-env", "vulkan1.2", base,
                            "-o", base + ".spv"], capture_output=True, text=True)
        if r.returncode:
            return "glslang: " + (r.stdout + r.stderr).strip().splitlines()[-1]
        if os.path.exists(base + ".bin"):
            os.unlink(base + ".bin")
        r = subprocess.run([g10test.XD_COMPILE, base + ".spv", "main", base + ".bin", "-v",
                            "--stage", st] + (list(xd) if st == "frag" else []),
                           capture_output=True, text=True)
        with open(base + ".log", "w") as f:
            f.write(r.stderr)
        if r.returncode or not os.path.exists(base + ".bin"):
            lines = [l for l in r.stderr.splitlines() if l.startswith("xd:")]
            return "%s: %s" % (st, (lines or r.stderr.strip().splitlines()[-1:] or ["?"])[0])
        out.append(open(base + ".bin", "rb").read())
    return out


def tiles_str(t):
    return "{%s}" % ", ".join("off %d: F%d %d-bit mask %x [%s]" % (
        k, v[0], v[1], v[2], " ".join("%x" % x for x in v[3])) for k, v in sorted(t.items()))


def floats_close(a, b, ulp):
    if a == b:
        return True
    return g10test.ulp_diff(a, b) <= ulp


def run_test(t, verbose):
    name, ncomp, mvs, mfs, gvs, gfs, sizes, opts = t
    try:
        apple = apple_pair(name, mvs, mfs, opts.get("formats"))
    except Exception as e:  # noqa: BLE001
        return "APPLE-FAIL", str(e)
    ours = our_pair(name, gvs, gfs, opts.get("xd", ()))
    if isinstance(ours, str):
        return "NO-COMPILE", ours
    rng = random.Random(name)
    # fint: small integer-valued floats, exact in any order of evaluation
    val = (lambda: float(rng.randrange(-8, 8))) if opts.get("fint") else \
        (lambda: rng.uniform(-100, 100))
    bufs = [bytearray(struct.pack("<%df" % n, *[val() for _ in range(n)])) for n in sizes]
    ulp = opts.get("ulp", 0)
    udata = None
    if "udata" in opts:
        off, n = opts["udata"]
        udata = (off, struct.pack("<%df" % n, *[val() for _ in range(n)]))
    fudata = udata
    if "uints" in opts:                           # fragment uniforms [(half, [uint32])]
        fudata = [(off, struct.pack("<%dI" % len(v), *v)) for off, v in opts["uints"]]
    # vertex
    try:
        va = g10emu.run_graphics(apple[0], [bytearray(b) for b in bufs], N, g10_len,
                                 udata=udata)
    except Exception as e:  # noqa: BLE001
        return "EMU-APPLE", "vertex: %s" % e
    try:
        vo = g10emu.run_graphics(ours[0], [bytearray(b) for b in bufs], N, g10_len,
                                 udata=udata)
    except Exception as e:  # noqa: BLE001
        return "EMU-OURS", "vertex: %s" % e
    for i in range(N):
        if sorted(va[i].out) != sorted(vo[i].out):
            return "FAIL", "vertex %d: slots %s, ours %s" % (i, sorted(va[i].out), sorted(vo[i].out))
        for k in va[i].out:
            if not floats_close(va[i].out[k], vo[i].out[k], ulp):
                return "FAIL", "vertex %d slot %d: Apple %r, ours %r" % (
                    i, k, g10emu.f32(va[i].out[k]), g10emu.f32(vo[i].out[k]))
    # fragment
    vary = [{1 + j: g10emu.u32f(rng.random() if "formats" in opts else rng.uniform(-100, 100))
             for j in range(ncomp)} for _ in range(N)]
    for v in vary:
        v[0] = g10emu.u32f(1.0)                   # the position's w
        if name == "halfvary":                    # half varyings hold fp16 values
            for j in range(3, 7):
                v[j] = g10emu.u32f(g10emu.f16(g10emu.u16f(g10emu.f32(v[j]))))
    # the fragment slot layout (Apple's): 0 = w if there are varyings, then
    # z if the program reads it, then the varyings
    if opts.get("zflat"):                         # no w (flat only): z at 0
        for v in vary:
            for j in range(ncomp, -1, -1):
                v[j + 1] = v[j]
            v[0] = g10emu.u32f(rng.random())
    if opts.get("z"):
        for v in vary:
            if ncomp == 0:                        # no varyings, no w: z at 0
                v[0] = g10emu.u32f(rng.random())
                continue
            for j in range(ncomp, 0, -1):
                v[j + 1] = v[j]
            v[1] = g10emu.u32f(rng.random())
    fragz = None
    try:
        fa = g10emu.run_graphics(apple[1], [], N, g10_len, vary=vary, fragz=fragz, udata=fudata)
    except Exception as e:  # noqa: BLE001
        return "EMU-APPLE", "fragment: %s" % e
    try:
        fo = g10emu.run_graphics(ours[1], [], N, g10_len, vary=vary, fragz=fragz, udata=fudata)
    except Exception as e:  # noqa: BLE001
        return "EMU-OURS", "fragment: %s" % e
    kept = 0
    for i in range(N):
        if fa[i].keep != fo[i].keep:
            return "FAIL", "fragment %d: keep Apple %d, ours %d" % (i, fa[i].keep, fo[i].keep)
        if not fa[i].keep:
            continue
        kept += 1
        if fa[i].depth != fo[i].depth and not (
                fa[i].depth is not None and fo[i].depth is not None and
                floats_close(fa[i].depth, fo[i].depth, ulp)):
            return "FAIL", "fragment %d: depth Apple %r, ours %r" % (
                i, fa[i].depth and g10emu.f32(fa[i].depth), fo[i].depth and g10emu.f32(fo[i].depth))
        if "formats" in opts:                     # every attachment's store
            ta, to = getattr(fa[i], "tiles", {}), getattr(fo[i], "tiles", {})
            if ta != to:
                return "FAIL", "fragment %d: Apple %s, ours %s" % (i, tiles_str(ta), tiles_str(to))
            continue
        if fa[i].tile is None or fo[i].tile is None:
            return "FAIL", "fragment %d: no tile store (Apple %s, ours %s)" % (
                i, fa[i].tile is not None, fo[i].tile is not None)
        if fa[i].tile_bits != fo[i].tile_bits or len(fa[i].tile) != len(fo[i].tile):
            return "FAIL", "fragment %d: tile format" % i
        for c, (x, y) in enumerate(zip(fa[i].tile, fo[i].tile)):
            if fa[i].tile_bits == 16:
                if x != y:
                    return "FAIL", "fragment %d comp %d: Apple %r, ours %r (fp16)" % (
                        i, c, g10emu.f16(x), g10emu.f16(y))
                continue
            if not floats_close(x, y, ulp):
                return "FAIL", "fragment %d comp %d: Apple %r, ours %r" % (
                    i, c, g10emu.f32(x), g10emu.f32(y))
    return "PASS", "(vs %d vs Apple %d bytes, fs %d vs %d%s)" % (
        len(ours[0]), len(apple[0]), len(ours[1]), len(apple[1]),
        "" if kept == N else "; %d of %d fragments kept" % (kept, N))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("-")]
    verbose = "-v" in sys.argv
    pool = MRT_TESTS if "--mrt" in sys.argv else TESTS + MRT_TESTS if args else TESTS
    tests = [t for t in pool if not args or t[0] in args]
    results = {}
    for t in tests:
        status, why = run_test(t, verbose)
        results[status] = results.get(status, 0) + 1
        print("%-10s %-8s %s" % (status, t[0], why))
    print("\n" + ", ".join("%d %s" % (n, s) for s, n in sorted(results.items())))
    sys.exit(0 if set(results) <= {"PASS"} else 1)


if __name__ == "__main__":
    main()
