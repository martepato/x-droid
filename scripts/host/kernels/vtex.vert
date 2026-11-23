#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_16bit_storage : require
// twin of vtex.metal's vtex: float4 per vertex = position xy, uv
layout(buffer_reference, std430) readonly buffer F4 { vec4 v[]; };
layout(push_constant) uniform PC { F4 p; } pc;
layout(location = 0) out vec2 uv;
void main() { vec4 x = pc.p.v[gl_VertexIndex]; gl_Position = vec4(x.xy, 0.0, 1.0); uv = x.zw; }
