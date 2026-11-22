#include <metal_stdlib>
using namespace metal;
// Step 2: our own geometry. Positions come from a vertex buffer (buffer 0)
// indexed by vertex_id; vcap is iOS's capture shader (positions from the
// vertex index) for comparison.
struct V { float4 pos [[position]]; };
vertex V vbuf(uint vid [[vertex_id]], const device float2 *p [[buffer(0)]]) {
  V o; o.pos = float4(p[vid], 0.0, 1.0); return o; }
vertex V vcap(uint vid [[vertex_id]]) {
  float2 p[3] = { float2(-0.5, -0.5), float2(0.5, -0.5), float2(0.0, 0.5) };
  V o; o.pos = float4(p[vid], 0.0, 1.0); return o; }
fragment half4 fmain(V in [[stage_in]]) { return half4(1.0h, 0.06h, 0.94h, 1.0h); }
