#include <metal_stdlib>
using namespace metal;
// Step 3b: a texture sampled through a uv varying (x, y, u, v per vertex in buffer 0).
struct VT { float4 pos [[position]]; float2 uv; };
vertex VT vtex(uint vid [[vertex_id]], const device float4 *v [[buffer(0)]]) {
  VT o; o.pos = float4(v[vid].xy, 0.0, 1.0); o.uv = v[vid].zw; return o; }
fragment half4 ftex(VT in [[stage_in]], texture2d<half> t [[texture(0)]],
                    sampler s [[sampler(0)]]) { return t.sample(s, in.uv); }
