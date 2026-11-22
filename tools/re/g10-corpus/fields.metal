// Field probes: integer sizes, fp/int compare conditions, fp16 forms, 64-bit.
// One operation each on values loaded from fixed indices. tools/re/g10isa.py.
#include <metal_stdlib>
using namespace metal;
#define S2(n, e) kernel void n(device ushort *o [[buffer(0)]], device const ushort *a [[buffer(1)]]) { ushort x = a[0], y = a[1]; o[0] = (e); }
#define FC(n, c) kernel void n(device float *o [[buffer(0)]], device const float *a [[buffer(1)]]) { float x = a[0], y = a[1], z = a[2], w = a[3]; o[0] = (x c y) ? z : w; }
#define UC(n, c) kernel void n(device uint *o [[buffer(0)]], device const uint *a [[buffer(1)]]) { uint x = a[0], y = a[1], z = a[2], w = a[3]; o[0] = (x c y) ? z : w; }
#define IC(n, c) kernel void n(device int *o [[buffer(0)]], device const int *a [[buffer(1)]]) { int x = a[0], y = a[1], z = a[2], w = a[3]; o[0] = (x c y) ? z : w; }
#define H1(n, e) kernel void n(device half *o [[buffer(0)]], device const half *a [[buffer(1)]]) { half x = a[0], y = a[1], z = a[2]; o[0] = (e); }
#define L2(n, e) kernel void n(device ulong *o [[buffer(0)]], device const ulong *a [[buffer(1)]]) { ulong x = a[0], y = a[1]; o[0] = (e); }

S2(k_s_add, x + y)
S2(k_s_mul, x * y)
S2(k_s_and, x & y)
S2(k_s_shl, x << 3)
S2(k_s_sub, x - y)

FC(k_fc_lt, <)
FC(k_fc_le, <=)
FC(k_fc_gt, >)
FC(k_fc_ge, >=)
FC(k_fc_eq, ==)
FC(k_fc_ne, !=)
UC(k_uc_lt, <)
UC(k_uc_le, <=)
UC(k_uc_gt, >)
UC(k_uc_eq, ==)
UC(k_uc_ne, !=)
IC(k_ic_lt, <)
IC(k_ic_ge, >=)
IC(k_ic_gt, >)

H1(k_h_fma, fma(x, y, z))
H1(k_h_min, fmin(x, y))
H1(k_h_rcp, 1.0h / x)
H1(k_h_floor, floor(x) + y)
H1(k_h_sub, x - y)
H1(k_h_imm, x * 0.5h)
kernel void k_h2f(device float *o [[buffer(0)]], device const half *a [[buffer(1)]]) { o[0] = float(a[0]) + float(a[1]); }
kernel void k_f2i(device int *o [[buffer(0)]], device const float *a [[buffer(1)]]) { o[0] = int(a[0]); }
kernel void k_u2h(device half *o [[buffer(0)]], device const uint *a [[buffer(1)]]) { o[0] = half(a[0]); }

L2(k_l_add, x + y)
L2(k_l_mul, x * y)
L2(k_l_shl, x << 5)
kernel void k_umulhi(device uint *o [[buffer(0)]], device const uint *a [[buffer(1)]]) { o[0] = mulhi(a[0], a[1]); }
kernel void k_fneg_mul(device float *o [[buffer(0)]], device const float *a [[buffer(1)]]) { o[0] = -a[0] * a[1]; }
kernel void k_fabs_mul(device float *o [[buffer(0)]], device const float *a [[buffer(1)]]) { o[0] = fabs(a[0]) * fabs(a[1]); }
kernel void k_fnegabs(device float *o [[buffer(0)]], device const float *a [[buffer(1)]]) { o[0] = -fabs(a[0]) + a[1]; }
kernel void k_fma_neg(device float *o [[buffer(0)]], device const float *a [[buffer(1)]]) { o[0] = fma(-a[0], a[1], -a[2]); }
kernel void k_fimm_big(device float *o [[buffer(0)]], device const float *a [[buffer(1)]]) { o[0] = a[0] * 1.234567f; }
kernel void k_iimm_big(device uint *o [[buffer(0)]], device const uint *a [[buffer(1)]]) { o[0] = a[0] + 100000u; }
kernel void k_iimm_neg(device int *o [[buffer(0)]], device const int *a [[buffer(1)]]) { o[0] = a[0] - 3; }
