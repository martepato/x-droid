#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_16bit_storage : require
// x-droid's compiler's twin of vbuf.metal's vbuf: position = buffer(0)[vertex_id]
layout(buffer_reference, std430) readonly buffer F2 { vec2 v[]; };
layout(push_constant) uniform PC { F2 p; } pc;
void main() { gl_Position = vec4(pc.p.v[gl_VertexIndex], 0.0, 1.0); }
