#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_16bit_storage : require
layout(location = 0) noperspective in float n;
layout(location = 1) flat in vec2 f;
layout(location = 2) in float s;
layout(location = 0) out f16vec4 o;
void main() { o = f16vec4(vec4(s, n, f.x, f.y)); }
