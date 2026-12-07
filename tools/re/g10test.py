#!/usr/bin/env python3
"""Equivalence tests for x-droid's A11 compiler against Apple's.

    tools/re/g10test.py               run every test
    tools/re/g10test.py fmin iadd     tests whose name starts with these
    tools/re/g10test.py -v NAME       also print both disassemblies
    tools/re/g10test.py --names       the test names (for the GPU runs)

Each test kernel is written once (TESTS below: buffer types and a body in
the C subset OpenCL C and Metal share) and generated in both languages.
Apple's compiler compiles the Metal one for applegpu_g10p
(scripts/host/g10-compile.py, results cached by source hash in
.cache/g10test/apple), x-droid's compiler the OpenCL one (clang -> SPIR-V ->
xd_compile, built by scripts/host/build-mesa-mac.sh). Both programs run in
the emulator (tools/re/g10emu.py) on the same random inputs; the output
buffers must match bit for bit (or within the test's ulp tolerance). Apple's
program is the reference for ours, and is itself checked first against the
test's body compiled as host C (ref_binary; a mismatch is reported as
APPLE!=C). So the test checks our compiler and the emulator's reading of
Apple's instructions at the same time; a test whose Apple program the
emulator cannot run is reported as such, never as a pass.
"""

import hashlib
import importlib.util
import os
import random
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)

from g10isa import g10_len          # noqa: E402
import g10emu                        # noqa: E402

CACHE = os.path.join(REPO, ".cache", "g10test")
MESA = os.path.join(REPO, ".cache", "mesa-lineage")
XD_COMPILE = os.path.join(MESA, "build", "src", "xdroid", "compiler", "xd_compile")
LLVM = "/opt/homebrew/opt/llvm/bin"
SPIRV = "/opt/homebrew/opt/spirv-llvm-translator/bin"
N = 64                               # threads per test

