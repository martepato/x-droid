#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_16bit_storage : require
// twin of vcol.metal's fcol: half4(in.col)
layout(location = 0) in vec4 col;
layout(location = 0) out f16vec4 o;
void main() { o = f16vec4(col); }
