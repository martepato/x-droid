#version 450
#extension GL_EXT_buffer_reference : require
// The render job's load background program (xdroid-gfx-render.c): each
// pixel of the tile starts as the target's pixel there, read from its
// linear XRGB8888 memory, instead of the clear colour. Push constants =
// the background's uniforms: words 0-2 the background state iOS loads
// (u0-u2), the target's address at byte 16, its pitch in pixels at 24,
// (width - 1) | (height - 1) << 16 at 28. Tiles cover whole 32x32 blocks,
// past the image's right and bottom edges: those pixels read the edge
// (reading past the buffer faulted the GPU at 1125x2436).
layout(buffer_reference, std430) readonly buffer Px { uint p[]; };
layout(push_constant) uniform PC { uvec4 bg; Px img; uint stride_px; uint last; } pc;
layout(location = 0) out vec4 o;
void main() {
   uvec2 q = min(uvec2(gl_FragCoord.xy), uvec2(pc.last & 0xffffu, pc.last >> 16));
   uint v = pc.img.p[q.y * pc.stride_px + q.x];
   o = vec4(float((v >> 16) & 255u), float((v >> 8) & 255u), float(v & 255u),
            float(v >> 24)) * (1.0 / 255.0);
}
