#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_16bit_storage : require
// clip-space position (x, y, z, w) and a colour per vertex (32 bytes)
struct VIn { float d[8]; };
layout(buffer_reference, std430) readonly buffer VB { VIn v[]; };
layout(push_constant) uniform PC { VB p; } pc;
layout(location = 0) out vec4 col;
void main() {
   VIn x = pc.p.v[gl_VertexIndex];
   gl_Position = vec4(x.d[0], x.d[1], x.d[2], x.d[3]);
   col = vec4(x.d[4], x.d[5], x.d[6], x.d[7]);
}
