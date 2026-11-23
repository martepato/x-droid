#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_16bit_storage : require
// a constant colour, as the lab's colour_pixel_shader with XD_DRAW_COLOR=1,0.06,0.94,1
layout(location = 0) out f16vec4 o;
void main() { o = f16vec4(1.0, 0.06, 0.94, 1.0); }
