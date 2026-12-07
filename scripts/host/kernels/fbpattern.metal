// A test image for the phone's framebuffer (1125 x 2346, XRGB2101010: red
// bits 20-29, green 10-19, blue 0-9; stride 4544 bytes = 1136 pixels, 1125 visible): one
// thread per pixel, out[tid] = colour(x, y).
#include <metal_stdlib>
using namespace metal;

kernel void fbpattern(device uint *out [[buffer(0)]], uint tid [[thread_position_in_grid]])
{
    uint x = tid % 1136u;
    uint y = tid / 1136u;
    uint r = (x * 1023u) / 1124u;
    uint g = (y * 1023u) / 2345u;
    uint b = ((x / 75u) + (y / 75u)) & 1u ? 0x300u : 0x100u;
    out[tid] = x < 1125u ? ((r << 20) | (g << 10) | b) : 0u;
}
