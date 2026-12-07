// Render pipelines: vertex and fragment programs (fs_X with vs_X, or
// vs_default). One BGRA8Unorm colour attachment. tools/re/g10isa.py.
#include <metal_stdlib>
using namespace metal;

struct V { float4 pos [[position]]; float2 uv; float4 col; };
struct VH { float4 pos [[position]]; half4 col; };

vertex V vs_default(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {
	V v; v.pos = p[vid]; v.uv = p[vid].xy; v.col = p[vid + 3]; return v; }

fragment float4 fs_const() { return float4(0.25, 0.5, 0.75, 1.0); }
fragment float4 fs_col(V in [[stage_in]]) { return in.col; }
fragment float4 fs_uv(V in [[stage_in]]) { return float4(in.uv, 0, 1); }
fragment float4 fs_mul(V in [[stage_in]]) { return in.col * float4(in.uv, 1, 1); }
fragment float4 fs_discard(V in [[stage_in]]) { if (in.uv.x < 0.5) discard_fragment(); return in.col; }
fragment float4 fs_tex(V in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {
	return t.sample(s, in.uv); }
fragment float4 fs_texmul(V in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {
	return t.sample(s, in.uv) * in.col; }
fragment float4 fs_uniform(V in [[stage_in]], constant float4 &c [[buffer(0)]]) { return in.col * c; }
fragment float4 fs_fragcoord(V in [[stage_in]]) { return float4(in.pos.xy * 0.001, in.pos.z, 1); }
fragment float4 fs_frontface(V in [[stage_in]], bool f [[front_facing]]) { return f ? in.col : float4(1); }
fragment half4 fs_half(VH in [[stage_in]]) { return in.col * half4(0.5h); }

vertex VH vs_half(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]]) {
	VH v; v.pos = p[vid]; v.col = half4(p[vid + 3]); return v; }

vertex V vs_mvp(uint vid [[vertex_id]], device const float4 *p [[buffer(0)]], constant float4x4 &m [[buffer(1)]]) {
	V v; v.pos = m * p[vid]; v.uv = p[vid].xy; v.col = p[vid + 3]; return v; }
fragment float4 fs_mvp(V in [[stage_in]]) { return in.col; }

vertex V vs_instance(uint vid [[vertex_id]], uint iid [[instance_id]], device const float4 *p [[buffer(0)]]) {
	V v; v.pos = p[vid] + float4(iid, 0, 0, 0); v.uv = 0; v.col = 1; return v; }
fragment float4 fs_instance(V in [[stage_in]]) { return in.col; }
