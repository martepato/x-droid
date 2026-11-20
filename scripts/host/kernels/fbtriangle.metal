// One triangle rasterized by the GPU (compute, one thread per pixel) into the
// phone's framebuffer (1125 x 2346, XRGB8888, 1125 pixels per row): edge
// functions decide coverage, barycentric weights blend red, green and blue
// corners; outside it a dark background.
#include <metal_stdlib>
using namespace metal;

kernel void fbtriangle(device uint *out [[buffer(0)]], uint tid [[thread_position_in_grid]])
{
    float2 p = float2(float(tid % 1125u) + 0.5f, float(tid / 1125u) + 0.5f);
    const float2 a = float2(562.0f, 300.0f);    // top
    const float2 b = float2(1050.0f, 1900.0f);  // bottom right
    const float2 c = float2(75.0f, 1900.0f);    // bottom left
    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    float wa = ((b.x - p.x) * (c.y - p.y) - (b.y - p.y) * (c.x - p.x)) / area;
    float wb = ((c.x - p.x) * (a.y - p.y) - (c.y - p.y) * (a.x - p.x)) / area;
    float wc = 1.0f - wa - wb;
    uint colour;
    if (wa >= 0.0f && wb >= 0.0f && wc >= 0.0f) {
        uint r = uint(wa * 255.0f), g = uint(wb * 255.0f), bl = uint(wc * 255.0f);
        colour = 0xff000000u | (r << 16) | (g << 8) | bl;
    } else {
        colour = 0xff101018u;
    }
    out[tid] = colour;
}
