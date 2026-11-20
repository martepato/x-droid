// A test image for the phone's framebuffer (1125 x 2346, XRGB8888, stride
// 4500 bytes = 1125 pixels): one thread per pixel, out[tid] = colour(x, y).
#include <metal_stdlib>
using namespace metal;

kernel void fbpattern(device uint *out [[buffer(0)]], uint tid [[thread_position_in_grid]])
{
    uint x = tid % 1125u;
    uint y = tid / 1125u;
    uint r = (x * 255u) / 1124u;
    uint g = (y * 255u) / 2345u;
    uint b = ((x / 75u) + (y / 75u)) & 1u ? 0xc0u : 0x40u;
    out[tid] = 0xff000000u | (r << 16) | (g << 8) | b;
}
