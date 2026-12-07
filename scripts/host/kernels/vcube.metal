#include <metal_stdlib>
using namespace metal;
// The rotating cube: buffer(0) = the 4x4 model-view-projection matrix, then
// 36 vertices (position xyz, colour rgba); the GPU transforms every vertex.
// The matrix is indexed with vid >> 30 (always 0 here) so the compiler keeps
// its load in the per-vertex code instead of hoisting it into a uniform
// preamble (which the lab does not run yet): same shape as vcol, buffer
// address in u0:u1 only.
struct VIn { packed_float3 pos; packed_float4 col; };
struct Scene { float4x4 mvp[1]; VIn v[36]; };
struct VC { float4 pos [[position]]; float4 col; };
vertex VC vcube(uint vid [[vertex_id]], const device Scene &s [[buffer(0)]]) {
  VC o; o.pos = s.mvp[vid >> 30] * float4(s.v[vid].pos, 1.0); o.col = s.v[vid].col; return o; }
fragment half4 fcol(VC in [[stage_in]]) { return half4(in.col); }
