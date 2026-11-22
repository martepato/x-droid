// Memory, special registers, control flow and synchronisation. tools/re/g10isa.py.
#include <metal_stdlib>
using namespace metal;

kernel void k_tid(device uint *o [[buffer(0)]], uint t [[thread_position_in_grid]]) { o[t] = t; }
kernel void k_tid_y(device uint *o [[buffer(0)]], uint2 t [[thread_position_in_grid]]) { o[0] = t.y; }
kernel void k_lid(device uint *o [[buffer(0)]], uint t [[thread_position_in_threadgroup]]) { o[0] = t; }
kernel void k_tgid(device uint *o [[buffer(0)]], uint t [[threadgroup_position_in_grid]]) { o[0] = t; }
kernel void k_ld_u8(device uint *o [[buffer(0)]], device const uchar *a [[buffer(1)]]) { o[0] = a[3]; }
kernel void k_ld_u16(device uint *o [[buffer(0)]], device const ushort *a [[buffer(1)]]) { o[0] = a[3]; }
kernel void k_ld_v2(device uint2 *o [[buffer(0)]], device const uint2 *a [[buffer(1)]]) { o[0] = a[1]; }
kernel void k_ld_v4(device uint4 *o [[buffer(0)]], device const uint4 *a [[buffer(1)]]) { o[0] = a[1]; }
kernel void k_st_u8(device uchar *o [[buffer(0)]], device const uint *a [[buffer(1)]]) { o[5] = uchar(a[0]); }
kernel void k_st_u16(device ushort *o [[buffer(0)]], device const uint *a [[buffer(1)]]) { o[5] = ushort(a[0]); }
kernel void k_ld_var(device uint *o [[buffer(0)]], device const uint *a [[buffer(1)]], device const uint *i [[buffer(2)]]) { o[0] = a[i[0]]; }
kernel void k_const(device uint *o [[buffer(0)]], constant uint *c [[buffer(1)]]) { o[0] = c[0] + c[1]; }
kernel void k_tg(device uint *o [[buffer(0)]], uint t [[thread_position_in_threadgroup]]) {
	threadgroup uint s[64]; s[t] = t; threadgroup_barrier(mem_flags::mem_threadgroup); o[t] = s[63 - t]; }
kernel void k_atomic(device atomic_uint *o [[buffer(0)]]) { atomic_fetch_add_explicit(o, 1u, memory_order_relaxed); }
kernel void k_if(device uint *o [[buffer(0)]], device const uint *a [[buffer(1)]], uint t [[thread_position_in_grid]]) {
	if (a[t] > 5u) o[t] = 1u; }
kernel void k_ifelse(device uint *o [[buffer(0)]], device const uint *a [[buffer(1)]], uint t [[thread_position_in_grid]]) {
	uint v; if (a[t] > 5u) v = a[t] * 3u; else v = a[t] + 9u; o[t] = v; }
kernel void k_loop(device uint *o [[buffer(0)]], device const uint *a [[buffer(1)]]) {
	uint s = 0; for (uint i = 0; i < a[0]; i++) s += a[i + 1]; o[0] = s; }
kernel void k_simd_sum(device uint *o [[buffer(0)]], device const uint *a [[buffer(1)]], uint t [[thread_position_in_grid]]) {
	o[t] = simd_sum(a[t]); }
kernel void k_ballot(device uint *o [[buffer(0)]], device const uint *a [[buffer(1)]], uint t [[thread_position_in_grid]]) {
	o[t] = (uint)(uint64_t)simd_ballot(a[t] > 3u); }
kernel void k_tex(device float4 *o [[buffer(0)]], texture2d<float> tx [[texture(0)]], uint2 t [[thread_position_in_grid]]) {
	o[0] = tx.read(t); }
kernel void k_sample(device float4 *o [[buffer(0)]], texture2d<float> tx [[texture(0)]], sampler s [[sampler(0)]], device const float2 *c [[buffer(1)]]) {
	o[0] = tx.sample(s, c[0]); }
