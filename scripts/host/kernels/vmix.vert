#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_16bit_storage : require
// position, then a (interpolated twice: noperspective and perspective) and
// a flat pair; declared out of the grouped order the vertex outputs take
struct VIn { float d[8]; };
layout(buffer_reference, std430) readonly buffer VB { VIn v[]; };
layout(push_constant) uniform PC { VB p; } pc;
layout(location = 0) noperspective out float n;
layout(location = 1) flat out vec2 f;
layout(location = 2) out float s;
void main() {
   VIn x = pc.p.v[gl_VertexIndex];
   gl_Position = vec4(x.d[0], x.d[1], x.d[2], x.d[3]);
   n = x.d[4];
   s = x.d[4];
   f = vec2(x.d[5], x.d[6]);
}