# (name, [output type, input types...], body, options)
# body: one or more statements; t is the thread index, o the output, a/b/c
# the inputs. options: dom = input domain ("f" any float in +-100, "fpos"
# positive float, "fint" small integer-valued floats (exact arithmetic in any
# order), "i" any 32-bit, "small" 0..31, "u8"/"u16" ranges),
# ulp = tolerance for float outputs, n = elements per input (default 2N),
# hw_ulp = tolerance on the GPU only (gpu-lab.py xdtest: its rcp, rsqrt, log2
# and exp2 are within 2 ulp of the exact results the emulator computes).
TESTS = [
    ("t_fma",     ["float", "float"], "o[t] = fma(a[t + 64], 3.5f, a[t]);", {}),
    ("fadd",      ["float", "float", "float"], "o[t] = a[t] + b[t];", {}),
    ("fsub",      ["float", "float", "float"], "o[t] = a[t] - b[t];", {}),
    ("fmul",      ["float", "float", "float"], "o[t] = a[t] * b[t];", {}),
    ("ffma",      ["float", "float", "float", "float"], "o[t] = fma(a[t], b[t], c[t]);", {}),
    ("fneg",      ["float", "float"], "o[t] = -a[t];", {}),
    ("fabs",      ["float", "float"], "o[t] = fabs(a[t]);", {}),
    ("fimm",      ["float", "float"], "o[t] = a[t] * 0.75f + 2.0f;", {"rulp": 1}),
    ("fimm32",    ["float", "float"], "o[t] = a[t] * 1.2345f;", {}),
    ("fmin",      ["float", "float", "float"], "o[t] = fmin(a[t], b[t]);", {}),
    ("fmax",      ["float", "float", "float"], "o[t] = fmax(a[t], b[t]);", {}),
    ("fsel_lt",   ["float", "float", "float"], "o[t] = a[t] < b[t] ? 1.0f : 2.0f;", {}),
    ("fsel_ge",   ["float", "float", "float"], "o[t] = a[t] >= b[t] ? a[t] : b[t] * 2.0f;", {}),
    ("fsat",      ["float", "float"], "o[t] = clamp(a[t] * 0.01f, 0.0f, 1.0f);", {}),
    ("ffloor",    ["float", "float"], "o[t] = floor(a[t]);", {}),
    ("frcp",      ["float", "float"], "o[t] = native_recip(a[t]);", {"dom": "fpos", "hw_ulp": 2}),
    ("frsqrt",    ["float", "float"], "o[t] = native_rsqrt(a[t]);", {"dom": "fpos", "rulp": 2, "hw_ulp": 2}),
    ("flog2",     ["float", "float"], "o[t] = native_log2(a[t]);", {"dom": "fpos", "hw_ulp": 2}),
    ("fexp2",     ["float", "float"], "o[t] = native_exp2(a[t] * 0.05f);", {"hw_ulp": 2}),
    ("iadd",      ["int", "int", "int"], "o[t] = a[t] + b[t];", {"dom": "i"}),
    ("isub",      ["int", "int", "int"], "o[t] = a[t] - b[t];", {"dom": "i"}),
    ("iaddimm",   ["int", "int"], "o[t] = a[t] + 1000;", {"dom": "i"}),
    ("imul",      ["int", "int", "int"], "o[t] = a[t] * b[t];", {"dom": "i"}),
    ("imad",      ["int", "int", "int", "int"], "o[t] = a[t] * b[t] + c[t];", {"dom": "i"}),
    # integer division and remainder (NIR's lowering: frcp and umul_high,
    # imadd's 64-bit product); divisors kept non-zero
    ("udiv",      ["uint", "uint", "uint"], "o[t] = a[t] / (b[t] | 1u);", {"dom": "i"}),
    ("urem",      ["uint", "uint", "uint"], "o[t] = a[t] % (b[t] | 1u);", {"dom": "i"}),
    ("sdiv",      ["int", "int", "int"], "o[t] = a[t] / (b[t] | 1);", {"dom": "i"}),
    ("srem",      ["int", "int", "int"], "o[t] = a[t] % (b[t] | 1);", {"dom": "i"}),
    # sine and cosine (sin_pt_1, sin_pt_2; the emulator models both): ours
    # within 2 ulp of Apple's; both reduce x / tau in fp32, so against the
    # exact C value they are only near (rulp)
    ("fsin",      ["float", "float"], "o[t] = native_sin(a[t]);", {"rulp": 20000, "ulp": 2}),
    ("fcos",      ["float", "float"], "o[t] = native_cos(a[t]);", {"rulp": 20000, "ulp": 2}),
    ("iand",      ["uint", "uint", "uint"], "o[t] = a[t] & b[t];", {"dom": "i"}),
    ("ior",       ["uint", "uint", "uint"], "o[t] = a[t] | b[t];", {"dom": "i"}),
    ("ixor",      ["uint", "uint", "uint"], "o[t] = a[t] ^ b[t];", {"dom": "i"}),
    ("inot",      ["uint", "uint"], "o[t] = ~a[t];", {"dom": "i"}),
    ("ishl",      ["uint", "uint"], "o[t] = a[t] << 5;", {"dom": "i"}),
    ("ushr",      ["uint", "uint"], "o[t] = a[t] >> 7;", {"dom": "i"}),
    ("ishr",      ["int", "int"], "o[t] = a[t] >> 9;", {"dom": "i"}),
    ("ishlv",     ["uint", "uint", "uint"], "o[t] = a[t] << (b[t] & 31);", {"dom": "i"}),
    ("ushrv",     ["uint", "uint", "uint"], "o[t] = a[t] >> (b[t] & 31);", {"dom": "i"}),
    ("ishrv",     ["int", "int", "int"], "o[t] = a[t] >> (b[t] & 31);", {"dom": "i"}),
    ("imin",      ["int", "int", "int"], "o[t] = min(a[t], b[t]);", {"dom": "i"}),
    ("umax",      ["uint", "uint", "uint"], "o[t] = max(a[t], b[t]);", {"dom": "i"}),
    ("isel_lt",   ["int", "int", "int"], "o[t] = a[t] < b[t] ? 7 : 9;", {"dom": "i"}),
    ("usel_lt",   ["uint", "uint", "uint"], "o[t] = a[t] < b[t] ? a[t] : b[t] + 3;", {"dom": "i"}),
    ("isel_eq",   ["int", "int", "int"], "o[t] = (a[t] & 3) == (b[t] & 3) ? a[t] : b[t];", {"dom": "i"}),
    ("i2f",       ["float", "int"], "o[t] = (float)a[t];", {"dom": "i"}),
    ("u2f",       ["float", "uint"], "o[t] = (float)a[t];", {"dom": "i"}),
    ("f2i",       ["int", "float"], "o[t] = (int)a[t];", {}),
    ("f2u",       ["uint", "float"], "o[t] = (uint)a[t];", {"dom": "fpos"}),
    ("ld_u8",     ["uint", "uchar"], "o[t] = a[t] + 1;", {"dom": "i"}),
    ("ld_u16",    ["uint", "ushort"], "o[t] = a[t] * 3;", {"dom": "i"}),
    ("st_u8",     ["uchar", "uint"], "o[t] = (uchar)(a[t] >> 3);", {"dom": "i"}),
    ("st_u16",    ["ushort", "uint"], "o[t] = (ushort)(a[t] + 5);", {"dom": "i"}),
    ("vec4",      ["float4", "float4"], "o[t] = a[t] * 2.0f + a[t + 64];", {}),
    ("dot3",      ["float", "float4", "float4"], "o[t] = dot(a[t].xyz, b[t].xyz);", {"rulp": 64, "ulp": 64}),
    ("bfe",       ["uint", "uint"], "o[t] = (a[t] >> 3) & 0xff;", {"dom": "i"}),
    # control flow (divergent within a SIMD group)
    # fp16: Apple's half kernels (corpus k_hadd, k_h_fma, ...) as tests
    ("hadd",      ["half", "half", "half"], "o[t] = a[t] + b[t];", {}),
    ("hsub",      ["half", "half", "half"], "o[t] = a[t] - b[t];", {}),
    ("hmul",      ["half", "half", "half"], "o[t] = a[t] * b[t];", {}),
    ("hfma",      ["half", "half", "half", "half"], "o[t] = fma(a[t], b[t], c[t]);", {}),
    ("himm",      ["half", "half"], "o[t] = a[t] * (half)0.5f + (half)2.0f;", {}),
    ("hmin",      ["half", "half", "half"], "o[t] = fmin(a[t], b[t]);", {}),
    ("hneg",      ["half", "half"], "o[t] = -fabs(a[t]);", {}),
    ("hsel",      ["half", "half", "half"], "o[t] = a[t] < b[t] ? a[t] : b[t] * (half)3.0f;", {}),
    ("f2h",       ["half", "float"], "o[t] = (half)a[t];", {}),
    ("h2f",       ["float", "half", "half"], "o[t] = (float)a[t] + (float)b[t];", {}),
    ("hloop",     ["half", "half"],
     "half x = a[t]; uint n = 0; while (x > (half)1.0f && n < 20) { x = x * (half)0.75f; ++n; } "
     "o[t] = x;", {}),
    # registers above r31 (Apple's code goes to r49 here)
    ("regs48",    ["float4", "float4"],
     "float4 x0 = a[t], x1 = a[t+64], x2 = a[t+128], x3 = a[t+192], x4 = a[t+256], "
     "x5 = a[t+320], x6 = a[t+384], x7 = a[t+448], x8 = a[t+512], x9 = a[t+576], "
     "x10 = a[t+640], x11 = a[t+704]; "
     "float4 s = x0*x11 + x1*x10 + x2*x9 + x3*x8 + x4*x7 + x5*x6; "
     "s += x0*x1*x2*x3 + x4*x5*x6*x7 + x8*x9*x10*x11; "
     "o[t] = s + x0 + x1 + x2 + x3 + x4 + x5 + x6 + x7 + x8 + x9 + x10 + x11;",
     {"n": 768, "dom": "fint"}),
    ("iregs48",   ["uint4", "uint4"],
     "uint4 x0 = a[t], x1 = a[t+64], x2 = a[t+128], x3 = a[t+192], x4 = a[t+256], "
     "x5 = a[t+320], x6 = a[t+384], x7 = a[t+448], x8 = a[t+512], x9 = a[t+576], "
     "x10 = a[t+640], x11 = a[t+704]; "
     "uint4 s = (x0^x11) + (x1|x10) + (x2&x9) + (x3^x8) + (x4|x7) + (x5^x6); "
     "s += (x0+x1+x2+x3) ^ (x4+x5+x6+x7) ^ (x8+x9+x10+x11); "
     "o[t] = s + (x0^x1^x2^x3^x4^x5) + (x6|x7|x8|x9|x10|x11);",
     {"n": 768, "dom": "i"}),
    ("iselimm",   ["uint", "uint"], "o[t] = a[t] < 100u ? 200u : 77u;", {"dom": "u8"}),
    ("iselimm2",  ["uint", "uint"], "o[t] = a[t] < 70u ? 5u : 131u;", {"dom": "u8"}),
    ("iselimm3",  ["uint", "uint"], "o[t] = a[t] == 3u ? 250u : a[t];", {"dom": "small"}),
    ("fselimm",   ["float", "float"], "o[t] = a[t] < 20.0f ? 24.0f : 0.375f;", {}),
    ("if_store",  ["float", "float"],
     "if (a[t] > 0.0f) o[t] = a[t] * 2.0f; else o[t] = -a[t];", {}),
    ("if_only",   ["float", "float"], "o[t] = 1.0f; if (a[t] > 10.0f) o[t] = a[t] * 3.0f;", {}),
    ("if_int",    ["int", "int", "int"],
     "int x = a[t]; if (x < b[t]) { x = x * 3; o[t] = x; } else { o[t] = b[t] - x; }",
     {"dom": "i"}),
    ("nested",    ["float", "float", "float"],
     "float x = a[t]; if (x > 0.0f) { if (b[t] > 0.0f) o[t] = x + b[t]; "
     "else o[t] = x - b[t]; } else o[t] = 0.0f;", {}),
    ("ifelse_f",  ["float", "float"],
     "if (a[t] > 1.0f) o[t] = a[t] * 3.0f; else o[t + 64] = a[t] - 1.0f;", {}),
    ("ifelse_i",  ["int", "int", "int"],
     "if (a[t] < b[t]) o[t] = a[t] + 1; else o[t + 64] = b[t] * 5;", {"dom": "i"}),
    ("nested2",   ["float", "float", "float"],
     "if (a[t] > 0.0f) { if (b[t] > 0.0f) o[t] = 1.0f; else o[t + 64] = 2.0f; } "
     "else o[t + 64] = 3.0f;", {}),
    ("loop_break", ["float", "float"],
     "float s = 0.0f; for (uint i = 0; i < 16; ++i) { float v = a[t + i]; "
     "if (v > 50.0f) break; s += v; } o[t] = s;", {}),
    ("loop_fcond", ["float", "float"],
     "float x = a[t]; uint n = 0; while (x > 1.0f) { x = x * 0.5f; ++n; } o[t] = (float)n;",
     {"dom": "fpos"}),
    ("loop",      ["float", "float", "uint"],
     "float s = 0.0f; for (uint i = 0; i < (b[t] & 7); ++i) s += a[t + i]; o[t] = s;",
     {"dom": ["f", "i"]}),
    ("loop_const", ["float", "float"],
     "float s = 0.0f; for (int i = 0; i < 40; ++i) s = s * 0.5f + a[t + i]; o[t] = s;", {}),
    ("collatz",   ["uint", "uint"],
     "uint x = (a[t] & 0xffff) + 1; uint n = 0; while (x > 1 && n < 50) "
     "{ x = (x & 1) ? 3 * x + 1 : x >> 1; ++n; } o[t] = n;", {"dom": "i"}),
    ("bfins",     ["uint", "uint", "uint"], "o[t] = (a[t] & ~0xff0u) | ((b[t] & 0xff) << 4);", {"dom": "i"}),
]


