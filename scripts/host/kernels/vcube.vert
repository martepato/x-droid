#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_16bit_storage : require
// twin of vcube.metal's vcube: Scene { float4x4 mvp[1]; VIn v[36]; }, VIn = packed
// float3 position, packed float4 colour (28 bytes); position = mvp * (pos, 1)
struct VIn { float d[7]; };
layout(buffer_reference, std430) readonly buffer Scene { mat4 mvp[1]; VIn v[]; };
layout(push_constant) uniform PC { Scene s; } pc;
layout(location = 0) out vec4 col;
void main() {
   VIn x = pc.s.v[gl_VertexIndex];
   gl_Position = pc.s.mvp[gl_VertexIndex >> 30] * vec4(x.d[0], x.d[1], x.d[2], 1.0);
   col = vec4(x.d[3], x.d[4], x.d[5], x.d[6]);
}
