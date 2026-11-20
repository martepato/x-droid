// Calibration image for the framebuffer (1125 x 2346, assumed XRGB2101010):
// quadrants red (top left), green (top right), blue (bottom left), white
// (bottom right); a 40-pixel black cross through the centre; a 16-pixel
// yellow frame at the edges.
#include <metal_stdlib>
using namespace metal;

kernel void fbcal(device uint *out [[buffer(0)]], uint tid [[thread_position_in_grid]])
{
    uint x = tid % 1136u, y = tid / 1136u;
    const uint R = 0x3ffu << 20, G = 0x3ffu << 10, B = 0x3ffu;
    uint c;
    if (x < 16u || x >= 1109u || y < 16u || y >= 2330u)
        c = R | G;                                   // yellow frame
    else if ((x >= 542u && x < 582u) || (y >= 1153u && y < 1193u))
        c = 0u;                                      // black cross
    else if (y < 1173u)
        c = x < 562u ? R : G;
    else
        c = x < 562u ? B : (R | G | B);
    out[tid] = x < 1125u ? c : 0u;
}