def _many(ty, n, expr_terms, tail):
    """A body with n live scalars x0..x{n-1} = a[t + 64 i] (register pressure
    above r31 in Apple's code), combined by expr_terms."""
    loads = "%s " % ty + ", ".join("x%d = a[t + %d]" % (i, 64 * i) for i in range(n)) + "; "
    return loads + "%s s = %s; o[t] = s%s;" % (ty, " + ".join(expr_terms), tail)


_N = 40
_SUM = " + " + " + ".join("x%d" % i for i in range(_N))
TESTS += [
    ("sel40", ["float", "float"],
     _many("float", _N, ["(x%d < x%d ? x%d : x%d)" % (i, i + 1, i + 2, i + 3) for i in range(0, _N - 3, 2)] +
           ["fmin(x%d, x%d)" % (i, i + 5) for i in range(0, _N - 5, 3)], _SUM),
     {"n": 64 * _N, "dom": "fint"}),
    ("isel40", ["uint", "uint"],
     _many("uint", _N, ["(x%d < x%d ? x%d : x%d)" % (i, i + 1, i + 2, i + 3) for i in range(0, _N - 3, 2)] +
           ["min(x%d, x%d)" % (i, i + 5) for i in range(0, _N - 5, 3)] +
           ["max(x%d, x%d)" % (i, i + 7) for i in range(1, _N - 7, 4)], _SUM),
     {"n": 64 * _N, "dom": "i"}),
    ("cvt40", ["float", "int"],
     _many("int", _N, ["(int)((float)x%d * 0.5f)" % i for i in range(_N)], ""),
     {"n": 64 * _N, "dom": "small"}),
    ("bf40", ["uint", "uint"],
     _many("uint", _N, ["((x%d >> %d) & %d)" % (i, i % 13 + 1, (1 << (i % 9 + 3)) - 1) for i in range(_N)] +
           ["(x%d << %d)" % (i, i % 7 + 1) for i in range(0, _N, 2)], _SUM),
     {"n": 64 * _N, "dom": "i"}),
    ("spill160", ["uint", "uint"],
     _many("uint", 160, ["x%d * x%d" % (i, 159 - i) for i in range(80)], " + " + " + ".join("x%d" % i for i in range(160))),
     {"n": 64 * 160, "dom": "i"}),
    ("mad40", ["uint", "uint"],
     _many("uint", _N, ["x%d * x%d + x%d" % (i, (i + 7) % _N, (i + 13) % _N) for i in range(_N)], _SUM),
     {"n": 64 * _N, "dom": "i"}),
]

