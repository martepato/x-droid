#version 450
#extension GL_EXT_buffer_reference : require
// The render job's load background program (xdroid-gfx-render.c): each
// pixel of the tile starts as the target's pixel there, read from its
// 8-bit RGBA memory, instead of the clear colour. Push constants = the
// background's uniforms: words 0-2 the background state iOS loads (u0-u2),
// the target's address at byte 16, its pitch in pixels at 24 (linear),
// (width - 1) | (height - 1) << 16 at 28, the mode at 32: bit 0 twiddled,
// bit 1 red in byte 0 (RGBA8; else BGRA8), bits 8-12 the smaller side's
// log2 (twiddled: its padded power of two), bit 16 the wider side is x.
// Tiles cover whole 32x32 blocks, past the image's right and bottom edges:
// those pixels read the edge (reading past the buffer faulted the GPU at
// 1125x2436).
//
// Twiddled: the y and x bits interleave, y first, as long as both have
// bits; then the longer side's bits follow (iOS's twiddle order).
layout(buffer_reference, std430) readonly buffer Px { uint p[]; };
layout(push_constant) uniform PC { uvec4 bg; Px img; uint stride_px; uint last; uint mode; } pc;
layout(location = 0) out vec4 o;

uint spread(uint v) {
   v &= 0xffffu;
   v = (v | (v << 8)) & 0x00ff00ffu;
   v = (v | (v << 4)) & 0x0f0f0f0fu;
   v = (v | (v << 2)) & 0x33333333u;
   return (v | (v << 1)) & 0x55555555u;
}

void main() {
   uvec2 q = min(uvec2(gl_FragCoord.xy), uvec2(pc.last & 0xffffu, pc.last >> 16));
   uint i;
   if ((pc.mode & 1u) != 0u) {
      uint m = (pc.mode >> 8) & 31u, lo = (1u << m) - 1u;
      uint hi = ((pc.mode & 0x10000u) != 0u ? q.x : q.y) >> m;
      i = spread(q.y & lo) | (spread(q.x & lo) << 1) | (hi << (2u * m));
   } else {
      i = q.y * pc.stride_px + q.x;
   }
   uint v = pc.img.p[i];
   uint rs = (pc.mode & 2u) != 0u ? 0u : 16u;
   o = vec4(float((v >> rs) & 255u), float((v >> 8) & 255u), float((v >> (16u - rs)) & 255u),
            float(v >> 24)) * (1.0 / 255.0);
}
