#include <metal_stdlib>
using namespace metal;
// Step 3: per-vertex colour. Position and colour from buffer(0) (6 floats
// per vertex: x, y, r, g, b, a), colour interpolated to the fragment shader.
struct VIn { packed_float2 pos; packed_float4 col; };
struct V { float4 pos [[position]]; float4 col; };
vertex V vcol(uint vid [[vertex_id]], const device VIn *v [[buffer(0)]]) {
  V o; o.pos = float4(v[vid].pos, 0.0, 1.0); o.col = v[vid].col; return o; }
fragment half4 fcol(V in [[stage_in]]) { return half4(in.col); }