SIZES = {"half": 2, "float": 4, "int": 4, "uint": 4, "uchar": 1, "ushort": 2, "short": 2,
         "char": 1, "float4": 16, "uint4": 16, "int4": 16}


def kname(name):
    return "k_" + name


def cl_source(name, types, body):
    args = ["global %s *o" % types[0]] + ["global const %s *%s" % (ty, "abc"[i])
                                          for i, ty in enumerate(types[1:])]
    pragma = "#pragma OPENCL EXTENSION cl_khr_fp16 : enable\n" if "half" in types else ""
    return ("%skernel void %s(%s)\n{\n   uint t = get_global_id(0);\n   %s\n}\n"
            % (pragma, kname(name), ", ".join(args), body))


def metal_source(name, types, body):
    args = ["device %s *o [[buffer(0)]]" % types[0]]
    args += ["device const %s *%s [[buffer(%d)]]" % (ty, "abc"[i], i + 1)
             for i, ty in enumerate(types[1:])]
    args.append("uint t [[thread_position_in_grid]]")
    # OpenCL's native_ and fp-named functions under Metal's names
    b = (body.replace("native_recip(", "1.0f / (").replace("native_rsqrt(", "rsqrt(")
         .replace("native_log2(", "fast::log2(").replace("native_exp2(", "fast::exp2(")
         .replace("native_sin(", "fast::sin(").replace("native_cos(", "fast::cos("))
    return ("#include <metal_stdlib>\nusing namespace metal;\n"
            "kernel void %s(%s)\n{\n   %s\n}\n" % (kname(name), ", ".join(args), b))


