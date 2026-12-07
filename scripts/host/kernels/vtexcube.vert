#version 450
#extension GL_EXT_buffer_reference : require
// the lab's cube with texture coordinates instead of colours (xd-draw show-tex):
// Scene { float4x4 mvp[1]; VT v[36]; }, VT = packed float3 position, float2 uv
struct VT { float d[5]; };
layout(buffer_reference, std430) readonly buffer Scene { mat4 mvp[1]; VT v[]; };
layout(push_constant) uniform PC { Scene s; } pc;
layout(location = 0) out vec2 uv;
void main() {
   VT x = pc.s.v[gl_VertexIndex];
   gl_Position = pc.s.mvp[gl_VertexIndex >> 30] * vec4(x.d[0], x.d[1], x.d[2], 1.0);
   uv = vec2(x.d[3], x.d[4]);
}
