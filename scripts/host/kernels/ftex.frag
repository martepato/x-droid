#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_16bit_storage : require
// twin of vtex.metal's ftex: t.sample(s, in.uv) as half4
layout(set = 0, binding = 0) uniform sampler2D t;
layout(location = 0) in vec2 uv;
layout(location = 0) out f16vec4 o;
void main() { o = f16vec4(texture(t, uv)); }