C_PRELUDE = r"""
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned int uint;
typedef unsigned short ushort;
typedef unsigned char uchar;
typedef _Float16 half;
typedef float float4 __attribute__((ext_vector_type(4)));
typedef float float3 __attribute__((ext_vector_type(3)));
typedef float float2 __attribute__((ext_vector_type(2)));
typedef int int4 __attribute__((ext_vector_type(4)));
typedef uint uint4 __attribute__((ext_vector_type(4)));
#define O __attribute__((overloadable)) static
#define kernel static
#define global
static uint g_t;
static uint get_global_id(int d) { (void)d; return g_t; }
O float fabs_(float x) { return fabsf(x); }
O half fabs_(half x) { return (half)fabsf(x); }
#define fabs fabs_
O float fma_(float a, float b, float c) { return fmaf(a, b, c); }
O half fma_(half a, half b, half c) { return (half)fmaf(a, b, c); }
#define fma fma_
O float fmin_(float a, float b) { return fminf(a, b); }
O half fmin_(half a, half b) { return (half)fminf(a, b); }
O float fmax_(float a, float b) { return fmaxf(a, b); }
#define fmin fmin_
#define fmax fmax_
O int min(int a, int b) { return a < b ? a : b; }
O uint min(uint a, uint b) { return a < b ? a : b; }
O float min(float a, float b) { return fminf(a, b); }
O int max(int a, int b) { return a > b ? a : b; }
O uint max(uint a, uint b) { return a > b ? a : b; }
O float max(float a, float b) { return fmaxf(a, b); }
O float clamp(float x, float a, float b) { return fminf(fmaxf(x, a), b); }
O int clamp(int x, int a, int b) { return min(max(x, a), b); }
O uint clamp(uint x, uint a, uint b) { return min(max(x, a), b); }
O float floor_(float x) { return floorf(x); }
#define floor floor_
O float native_recip(float x) { return 1.0f / x; }
O float native_rsqrt(float x) { return 1.0f / sqrtf(x); }
O float native_sin(float x) { return sinf(x); }
O float native_cos(float x) { return cosf(x); }
O float native_log2(float x) { return log2f(x); }
O float native_exp2(float x) { return exp2f(x); }
O float dot(float3 a, float3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
O float dot(float4 a, float4 b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
"""


