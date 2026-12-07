// Arithmetic: one operation each, on values loaded from fixed indices
// (no thread index, so no address arithmetic around it). tools/re/g10isa.py.
#include <metal_stdlib>
using namespace metal;
#define F2(n, e) kernel void n(device float *o [[buffer(0)]], device const float *a [[buffer(1)]]) { float x = a[0], y = a[1]; o[0] = (e); }
#define F3(n, e) kernel void n(device float *o [[buffer(0)]], device const float *a [[buffer(1)]]) { float x = a[0], y = a[1], z = a[2]; o[0] = (e); }
#define U2(n, e) kernel void n(device uint *o [[buffer(0)]], device const uint *a [[buffer(1)]]) { uint x = a[0], y = a[1]; o[0] = (e); }
#define I2(n, e) kernel void n(device int *o [[buffer(0)]], device const int *a [[buffer(1)]]) { int x = a[0], y = a[1]; o[0] = (e); }
#define H2(n, e) kernel void n(device half *o [[buffer(0)]], device const half *a [[buffer(1)]]) { half x = a[0], y = a[1]; o[0] = (e); }

kernel void k_stop(device uint *o [[buffer(0)]]) { }
kernel void k_store_1(device uint *o [[buffer(0)]]) { o[0] = 1; }
kernel void k_store_big(device uint *o [[buffer(0)]]) { o[0] = 0x12345678; }
kernel void k_store_idx3(device uint *o [[buffer(0)]]) { o[3] = 7; }
kernel void k_copy(device uint *o [[buffer(0)]], device const uint *a [[buffer(1)]]) { o[0] = a[0]; }
kernel void k_copy_idx5(device uint *o [[buffer(0)]], device const uint *a [[buffer(1)]]) { o[2] = a[5]; }

F2(k_fadd, x + y)
F2(k_fadd_imm, x + 3.5f)
F2(k_fsub, x - y)
F2(k_fmul, x * y)
F2(k_fmul_imm, x * 0.25f)
F3(k_ffma, fma(x, y, z))
F2(k_fneg_add, -x + y)
F2(k_fabs_add, fabs(x) + y)
F2(k_fmin, fmin(x, y))
F2(k_fmax, fmax(x, y))
F2(k_fsat, saturate(x + y))
F2(k_floor, floor(x) + y)
F2(k_rcp, 1.0f / x)
F2(k_rsqrt, rsqrt(x))
F2(k_sqrt, sqrt(x))
F2(k_exp2, exp2(x))
F2(k_log2, log2(x))
F2(k_sin, sin(x))
F2(k_fsel, x < y ? x : y + 1.0f)

U2(k_iadd, x + y)
U2(k_iadd_imm, x + 7u)
U2(k_isub, x - y)
U2(k_imul, x * y)
U2(k_imad, x * y + 5u)
U2(k_and, x & y)
U2(k_or, x | y)
U2(k_xor, x ^ y)
U2(k_not, ~x)
U2(k_shl, x << y)
U2(k_shl_imm, x << 3)
U2(k_shr, x >> y)
I2(k_asr, x >> y)
U2(k_umin, min(x, y))
U2(k_umax, max(x, y))
I2(k_imin, min(x, y))
U2(k_usel, x < y ? 11u : 22u)
U2(k_popcount, popcount(x))
U2(k_clz, clz(x))
U2(k_bitrev, reverse_bits(x))
U2(k_extract, extract_bits(x, 3, 5))

kernel void k_f2u(device uint *o [[buffer(0)]], device const float *a [[buffer(1)]]) { o[0] = uint(a[0]); }
kernel void k_u2f(device float *o [[buffer(0)]], device const uint *a [[buffer(1)]]) { o[0] = float(a[0]); }
kernel void k_i2f(device float *o [[buffer(0)]], device const int *a [[buffer(1)]]) { o[0] = float(a[0]); }
kernel void k_f2h(device half *o [[buffer(0)]], device const float *a [[buffer(1)]]) { o[0] = half(a[0]); }
H2(k_hadd, x + y)
H2(k_hmul, x * y)