def ref_binary(tests):
    """The tests' bodies as host C (clang, -O0, no fp contraction): the
    meaning the GPU results must have. Usage: ref NAME N OUT IN..."""
    d = os.path.join(CACHE, "ref")
    os.makedirs(d, exist_ok=True)
    src = [C_PRELUDE]
    for name, types, body, _ in tests:
        src.append(cl_source(name, types, body))
    src.append("int main(int argc, char **argv)\n{\n   unsigned n = atoi(argv[2]);\n"
               "   void *b[4] = {0};\n   size_t sz[4] = {0};\n"
               "   for (int i = 3; i < argc; ++i) {\n"
               "      FILE *f = fopen(argv[i], \"rb\"); fseek(f, 0, SEEK_END);\n"
               "      sz[i - 3] = ftell(f); rewind(f); b[i - 3] = malloc(sz[i - 3] + 64);\n"
               "      fread(b[i - 3], 1, sz[i - 3], f); fclose(f);\n   }\n")
    for name, types, body, _ in tests:
        args = ", ".join("(void *)b[%d]" % i for i in range(len(types)))
        src.append("   if (!strcmp(argv[1], \"%s\")) for (g_t = 0; g_t < n; ++g_t) %s(%s);\n"
                   % (name, kname(name), args))
    src.append("   FILE *f = fopen(argv[3], \"wb\"); fwrite(b[0], 1, sz[0], f); fclose(f);\n"
               "   return 0;\n}\n")
    c = os.path.join(d, "ref.c")
    text = "".join(src)
    exe = os.path.join(d, "ref-" + hashlib.sha256(text.encode()).hexdigest()[:16])
    if not os.path.exists(exe):
        with open(c, "w") as f:
            f.write(text)
        subprocess.run(["/usr/bin/clang", "-O0", "-ffp-contract=off",
                        "-Xclang", "-ffloat16-excess-precision=none", "-w", "-o", exe, c], check=True)
    return exe


def run_ref(exe, name, bufs):
    d = os.path.join(CACHE, "ref")
    paths = []
    for i, b in enumerate(bufs):
        p = os.path.join(d, "buf%d" % i)
        with open(p, "wb") as f:
            f.write(b)
        paths.append(p)
    subprocess.run([exe, name, str(N)] + paths, check=True)
    return open(paths[0], "rb").read()


def load_g10_compile():
    spec = importlib.util.spec_from_file_location(
        "g10_compile", os.path.join(REPO, "scripts", "host", "g10-compile.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def apple_binary(name, src):
    h = hashlib.sha256(src.encode()).hexdigest()[:16]
    d = os.path.join(CACHE, "apple")
    os.makedirs(d, exist_ok=True)
    path = os.path.join(d, "%s-%s.bin" % (name, h))
    if not os.path.exists(path):
        gc = load_g10_compile()
        msrc = os.path.join(d, "%s-%s.metal" % (name, h))
        with open(msrc, "w") as f:
            f.write(src)
        obj = gc.compile_kernel(msrc, kname(name), os.path.join(d, "%s-%s.exe" % (name, h)))
        text = gc.sections(obj)[("__TEXT", "__text")][1]
        with open(path, "wb") as f:
            f.write(text)
    return open(path, "rb").read()


def our_binaries(tests):
    """Compile all tests' OpenCL in one file; {name: bytes or error text}."""
    d = os.path.join(CACHE, "ours")
    os.makedirs(d, exist_ok=True)
    cl = os.path.join(d, "tests.cl")
    with open(cl, "w") as f:
        for name, types, body, _ in tests:
            f.write(cl_source(name, types, body) + "\n")
    # no auto-vectorizing: 40 scalar loads would become a <32 x i32>, which
    # llvm-spirv refuses
    subprocess.run([os.path.join(LLVM, "clang"), "-cl-std=CL2.0", "-target", "spir64", "-O2",
                    "-fno-slp-vectorize", "-fno-vectorize",
                    "-emit-llvm", "-c", "-Xclang", "-finclude-default-header", cl,
                    "-o", cl[:-3] + ".bc"], check=True)
    subprocess.run([os.path.join(SPIRV, "llvm-spirv"), cl[:-3] + ".bc", "-o", cl[:-3] + ".spv"],
                   check=True)
    out = {}
    for name, *_ in tests:
        b = os.path.join(d, name + ".bin")
        if os.path.exists(b):
            os.unlink(b)
        r = subprocess.run([XD_COMPILE, cl[:-3] + ".spv", kname(name), b, "-v"],
                           capture_output=True, text=True)
        with open(os.path.join(d, name + ".log"), "w") as f:
            f.write(r.stderr)
        if r.returncode or not os.path.exists(b):
            lines = [l for l in r.stderr.splitlines() if l.startswith("xd:")]
            lines = lines or [l for l in r.stderr.splitlines() if l.strip()][-1:] or ["?"]
            out[name] = lines[0]
        else:
            out[name] = open(b, "rb").read()
    return out


def gen_inputs(types, opts, rng):
    dom = opts.get("dom", "f")
    n = opts.get("n", 2 * N)
    bufs = [bytearray(n * SIZES[types[0]])]
    doms = dom if isinstance(dom, list) else [dom] * (len(types) - 1)
    for ty, dom in zip(types[1:], doms):
        lanes = 4 if ty.endswith("4") else 1
        base = ty.rstrip("4")
        vals = []
        for _ in range(n * lanes):
            if base == "half":
                vals.append(struct.pack("<e", rng.uniform(0.01, 100) if dom == "fpos"
                                        else rng.uniform(-100, 100)))
                continue
            if base == "float":
                if dom == "fpos":
                    x = rng.uniform(0.01, 100)
                elif dom == "fint":             # small integers: exact in any order
                    x = float(rng.randrange(-8, 8))
                elif dom == "i":
                    x = rng.uniform(-3e9, 3e9)
                else:
                    x = rng.uniform(-100, 100)
                vals.append(struct.pack("<f", x))
            else:
                bits = 8 * SIZES[base]
                v = rng.getrandbits(bits) if dom != "small" else rng.randrange(32)
                vals.append(v.to_bytes(bits // 8, "little"))
        bufs.append(bytearray(b"".join(vals)))
    return bufs


def ulp_diff(x, y, sign=0x80000000):
    def key(u):
        return u if u < sign else sign - u
    return abs(key(x) - key(y))


def compare(types, opts, ref, got):
    base = types[0].rstrip("4")
    if base not in ("float", "half"):
        return ref == got, "" if ref == got else first_diff(ref, got, SIZES[base])
    tol = opts.get("ulp", 0)
    size, fmt, sign = (4, "<II", 0x80000000) if base == "float" else (2, "<HH", 0x8000)
    worst = 0
    for i in range(0, len(ref), size):
        x, y = struct.unpack(fmt, ref[i:i + size] + got[i:i + size])
        if x != y:
            worst = max(worst, ulp_diff(x, y, sign))
    return worst <= tol, ("" if worst <= tol else
                          "max %d ulp; %s" % (worst, first_diff(ref, got, size, f=True)))


def first_diff(ref, got, size, f=False):
    for i in range(0, len(ref), size):
        if ref[i:i + size] != got[i:i + size]:
            if f:
                fmt = "<f" if size == 4 else "<e"
                a, b = struct.unpack(fmt, ref[i:i + size])[0], struct.unpack(fmt, got[i:i + size])[0]
            else:
                a, b = (int.from_bytes(ref[i:i + size], "little"),
                        int.from_bytes(got[i:i + size], "little"))
                a, b = hex(a), hex(b)
            return "element %d: Apple %s, ours %s" % (i // size, a, b)
    return ""


def run(code, bufs):
    bufs = [bytearray(b) for b in bufs]
    g10emu.run_kernel(code, bufs, N, g10_len)
    return bytes(bufs[0])


def main():
    if "--names" in sys.argv:            # for scripts/host/gpu-xdtests.sh
        print(" ".join(t[0] for t in TESTS))
        return
    args = [a for a in sys.argv[1:] if not a.startswith("-")]
    verbose = "-v" in sys.argv
    tests = [t for t in TESTS if not args or any(t[0].startswith(a) for a in args)]
    if not os.path.exists(XD_COMPILE):
        sys.exit("xd_compile missing: run scripts/host/build-mesa-mac.sh")
    subprocess.run(["ninja", "-C", os.path.join(MESA, "build"),
                    "src/xdroid/compiler/xd_compile"], check=True, stdout=subprocess.DEVNULL,
                   # the venv's Python (mako) for a reconfigure after a meson change
                   env=dict(os.environ, PATH=os.path.join(REPO, ".cache/mesa-venv/bin") + ":" +
                            LLVM + ":/opt/homebrew/bin:" + os.environ["PATH"]))
    ours = our_binaries(tests)
    refexe = ref_binary(tests)
    counts = {}
    for name, types, body, opts in tests:
        rng = random.Random(name)
        bufs = gen_inputs(types, opts, rng)
        try:
            apple = apple_binary(name, metal_source(name, types, body))
        except subprocess.CalledProcessError as e:
            status, why = "APPLE-FAIL", str(e)
            apple = None
        if apple is not None:
            try:
                ref = run(apple, bufs)
                host = run_ref(refexe, name, bufs)
                ok, why = compare(types, dict(opts, ulp=opts.get("rulp", 0)), host, ref)
                if not ok:
                    status, why, ref = "APPLE!=C", why.replace("ours", "Apple").replace(
                        "Apple ", "C ", 1), None
            except (g10emu.Unsupported, IndexError, RuntimeError) as e:
                status, why, ref = "EMU-APPLE", str(e), None
        mine = ours[name]
        if apple is None or ref is None:
            pass
        elif isinstance(mine, str):
            status, why = "NO-COMPILE", mine
        else:
            try:
                got = run(mine, bufs)
                ok, why = compare(types, opts, ref, got)
                status = "PASS" if ok else "FAIL"
            except (g10emu.Unsupported, IndexError, RuntimeError) as e:
                status, why = "EMU-OURS", str(e)
        counts[status] = counts.get(status, 0) + 1
        sizes = ""
        if apple is not None and not isinstance(mine, str):
            sizes = " (%d vs Apple %d bytes)" % (len(mine), len(apple))
        print("%-10s %-10s%s %s" % (status, name, sizes, why))
        if verbose:
            from g10dis import disassemble
            if apple is not None:
                print("  Apple:")
                disassemble(apple)
            if not isinstance(mine, str):
                print("  ours:")
                disassemble(mine)
    print("\n" + ", ".join("%d %s" % (v, k) for k, v in sorted(counts.items())))


if __name__ == "__main__":
    main()
