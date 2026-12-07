// SPDX-License-Identifier: MIT
/*
 * gles-test: OpenGL ES through Mesa on the phone, with x-droid's gallium
 * driver for the A11 (docs/MESA-G10.md, stage 3). Written for OpenGL ES 2.0
 * on the phase-1 Linux; it asks for an ES 2 context and gets the driver's
 * ES 3.0 one since Mesa 0111, and it also runs next to Android
 * (scripts/host/gl-android.sh).
 *
 *   gles-test clear [OUT.rgba]   clear a 64x64 pbuffer, read it back
 *   gles-test tri VERTS.f32 [OUT.rgba]
 *                                draw the floats (x, y pairs, a triangle
 *                                list) with a GLSL ES 1.00 pair: position
 *                                from an attribute, a constant colour
 *                                (1, 0.06, 0.94, 1: the lab's plain mode)
 *
 *   gles-test suite [OUT.rgba]   the cube scene drawn several ways (indexed
 *                                with 8- and 16-bit indices, normalized
 *                                byte colours and short positions, split
 *                                draws from a first vertex, uniform
 *                                arrays past 128 bytes, two passes (the
 *                                second loading the first's pixels), the colour split
 *                                across several varyings, depth tested
 *                                instead of culled, blended quads (against
 *                                the blend worked out on the CPU)); each must
 *                                equal the reference drawn with floats,
 *                                not indexed; OUT gets the reference
 *   gles-test tex                textured quads against sampling worked out
 *                                on the CPU: sizes (non-power-of-two, not
 *                                square), formats, wrap modes, filters,
 *                                mip levels, glGenerateMipmap, two
 *                                samplers, eight texture units
 *   gles-test queries            occlusion queries (ES 3.0's any samples
 *                                passed) against what each must answer
 *   gles-test prim               primitive types: strips and fans against
 *                                lists, lines (GL's rule), line strips and
 *                                loops against lines, points
 *   gles-test demo SECONDS [/dev/dri/card1]
 *                                show's display path with the latest
 *                                slices in one scene: two interpenetrating
 *                                cubes without culling (the depth test
 *                                sorts them; the colour through two
 *                                varyings), then glFlush (a second render
 *                                pass, loading the first's pixels) and a
 *                                translucent band blended over them
 *   gles-test demo-shot OUT [T [W H]]
 *                                one demo frame (360x780) read back
 *   gles-test perf [NAME...]     frame times of typical workloads (clears,
 *                                passes, quads, draw calls, instancing,
 *                                primitive restart, vertices, fill, uploads,
 *                                blits, copies, mipmaps, 4x MSAA) on a
 *                                PERF_SIZE target (1125x2436), for at least
 *                                PERF_SECONDS (2) each; docs/MESA-G10.md
 *                                "Performance"
 *   gles-test load-check [FRAMES] loading passes into two alternating
 *                                framebuffers, each frame checked
 *   gles-test scissor | offset | uniforms | builtins | points | limits |
 *             rtformats | tilecheck | cube SIZE nearest|linear|trilinear
 *             [OPTS] [map] | msaazs | msrtt | msstencil | mswedge | msspos
 *                                further checks, each described at its
 *                                "---- NAME:" comment below (scissored
 *                                draws, glPolygonOffset, uniforms past the
 *                                registers, built-in variables, points,
 *                                the queryable limits, ES 3.0's render
 *                                target formats, a tile's raw bytes, cube
 *                                maps, and 4x multisampling: depth,
 *                                render to texture, stencil-then-cover,
 *                                thin wedges, sample positions)
 *   gles-test showcase SECONDS [/dev/dri/card1]
 *   gles-test showcase-shot OUT [T W H]
 *                                every feature on one screen, ten animated
 *                                panels; or one frame of it read back
 *   gles-test show SECONDS [/dev/dri/card1]
 *                                a GLSL spinning cube on the whole screen:
 *                                the display's two XRGB8888 dumb buffers
 *                                imported as EGL images
 *                                (EGL_EXT_image_dma_buf_import) and bound
 *                                as framebuffer objects' colour buffers
 *                                (GL_OES_EGL_image), one page flip per frame
 *
 * EGL on the surfaceless platform (EGL_MESA_platform_surfaceless: Mesa
 * finds the render node itself), a GLES2 context and a 64x64 pbuffer.
 * Prints what EGL and GL report and the first pixels; OUT gets the 64x64
 * RGBA pixels as glReadPixels returns them (bottom row first).
 *
 * Built by "scripts/host/build-mesa-phone.sh gl" against Mesa's libEGL and
 * libGLESv2 (musl, dynamic).
 */

#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <sys/ioctl.h>
#include <time.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include "drm-uapi/drm.h"
#include "drm-uapi/drm_fourcc.h"
#include "drm-uapi/drm_mode.h"

#define W 64
#define H 64

/* a crash: the fault address, pc and lr as library + offset (for llvm-symbolizer on the Mac) */
static void where(const char *what, unsigned long a)
{
   FILE *m = fopen("/proc/self/maps", "r");
   char line[512];
   unsigned long lo, hi, off;
   char path[256];

   while (m && fgets(line, sizeof(line), m)) {
      path[0] = 0;
      if (sscanf(line, "%lx-%lx %*s %lx %*s %*s %255s", &lo, &hi, &off, path) >= 3 && a >= lo &&
          a < hi) {
         fprintf(stderr, "gles-test: %s %#lx = %s + %#lx\n", what, a, path, a - lo + off);
         fclose(m);
         return;
      }
   }
   fprintf(stderr, "gles-test: %s %#lx\n", what, a);
   if (m)
      fclose(m);
}

static void crashed(int sig, siginfo_t *si, void *uc_)
{
   ucontext_t *uc = uc_;

   fprintf(stderr, "gles-test: signal %d at address %p\n", sig, si->si_addr);
   where("pc", uc->uc_mcontext.pc);
   where("lr", uc->uc_mcontext.regs[30]);
   /* the frame-pointer chain: {previous fp, return address} records */
   unsigned long *fp = (unsigned long *)uc->uc_mcontext.regs[29];
   for (int i = 0; i < 16 && fp && ((unsigned long)fp & 7) == 0; ++i) {
      where("frame", fp[1]);
      fp = (unsigned long *)fp[0];
   }
   _exit(128 + sig);
}

static void die(const char *what)
{
   fprintf(stderr, "gles-test: %s (EGL error %#x, GL error %#x)\n", what, eglGetError(),
           glGetError());
   exit(1);
}

static GLuint shader(GLenum type, const char *src)
{
   GLuint s = glCreateShader(type);
   GLint ok;
   char log[1024];

   glShaderSource(s, 1, &src, NULL);
   glCompileShader(s);
   glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
   if (!ok) {
      glGetShaderInfoLog(s, sizeof(log), NULL, log);
      fprintf(stderr, "gles-test: shader: %s\n", log);
      exit(1);
   }
   return s;
}

/* ---- tex: texturing against sampling worked out on the CPU ---- */

/* a texture's texels as floats, and how GL samples them (2D, level 0 or a
 * given level's array) */
struct ref_tex {
   int w, h;
   const float *t; /* rgba per texel, row 0 first (t = 0) */
   GLint wrap_s, wrap_t;
};

static int ref_wrap(int i, int n, GLint mode)
{
   if (mode == GL_REPEAT)
      return ((i % n) + n) % n;
   if (mode == GL_MIRRORED_REPEAT) {
      int p = ((i % (2 * n)) + 2 * n) % (2 * n);
      return p < n ? p : 2 * n - 1 - p;
   }
   return i < 0 ? 0 : i >= n ? n - 1 : i;
}

static void ref_texel(const struct ref_tex *r, int x, int y, float *o)
{
   x = ref_wrap(x, r->w, r->wrap_s);
   y = ref_wrap(y, r->h, r->wrap_t);
   memcpy(o, r->t + 4 * (y * r->w + x), 16);
}

static void ref_sample(const struct ref_tex *r, float u, float v, int linear, float *o)
{
   float x = u * r->w, y = v * r->h;
   if (!linear) {
      ref_texel(r, (int)floorf(x), (int)floorf(y), o);
      return;
   }
   x -= 0.5f;
   y -= 0.5f;
   int x0 = (int)floorf(x), y0 = (int)floorf(y);
   float fx = x - x0, fy = y - y0, a[4], b[4], c[4], d[4];
   ref_texel(r, x0, y0, a);
   ref_texel(r, x0 + 1, y0, b);
   ref_texel(r, x0, y0 + 1, c);
   ref_texel(r, x0 + 1, y0 + 1, d);
   for (int k = 0; k < 4; ++k)
      o[k] = (a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy;
}

static unsigned char to8(float f)
{
   return f <= 0 ? 0 : f >= 1 ? 255 : (unsigned char)(f * 255.0f + 0.5f);
}

static GLuint tex_vbo;

/* a program sampling `nt` textures t0.. at v_uv; `body` sets gl_FragColor */
static GLuint tex_prog(int nt, const char *body)
{
   char fs[2048];
   int n = snprintf(fs, sizeof(fs), "precision mediump float;\nvarying vec2 v_uv;\n");
   for (int i = 0; i < nt; ++i)
      n += snprintf(fs + n, sizeof(fs) - n, "uniform sampler2D t%d;\n", i);
   snprintf(fs + n, sizeof(fs) - n, "void main() { %s }\n", body);
   GLuint p = glCreateProgram();
   GLint ok;
   glAttachShader(p, shader(GL_VERTEX_SHADER,
                            "attribute vec2 a_pos;\nattribute vec2 a_uv;\nvarying vec2 v_uv;\n"
                            "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); v_uv = a_uv; }\n"));
   glAttachShader(p, shader(GL_FRAGMENT_SHADER, fs));
   glBindAttribLocation(p, 0, "a_pos");
   glBindAttribLocation(p, 1, "a_uv");
   glLinkProgram(p);
   glGetProgramiv(p, GL_LINK_STATUS, &ok);
   if (!ok)
      die("link (tex)");
   glUseProgram(p);
   for (int i = 0; i < nt; ++i) {
      char name[8];
      snprintf(name, sizeof(name), "t%d", i);
      glUniform1i(glGetUniformLocation(p, name), i);
   }
   return p;
}

/* the viewport covered by a quad with texture coordinates u0..u1, v0..v1 */
static void tex_quad(float u0, float v0, float u1, float v1)
{
   const float q[24] = { -1, -1, u0, v0, 1, -1, u1, v0, 1, 1, u1, v1,
                         -1, -1, u0, v0, 1, 1, u1, v1, -1, 1, u0, v1 };
   glBindBuffer(GL_ARRAY_BUFFER, tex_vbo);
   glBufferData(GL_ARRAY_BUFFER, sizeof(q), q, GL_STREAM_DRAW);
   glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
   glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
   glEnableVertexAttribArray(0);
   glEnableVertexAttribArray(1);
   glDrawArrays(GL_TRIANGLES, 0, 6);
}

static GLuint mk_tex(int unit, int w, int h, GLenum fmt, GLenum type, const void *data,
                     GLint minf, GLint magf, GLint ws, GLint wt)
{
   GLuint t;
   glGenTextures(1, &t);
   glActiveTexture(GL_TEXTURE0 + unit);
   glBindTexture(GL_TEXTURE_2D, t);
   glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
   glTexImage2D(GL_TEXTURE_2D, 0, fmt, w, h, 0, fmt, type, data);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minf);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magf);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, ws);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wt);
   return t;
}

static int tex_bad;

/* the vw x vh viewport's RGB against exp (RGBA bytes, bottom row first) */
static void tex_check(const char *name, int vw, int vh, const unsigned char *exp, int tol)
{
   static unsigned char got[W * H * 4];
   int off = 0, worst = 0, first = -1;
   glReadPixels(0, 0, vw, vh, GL_RGBA, GL_UNSIGNED_BYTE, got);
   for (int i = 0; i < vw * vh; ++i) {
      int d = 0;
      for (int k = 0; k < 3; ++k)
         d = d > abs(got[4 * i + k] - exp[4 * i + k]) ? d : abs(got[4 * i + k] - exp[4 * i + k]);
      worst = worst > d ? worst : d;
      if (d > tol) {
         off++;
         if (first < 0)
            first = i;
      }
   }
   printf("tex: %-40s %s (%d of %d pixels off, worst %d/255)\n", name,
          off ? "DIFFERS" : worst ? "within tolerance" : "identical", off, vw * vh, worst);
   if (off)
      printf("   first at (%d,%d): got %02x%02x%02x, want %02x%02x%02x\n", first % vw, first / vw,
             got[4 * first], got[4 * first + 1], got[4 * first + 2], exp[4 * first],
             exp[4 * first + 1], exp[4 * first + 2]);
   tex_bad += off != 0;
}

/* the reference image of a quad over vw x vh sampling r at u0..u1, v0..v1
 * (alpha: the texel's alpha into r, g, b, as the alpha shader does) */
static void tex_expect(unsigned char *exp, int vw, int vh, const struct ref_tex *r, float u0,
                       float v0, float u1, float v1, int linear, int alpha)
{
   for (int y = 0; y < vh; ++y)
      for (int x = 0; x < vw; ++x) {
         float o[4];
         ref_sample(r, u0 + (u1 - u0) * (x + 0.5f) / vw, v0 + (v1 - v0) * (y + 0.5f) / vh,
                    linear, o);
         for (int k = 0; k < 3; ++k)
            exp[4 * (y * vw + x) + k] = to8(alpha ? o[3] : o[k]);
         exp[4 * (y * vw + x) + 3] = 255;
      }
}

static void tex_case(const char *name, const struct ref_tex *r, int vw, int vh, float u0,
                     float v0, float u1, float v1, int linear, int alpha, int tol)
{
   static unsigned char exp[W * H * 4];
   glViewport(0, 0, vw, vh);
   glClear(GL_COLOR_BUFFER_BIT);
   tex_quad(u0, v0, u1, v1);
   tex_expect(exp, vw, vh, r, u0, v0, u1, v1, linear, alpha);
   tex_check(name, vw, vh, exp, tol);
}

static float pat(int x, int y, int k)
{
   static const int m[4][3] = { { 37, 11, 5 }, { 13, 29, 3 }, { 7, 17, 41 }, { 23, 5, 19 } };
   return ((x * m[k][0] + y * m[k][1] + (x ^ y) * m[k][2]) & 255) / 255.0f;
}

static int cube_check(int size, const char *mode, int highp, int computed, int map);

static int tex_suite(void)
{
   static unsigned char rgba[64 * 64 * 4], exp[W * H * 4];
   static float f[64 * 64 * 4];
   GLuint rgb_p, a_p;
   char name[64];

   glGenBuffers(1, &tex_vbo);
   glClearColor(0, 0, 0, 1);
   rgb_p = tex_prog(1, "gl_FragColor = vec4(texture2D(t0, v_uv).rgb, 1.0);");
   a_p = tex_prog(1, "gl_FragColor = vec4(texture2D(t0, v_uv).aaa, 1.0);");

   /* sizes, 1:1 and nearest: every texel exact */
   static const int sizes[][2] = { { 37, 23 }, { 32, 8 }, { 8, 32 }, { 64, 64 }, { 5, 3 },
                                   { 1, 1 } };
   for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
      int w = sizes[s][0], h = sizes[s][1];
      for (int y = 0; y < h; ++y)
         for (int x = 0; x < w; ++x)
            for (int k = 0; k < 4; ++k) {
               f[4 * (y * w + x) + k] = to8(pat(x, y, k)) / 255.0f;
               rgba[4 * (y * w + x) + k] = to8(pat(x, y, k));
            }
      GLuint t = mk_tex(0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba, GL_NEAREST, GL_NEAREST,
                        GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE);
      struct ref_tex r = { w, h, f, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE };
      snprintf(name, sizeof(name), "RGBA8 %dx%d, nearest, rgb", w, h);
      glUseProgram(rgb_p);
      tex_case(name, &r, w, h, 0, 0, 1, 1, 0, 0, 0);
      snprintf(name, sizeof(name), "RGBA8 %dx%d, nearest, alpha", w, h);
      glUseProgram(a_p);
      tex_case(name, &r, w, h, 0, 0, 1, 1, 0, 1, 0);
      glDeleteTextures(1, &t);
   }

   /* formats (16x16, 1:1): GL's unpacking, each component to 8 bits */
   static const struct { const char *n; GLenum fmt, type; } fm[] = {
      { "RGB565", GL_RGB, GL_UNSIGNED_SHORT_5_6_5 },
      { "RGBA4444", GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4 },
      { "RGBA5551", GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1 },
      { "LUMINANCE", GL_LUMINANCE, GL_UNSIGNED_BYTE },
      { "ALPHA", GL_ALPHA, GL_UNSIGNED_BYTE },
      { "LUMINANCE_ALPHA", GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE },
      { "RGB888", GL_RGB, GL_UNSIGNED_BYTE },
   };
   for (unsigned i = 0; i < sizeof(fm) / sizeof(fm[0]); ++i) {
      const int w = 16, h = 16;
      static unsigned char data[16 * 16 * 4];
      for (int y = 0; y < h; ++y)
         for (int x = 0; x < w; ++x) {
            float *o = f + 4 * (y * w + x);
            unsigned v = (unsigned)(x * 4111 + y * 7577 + (x ^ y) * 389) * 2654435761u >> 16;
            unsigned b0 = v & 255, b1 = v >> 8 & 255, b2 = (v * 7) >> 3 & 255;
            unsigned short *s16 = (unsigned short *)data + (y * w + x);
            switch (i) {
            case 0: *s16 = v; o[0] = (v >> 11) / 31.0f; o[1] = (v >> 5 & 63) / 63.0f;
                    o[2] = (v & 31) / 31.0f; o[3] = 1; break;
            case 1: *s16 = v; o[0] = (v >> 12) / 15.0f; o[1] = (v >> 8 & 15) / 15.0f;
                    o[2] = (v >> 4 & 15) / 15.0f; o[3] = (v & 15) / 15.0f; break;
            case 2: *s16 = v; o[0] = (v >> 11) / 31.0f; o[1] = (v >> 6 & 31) / 31.0f;
                    o[2] = (v >> 1 & 31) / 31.0f; o[3] = v & 1; break;
            case 3: data[y * w + x] = b0; o[0] = o[1] = o[2] = b0 / 255.0f; o[3] = 1; break;
            case 4: data[y * w + x] = b0; o[0] = o[1] = o[2] = 0; o[3] = b0 / 255.0f; break;
            case 5: data[2 * (y * w + x)] = b0; data[2 * (y * w + x) + 1] = b1;
                    o[0] = o[1] = o[2] = b0 / 255.0f; o[3] = b1 / 255.0f; break;
            case 6: data[3 * (y * w + x)] = b0; data[3 * (y * w + x) + 1] = b1;
                    data[3 * (y * w + x) + 2] = b2; o[0] = b0 / 255.0f; o[1] = b1 / 255.0f;
                    o[2] = b2 / 255.0f; o[3] = 1; break;
            }
         }
      GLuint t = mk_tex(0, w, h, fm[i].fmt, fm[i].type, data, GL_NEAREST, GL_NEAREST,
                        GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE);
      struct ref_tex r = { w, h, f, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE };
      snprintf(name, sizeof(name), "%s 16x16, rgb", fm[i].n);
      glUseProgram(rgb_p);
      tex_case(name, &r, w, h, 0, 0, 1, 1, 0, 0, 1);
      snprintf(name, sizeof(name), "%s 16x16, alpha", fm[i].n);
      glUseProgram(a_p);
      tex_case(name, &r, w, h, 0, 0, 1, 1, 0, 1, 1);
      glDeleteTextures(1, &t);
   }

   /* wrapping: coordinates -1..2, two pixels per texel */
   static const GLint wraps[][2] = { { GL_REPEAT, GL_MIRRORED_REPEAT },
                                     { GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE },
                                     { GL_CLAMP_TO_EDGE, GL_REPEAT } };
   static const int wsz[][2] = { { 8, 8 }, { 6, 5 } };
   glUseProgram(rgb_p);
   for (unsigned s = 0; s < 2; ++s)
      for (unsigned i = 0; i < 3; ++i) {
         int w = wsz[s][0], h = wsz[s][1];
         for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
               for (int k = 0; k < 4; ++k) {
                  f[4 * (y * w + x) + k] = to8(pat(x * 9, y * 13, k)) / 255.0f;
                  rgba[4 * (y * w + x) + k] = to8(pat(x * 9, y * 13, k));
               }
         GLuint t = mk_tex(0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba, GL_NEAREST, GL_NEAREST,
                           wraps[i][0], wraps[i][1]);
         struct ref_tex r = { w, h, f, wraps[i][0], wraps[i][1] };
         static const char *wn[] = { "repeat/mirror", "mirror/clamp", "clamp/repeat" };
         snprintf(name, sizeof(name), "wrap %s, %dx%d", wn[i], w, h);
         tex_case(name, &r, 6 * w, 6 * h, -1, -1, 2, 2, 0, 0, 0);
         glDeleteTextures(1, &t);
      }

   /* filtering */
   {
      const int w = 4, h = 4;
      for (int i = 0; i < w * h * 4; ++i) {
         rgba[i] = (unsigned char)(i * 53 + 17);
         f[i] = rgba[i] / 255.0f;
      }
      GLuint t = mk_tex(0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba, GL_LINEAR, GL_LINEAR,
                        GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE);
      struct ref_tex r = { w, h, f, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE };
      tex_case("linear magnification 4x4 -> 64x64", &r, 64, 64, 0, 0, 1, 1, 1, 0, 3);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
      r.wrap_s = r.wrap_t = GL_REPEAT;
      tex_case("linear magnification, repeat", &r, 64, 64, 0, 0, 1, 1, 1, 0, 3);
      glDeleteTextures(1, &t);
   }
   {
      const int w = 40, h = 40;
      for (int y = 0; y < h; ++y)
         for (int x = 0; x < w; ++x)
            for (int k = 0; k < 4; ++k) {
               f[4 * (y * w + x) + k] = to8(pat(x, y, k)) / 255.0f;
               rgba[4 * (y * w + x) + k] = to8(pat(x, y, k));
            }
      struct ref_tex r = { w, h, f, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE };
      GLuint t = mk_tex(0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba, GL_NEAREST, GL_LINEAR,
                        GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE);
      tex_case("minified 40->16, min nearest, mag linear", &r, 16, 16, 0, 0, 1, 1, 0, 0, 0);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      tex_case("minified 40->16, min linear, mag nearest", &r, 16, 16, 0, 0, 1, 1, 1, 0, 3);
      glDeleteTextures(1, &t);
   }

   /* mipmaps: each level its own colour */
   {
      static const unsigned char lc[6][4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 },
                                              { 0, 0, 255, 255 }, { 255, 255, 0, 255 },
                                              { 0, 255, 255, 255 }, { 255, 0, 255, 255 } };
      GLuint t;
      glGenTextures(1, &t);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, t);
      for (int l = 0; l < 6; ++l) {
         int s = 32 >> l;
         for (int i = 0; i < s * s; ++i)
            memcpy(rgba + 4 * i, lc[l], 4);
         glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA, s, s, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
      }
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      static const GLint mf[] = { GL_NEAREST_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_LINEAR };
      for (int m = 0; m < 2; ++m)
         for (int l = 0; l < 4; ++l) {
            int s = 32 >> l;
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mf[m]);
            glViewport(0, 0, s, s);
            glClear(GL_COLOR_BUFFER_BIT);
            tex_quad(0, 0, 1, 1);
            for (int i = 0; i < s * s; ++i)
               memcpy(exp + 4 * i, lc[l], 4);
            snprintf(name, sizeof(name), "mip level %d (32 -> %d), %s", l, s,
                     m ? "trilinear" : "nearest");
            tex_check(name, s, s, exp, 3);
         }
      glDeleteTextures(1, &t);
   }
   /* glGenerateMipmap: level 2 = two rounds of 2x2 averages */
   {
      const int w = 32, h = 32;
      static float l1[16 * 16 * 4];
      for (int y = 0; y < h; ++y)
         for (int x = 0; x < w; ++x)
            for (int k = 0; k < 4; ++k)
               rgba[4 * (y * w + x) + k] = to8(pat(x, y, k));
      GLuint t = mk_tex(0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba, GL_NEAREST_MIPMAP_NEAREST,
                        GL_NEAREST, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE);
      glGenerateMipmap(GL_TEXTURE_2D);
      for (int y = 0; y < 16; ++y)
         for (int x = 0; x < 16; ++x)
            for (int k = 0; k < 4; ++k) {
               int s = 0;
               for (int j = 0; j < 4; ++j)
                  s += rgba[4 * ((2 * y + j / 2) * w + 2 * x + j % 2) + k];
               l1[4 * (y * 16 + x) + k] = to8(s / (4 * 255.0f)) / 255.0f;
            }
      for (int y = 0; y < 8; ++y)
         for (int x = 0; x < 8; ++x) {
            for (int k = 0; k < 4; ++k) {
               float s = 0;
               for (int j = 0; j < 4; ++j)
                  s += l1[4 * ((2 * y + j / 2) * 16 + 2 * x + j % 2) + k];
               exp[4 * (y * 8 + x) + k] = to8(s / 4);
            }
         }
      glViewport(0, 0, 8, 8);
      glClear(GL_COLOR_BUFFER_BIT);
      tex_quad(0, 0, 1, 1);
      tex_check("glGenerateMipmap, level 2 (32 -> 8)", 8, 8, exp, 1);
      glDeleteTextures(1, &t);
   }

   /* two textures, two samplers: t0 nearest/clamp, t1 at 3x the
    * coordinates with repeat */
   {
      static float f1[4 * 4 * 4];
      static unsigned char d1[4 * 4 * 4];
      for (int y = 0; y < 8; ++y)
         for (int x = 0; x < 8; ++x)
            for (int k = 0; k < 4; ++k) {
               rgba[4 * (y * 8 + x) + k] = to8(pat(x, y, k));
               f[4 * (y * 8 + x) + k] = rgba[4 * (y * 8 + x) + k] / 255.0f;
            }
      for (int i = 0; i < 64; ++i) {
         d1[i] = (unsigned char)(i * 97 + 31);
         f1[i] = d1[i] / 255.0f;
      }
      GLuint t0 = mk_tex(0, 8, 8, GL_RGBA, GL_UNSIGNED_BYTE, rgba, GL_NEAREST, GL_NEAREST,
                         GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE);
      GLuint t1 = mk_tex(1, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, d1, GL_NEAREST, GL_NEAREST,
                         GL_REPEAT, GL_REPEAT);
      GLuint p = tex_prog(2, "gl_FragColor = vec4(texture2D(t0, v_uv).rg, "
                             "texture2D(t1, v_uv * 3.0).b, 1.0);");
      struct ref_tex r0 = { 8, 8, f, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE };
      struct ref_tex r1 = { 4, 4, f1, GL_REPEAT, GL_REPEAT };
      glViewport(0, 0, 48, 48);
      glClear(GL_COLOR_BUFFER_BIT);
      tex_quad(0, 0, 1, 1);
      for (int y = 0; y < 48; ++y)
         for (int x = 0; x < 48; ++x) {
            float a[4], b[4], u = (x + 0.5f) / 48, v = (y + 0.5f) / 48;
            ref_sample(&r0, u, v, 0, a);
            ref_sample(&r1, 3 * u, 3 * v, 0, b);
            exp[4 * (y * 48 + x)] = to8(a[0]);
            exp[4 * (y * 48 + x) + 1] = to8(a[1]);
            exp[4 * (y * 48 + x) + 2] = to8(b[2]);
         }
      tex_check("two textures, two samplers", 48, 48, exp, 0);
      glDeleteProgram(p);
      glDeleteTextures(1, &t0);
      glDeleteTextures(1, &t1);
      glActiveTexture(GL_TEXTURE0);
   }
   /* eight texture units, 1x1 each: every one shows in some channel */
   {
      GLuint t[8];
      unsigned char c[8][4];
      for (int i = 0; i < 8; ++i) {
         c[i][0] = (unsigned char)(20 + 29 * i);
         c[i][1] = (unsigned char)(250 - 27 * i);
         c[i][2] = (unsigned char)(90 + 17 * i);
         c[i][3] = 255;
         t[i] = mk_tex(i, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, c[i], GL_NEAREST, GL_NEAREST,
                       GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE);
      }
      static const char *bodies[3] = {
         "gl_FragColor = vec4(texture2D(t0, v_uv).r, texture2D(t1, v_uv).g, "
         "texture2D(t2, v_uv).b, 1.0) + 0.0 * (texture2D(t3, v_uv) + texture2D(t4, v_uv) + "
         "texture2D(t5, v_uv) + texture2D(t6, v_uv) + texture2D(t7, v_uv));",
         "gl_FragColor = vec4(texture2D(t3, v_uv).r, texture2D(t4, v_uv).g, "
         "texture2D(t5, v_uv).b, 1.0) + 0.0 * (texture2D(t0, v_uv) + texture2D(t1, v_uv) + "
         "texture2D(t2, v_uv) + texture2D(t6, v_uv) + texture2D(t7, v_uv));",
         "gl_FragColor = vec4(texture2D(t6, v_uv).r, texture2D(t7, v_uv).g, "
         "texture2D(t0, v_uv).b, 1.0) + 0.0 * (texture2D(t1, v_uv) + texture2D(t2, v_uv) + "
         "texture2D(t3, v_uv) + texture2D(t4, v_uv) + texture2D(t5, v_uv));",
      };
      static const int src[3][3] = { { 0, 1, 2 }, { 3, 4, 5 }, { 6, 7, 0 } };
      for (int b = 0; b < 3; ++b) {
         GLuint p = tex_prog(8, bodies[b]);
         glViewport(0, 0, 8, 8);
         glClear(GL_COLOR_BUFFER_BIT);
         tex_quad(0, 0, 1, 1);
         for (int i = 0; i < 64; ++i)
            for (int k = 0; k < 3; ++k)
               exp[4 * i + k] = c[src[b][k]][k];
         snprintf(name, sizeof(name), "eight units, textures %d %d %d", src[b][0], src[b][1],
                  src[b][2]);
         tex_check(name, 8, 8, exp, 0);
         glDeleteProgram(p);
      }
      glDeleteTextures(8, t);
      glActiveTexture(GL_TEXTURE0);
   }
   /* cube maps: each face's texels through GL's face directions, 1:1
    * (8x8: faces 128-byte aligned; 64x64: 16 KiB faces) */
   static const char *dirs[6] = { "vec3(1.0, -tc, -sc)", "vec3(-1.0, -tc, sc)",
                                  "vec3(sc, 1.0, tc)", "vec3(sc, -1.0, -tc)",
                                  "vec3(sc, -tc, 1.0)", "vec3(-sc, -tc, -1.0)" };
   static const int csz[2] = { 8, 64 };
   for (int s = 0; s < 2; ++s) {
      const int w = csz[s];
      static float cf[6][64 * 64 * 4];
      GLuint t;
      glGenTextures(1, &t);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_CUBE_MAP, t);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      for (int fc = 0; fc < 6; ++fc) {
         for (int y = 0; y < w; ++y)
            for (int x = 0; x < w; ++x)
               for (int k = 0; k < 4; ++k) {
                  rgba[4 * (y * w + x) + k] = to8(pat(x + 11 * fc, y + 7 * fc, k));
                  cf[fc][4 * (y * w + x) + k] = rgba[4 * (y * w + x) + k] / 255.0f;
               }
         glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + fc, 0, GL_RGBA, w, w, 0, GL_RGBA,
                      GL_UNSIGNED_BYTE, rgba);
      }
      glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      for (int fc = 0; fc < 6; ++fc) {
         char fs[512];
         snprintf(fs, sizeof(fs),
                  "precision mediump float;\nvarying vec2 v_uv;\nuniform samplerCube c;\n"
                  "void main() { float sc = 2.0 * v_uv.x - 1.0, tc = 2.0 * v_uv.y - 1.0;\n"
                  "gl_FragColor = vec4(textureCube(c, %s).rgb, 1.0); }\n", dirs[fc]);
         GLuint p = glCreateProgram();
         GLint ok;
         glAttachShader(p, shader(GL_VERTEX_SHADER,
                                  "attribute vec2 a_pos;\nattribute vec2 a_uv;\nvarying vec2 v_uv;\n"
                                  "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); v_uv = a_uv; }\n"));
         glAttachShader(p, shader(GL_FRAGMENT_SHADER, fs));
         glBindAttribLocation(p, 0, "a_pos");
         glBindAttribLocation(p, 1, "a_uv");
         glLinkProgram(p);
         glGetProgramiv(p, GL_LINK_STATUS, &ok);
         if (!ok)
            die("link (cube)");
         glUseProgram(p);
         glUniform1i(glGetUniformLocation(p, "c"), 0);
         struct ref_tex r = { w, w, cf[fc], GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE };
         static const char *fn[6] = { "+X", "-X", "+Y", "-Y", "+Z", "-Z" };
         snprintf(name, sizeof(name), "cube %dx%d, face %s", w, w, fn[fc]);
         tex_case(name, &r, w, w, 0, 0, 1, 1, 0, 0, 0);
         glDeleteProgram(p);
      }
      glDeleteTextures(1, &t);
   }
   /* a non-square, not power-of-two chain with every level given: level l
    * (5x17 -> 2x8 -> 1x4 ...) sampled 1:1 */
   {
      GLuint t;
      static float lf[5][5 * 17 * 4];
      glGenTextures(1, &t);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, t);
      for (int l = 0; l < 5; ++l) {
         int w = 5 >> l ? 5 >> l : 1, h = 17 >> l ? 17 >> l : 1;
         for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
               for (int k = 0; k < 4; ++k) {
                  rgba[4 * (y * w + x) + k] = to8(pat(x + 3 * l, y + 5 * l, k));
                  lf[l][4 * (y * w + x) + k] = rgba[4 * (y * w + x) + k] / 255.0f;
               }
         glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
      }
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glUseProgram(rgb_p);
      for (int l = 1; l < 3; ++l) {
         int w = 5 >> l ? 5 >> l : 1, h = 17 >> l;
         struct ref_tex r = { w, h, lf[l], GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE };
         snprintf(name, sizeof(name), "level %d of a 5x17 chain (%dx%d)", l, w, h);
         tex_case(name, &r, w, h, 0, 0, 1, 1, 0, 0, 0);
      }
      glDeleteTextures(1, &t);
   }

   /* drawing into textures: a gradient (v_uv, 0.5) into a level or face,
    * read back, then sampled 1:1 into the window */
   {
      GLuint grad = tex_prog(0, "gl_FragColor = vec4(v_uv, 0.5, 1.0);");
      GLuint fbo;
      glGenFramebuffers(1, &fbo);
      struct { const char *n; GLenum target, fmt; int w, h, level, split; } rt[] = {
         { "RGBA8 37x23", GL_TEXTURE_2D, GL_RGBA, 37, 23, 0, 0 },
         { "RGBA8 37x23, two passes (the second loads)", GL_TEXTURE_2D, GL_RGBA, 37, 23, 0, 1 },
         { "RGBA8 64x64, level 1", GL_TEXTURE_2D, GL_RGBA, 64, 64, 1, 0 },
         { "RGBA8 64x64, level 2, two passes", GL_TEXTURE_2D, GL_RGBA, 64, 64, 2, 1 },
         { "BGRA8 24x40", GL_TEXTURE_2D, 0x80E1 /* GL_BGRA_EXT */, 24, 40, 0, 0 },
         { "BGRA8 24x40, two passes", GL_TEXTURE_2D, 0x80E1, 24, 40, 0, 1 },
         { "cube 16x16, face +Y", GL_TEXTURE_CUBE_MAP_POSITIVE_Y, GL_RGBA, 16, 16, 0, 0 },
      };
      for (unsigned i = 0; i < sizeof(rt) / sizeof(rt[0]); ++i) {
         GLuint t;
         int lw = rt[i].w >> rt[i].level, lh = rt[i].h >> rt[i].level;
         int cube = rt[i].target != GL_TEXTURE_2D;
         GLenum bt = cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
         glGenTextures(1, &t);
         glActiveTexture(GL_TEXTURE0);
         glBindTexture(bt, t);
         memset(rgba, 0x40, sizeof(rgba));
         /* the whole chain when drawing into a level (a complete texture) */
         for (int f = 0; f < (cube ? 6 : 1); ++f)
            for (int l = 0; l == 0 || (rt[i].level && ((rt[i].w | rt[i].h) >> l)); ++l)
               glTexImage2D(cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + f : GL_TEXTURE_2D, l,
                            rt[i].fmt, rt[i].w >> l ? rt[i].w >> l : 1,
                            rt[i].h >> l ? rt[i].h >> l : 1, 0, rt[i].fmt, GL_UNSIGNED_BYTE, rgba);
         glTexParameteri(bt, GL_TEXTURE_MIN_FILTER,
                         rt[i].level ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST);
         glTexParameteri(bt, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
         glTexParameteri(bt, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
         glTexParameteri(bt, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
         glBindFramebuffer(GL_FRAMEBUFFER, fbo);
         glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, rt[i].target, t,
                                rt[i].level);
         GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
         if (st != GL_FRAMEBUFFER_COMPLETE) {
            printf("tex: %-40s DIFFERS (framebuffer incomplete %#x)\n", rt[i].n, st);
            tex_bad++;
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteTextures(1, &t);
            continue;
         }
         glUseProgram(grad);
         glViewport(0, 0, lw, lh);
         glClearColor(0.25f, 0.5f, 0.75f, 1);
         glClear(GL_COLOR_BUFFER_BIT);
         glClearColor(0, 0, 0, 1);
         for (int y = 0; y < lh; ++y)
            for (int x = 0; x < lw; ++x) {
               unsigned char *e = exp + 4 * (y * lw + x);
               e[0] = to8((x + 0.5f) / lw);
               e[1] = to8((y + 0.5f) / lh);
               e[2] = 128;
               e[3] = 255;
            }
         if (rt[i].split) {
            /* the left half, a readback ending the pass, then the right */
            const float q[24] = { -1, -1, 0, 0, 0, -1, 0.5f, 0, 0, 1, 0.5f, 1,
                                  -1, -1, 0, 0, 0, 1, 0.5f, 1, -1, 1, 0, 1 };
            unsigned char px[4];
            glBindBuffer(GL_ARRAY_BUFFER, tex_vbo);
            glBufferData(GL_ARRAY_BUFFER, sizeof(q), q, GL_STREAM_DRAW);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
            glEnableVertexAttribArray(0);
            glEnableVertexAttribArray(1);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
            const float q2[24] = { 0, -1, 0.5f, 0, 1, -1, 1, 0, 1, 1, 1, 1,
                                   0, -1, 0.5f, 0, 1, 1, 1, 1, 0, 1, 0.5f, 1 };
            glBufferData(GL_ARRAY_BUFFER, sizeof(q2), q2, GL_STREAM_DRAW);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            /* pixels of an odd width's middle column: the halves meet at
             * lw / 2, inside it; leave them to whichever half drew them */
         } else {
            tex_quad(0, 0, 1, 1);
         }
         snprintf(name, sizeof(name), "into %s, read back", rt[i].n);
         tex_check(name, lw, lh, exp, 1);
         glBindFramebuffer(GL_FRAMEBUFFER, 0);
         /* sampled into the window */
         glViewport(0, 0, lw, lh);
         glClear(GL_COLOR_BUFFER_BIT);
         if (cube) {
            GLuint p = glCreateProgram();
            GLint ok;
            glAttachShader(p, shader(GL_VERTEX_SHADER,
                                     "attribute vec2 a_pos;\nattribute vec2 a_uv;\nvarying vec2 v_uv;\n"
                                     "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); v_uv = a_uv; }\n"));
            glAttachShader(p, shader(GL_FRAGMENT_SHADER,
                                     "precision mediump float;\nvarying vec2 v_uv;\nuniform samplerCube c;\n"
                                     "void main() { float sc = 2.0 * v_uv.x - 1.0, tc = 2.0 * v_uv.y - 1.0;\n"
                                     "gl_FragColor = vec4(textureCube(c, vec3(sc, 1.0, tc)).rgb, 1.0); }\n"));
            glBindAttribLocation(p, 0, "a_pos");
            glBindAttribLocation(p, 1, "a_uv");
            glLinkProgram(p);
            glGetProgramiv(p, GL_LINK_STATUS, &ok);
            if (!ok)
               die("link (cube rt)");
            glUseProgram(p);
            tex_quad(0, 0, 1, 1);
            glDeleteProgram(p);
         } else {
            glUseProgram(rgb_p);
            tex_quad(0, 0, 1, 1);
         }
         snprintf(name, sizeof(name), "into %s, sampled", rt[i].n);
         tex_check(name, lw, lh, exp, 1);
         glDeleteTextures(1, &t);
      }
      glDeleteFramebuffers(1, &fbo);
      glDeleteProgram(grad);
   }

   /* drawing into the 16-bit packed formats: textures and a linear 565
    * renderbuffer; the gradient quantized to each component's bits */
   {
      GLuint grad = tex_prog(0, "gl_FragColor = vec4(v_uv, 0.5, 1.0);");
      GLuint blendp = tex_prog(0, "gl_FragColor = vec4(v_uv.x, 1.0 - v_uv.y, 0.25, 0.5);");
      GLuint fbo;
      glGenFramebuffers(1, &fbo);
      struct { const char *n; GLenum fmt, type; int bits[3], rb, split, blend, clear; } r16[] = {
         { "RGB565 texture 36x22", GL_RGB, GL_UNSIGNED_SHORT_5_6_5, { 5, 6, 5 }, 0, 0, 0, 0 },
         { "RGB565 texture, two passes", GL_RGB, GL_UNSIGNED_SHORT_5_6_5, { 5, 6, 5 }, 0, 1, 0, 0 },
         { "RGB565 texture, cleared", GL_RGB, GL_UNSIGNED_SHORT_5_6_5, { 5, 6, 5 }, 0, 0, 0, 1 },
         { "RGB565 texture, blended", GL_RGB, GL_UNSIGNED_SHORT_5_6_5, { 5, 6, 5 }, 0, 0, 1, 0 },
         { "RGBA4444 texture 36x22", GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, { 4, 4, 4 }, 0, 0, 0, 0 },
         { "RGBA4444 texture, two passes", GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, { 4, 4, 4 }, 0, 1, 0, 0 },
         { "RGBA5551 texture 36x22", GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, { 5, 5, 5 }, 0, 0, 0, 0 },
         { "RGBA5551 texture, two passes", GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, { 5, 5, 5 }, 0, 1, 0, 0 },
         { "RGB565 renderbuffer 36x22", 0x8D62 /* GL_RGB565 */, 0, { 5, 6, 5 }, 1, 0, 0, 0 },
         { "RGB565 renderbuffer, two passes", 0x8D62, 0, { 5, 6, 5 }, 1, 1, 0, 0 },
         /* EXT_texture_rg: one and two bytes (the missing components read 0) */
         { "R8 texture 36x22", 0x1903 /* GL_RED_EXT */, GL_UNSIGNED_BYTE, { 8, 0, 0 }, 0, 0, 0, 0 },
         { "R8 texture, two passes", 0x1903, GL_UNSIGNED_BYTE, { 8, 0, 0 }, 0, 1, 0, 0 },
         { "R8 texture, cleared", 0x1903, GL_UNSIGNED_BYTE, { 8, 0, 0 }, 0, 0, 0, 1 },
         { "R8 texture, blended", 0x1903, GL_UNSIGNED_BYTE, { 8, 0, 0 }, 0, 0, 1, 0 },
         { "RG8 texture 36x22", 0x8227 /* GL_RG_EXT */, GL_UNSIGNED_BYTE, { 8, 8, 0 }, 0, 0, 0, 0 },
         { "RG8 texture, two passes", 0x8227, GL_UNSIGNED_BYTE, { 8, 8, 0 }, 0, 1, 0, 0 },
         { "RG8 texture, blended", 0x8227, GL_UNSIGNED_BYTE, { 8, 8, 0 }, 0, 0, 1, 0 },
      };
      const int has_rg = strstr((const char *)glGetString(GL_EXTENSIONS), "GL_EXT_texture_rg") != NULL;
      /* 36x22: the gradient never meets a rounding tie (k + 0.5) at 4, 5 or
       * 6 bits, where GL lets either neighbour be right */
      const int lw = 36, lh = 22;
      for (unsigned i = 0; i < sizeof(r16) / sizeof(r16[0]); ++i) {
         GLuint t = 0, rb = 0;
         if (!r16[i].bits[2] && !has_rg) {
            printf("tex: %-40s DIFFERS (no GL_EXT_texture_rg)\n", r16[i].n);
            tex_bad++;
            continue;
         }
         glBindFramebuffer(GL_FRAMEBUFFER, fbo);
         if (r16[i].rb) {
            glGenRenderbuffers(1, &rb);
            glBindRenderbuffer(GL_RENDERBUFFER, rb);
            glRenderbufferStorage(GL_RENDERBUFFER, r16[i].fmt, lw, lh);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
         } else {
            glGenTextures(1, &t);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, t);
            glTexImage2D(GL_TEXTURE_2D, 0, r16[i].fmt, lw, lh, 0, r16[i].fmt, r16[i].type, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
         }
         GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
         if (st != GL_FRAMEBUFFER_COMPLETE) {
            printf("tex: %-40s DIFFERS (framebuffer incomplete %#x)\n", r16[i].n, st);
            tex_bad++;
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteTextures(1, &t);
            glDeleteRenderbuffers(1, &rb);
            continue;
         }
         glViewport(0, 0, lw, lh);
         const float cc[3] = { 0.25f, 0.5f, 0.75f };
         glClearColor(cc[0], cc[1], cc[2], 1);
         glClear(GL_COLOR_BUFFER_BIT);
         glClearColor(0, 0, 0, 1);
         glUseProgram(r16[i].blend ? blendp : grad);
         if (r16[i].blend) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
         }
         if (r16[i].clear) {
            /* nothing drawn */
         } else if (r16[i].split) {
            const float q[24] = { -1, -1, 0, 0, 0, -1, 0.5f, 0, 0, 1, 0.5f, 1,
                                  -1, -1, 0, 0, 0, 1, 0.5f, 1, -1, 1, 0, 1 };
            const float q2[24] = { 0, -1, 0.5f, 0, 1, -1, 1, 0, 1, 1, 1, 1,
                                   0, -1, 0.5f, 0, 1, 1, 1, 1, 0, 1, 0.5f, 1 };
            unsigned char px[4];
            glBindBuffer(GL_ARRAY_BUFFER, tex_vbo);
            glBufferData(GL_ARRAY_BUFFER, sizeof(q), q, GL_STREAM_DRAW);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
            glEnableVertexAttribArray(0);
            glEnableVertexAttribArray(1);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
            glBufferData(GL_ARRAY_BUFFER, sizeof(q2), q2, GL_STREAM_DRAW);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
            glDrawArrays(GL_TRIANGLES, 0, 6);
         } else {
            tex_quad(0, 0, 1, 1);
         }
         glDisable(GL_BLEND);
         /* the expected: each component quantized to its bits, as GL's
          * unorm conversion rounds */
         for (int y = 0; y < lh; ++y)
            for (int x = 0; x < lw; ++x) {
               float u = (x + 0.5f) / lw, v = (y + 0.5f) / lh, c[3];
               if (r16[i].clear) {
                  c[0] = cc[0]; c[1] = cc[1]; c[2] = cc[2];
               } else if (r16[i].blend) {
                  const float s[3] = { u, 1 - v, 0.25f };
                  for (int k = 0; k < 3; ++k) {
                     float m = (float)((1 << r16[i].bits[k]) - 1);
                     float d = m ? floorf(cc[k] * m + 0.5f) / m : 0; /* the cleared colour stored */
                     c[k] = s[k] * 0.5f + d * 0.5f;
                  }
               } else {
                  c[0] = u; c[1] = v; c[2] = 0.5f;
               }
               for (int k = 0; k < 3; ++k) {
                  float m = (float)((1 << r16[i].bits[k]) - 1);
                  exp[4 * (y * lw + x) + k] = m ? to8(floorf(c[k] * m + 0.5f) / m) : 0;
               }
               exp[4 * (y * lw + x) + 3] = 255;
            }
         snprintf(name, sizeof(name), "into %s, read back", r16[i].n);
         tex_check(name, lw, lh, exp, 1);
         glBindFramebuffer(GL_FRAMEBUFFER, 0);
         if (t) {
            glViewport(0, 0, lw, lh);
            glClear(GL_COLOR_BUFFER_BIT);
            glUseProgram(rgb_p);
            tex_quad(0, 0, 1, 1);
            snprintf(name, sizeof(name), "into %s, sampled", r16[i].n);
            tex_check(name, lw, lh, exp, 1);
         }
         glDeleteTextures(1, &t);
         glDeleteRenderbuffers(1, &rb);
      }
      glDeleteFramebuffers(1, &fbo);
      glDeleteProgram(grad);
      glDeleteProgram(blendp);
   }

   /* new contents at a used address: a texture re-uploaded in place, and
    * one made where a deleted one was; each sampled (nearest, every texel
    * one value) after the old contents were. Stale texels would show
    * the old value. */
   {
      static unsigned char a[512 * 512 * 4], b[512 * 512 * 4];
      static const struct { int w, h; GLenum fmt; int bpp; } tc[] = {
         { 64, 64, GL_RGBA, 4 }, { 256, 256, GL_RGBA, 4 }, { 512, 512, GL_LUMINANCE, 1 },
      };
      glUseProgram(rgb_p);
      glViewport(0, 0, W, H);
      for (unsigned i = 0; i < sizeof(tc) / sizeof(tc[0]); ++i)
         for (int how = 0; how < 2; ++how) {
            const int n = tc[i].w * tc[i].h * tc[i].bpp;
            memset(a, 200, n);
            memset(b, 50, n);
            GLuint t = mk_tex(0, tc[i].w, tc[i].h, tc[i].fmt, GL_UNSIGNED_BYTE, a, GL_NEAREST,
                              GL_NEAREST, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE);
            glClear(GL_COLOR_BUFFER_BIT);
            tex_quad(0, 0, 1, 1);
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, exp);
            if (how) {
               glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, tc[i].w, tc[i].h, tc[i].fmt,
                               GL_UNSIGNED_BYTE, b);
            } else {
               glDeleteTextures(1, &t);
               t = mk_tex(0, tc[i].w, tc[i].h, tc[i].fmt, GL_UNSIGNED_BYTE, b, GL_NEAREST,
                          GL_NEAREST, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE);
            }
            for (int k = 0; k < W * H; ++k) {
               exp[4 * k] = exp[4 * k + 1] = exp[4 * k + 2] = 50;
               exp[4 * k + 3] = 255;
            }
            glClear(GL_COLOR_BUFFER_BIT);
            tex_quad(0, 0, 1, 1);
            snprintf(name, sizeof(name), "%s %dx%d %s", tc[i].bpp == 1 ? "L8" : "RGBA8", tc[i].w,
                     tc[i].h, how ? "re-uploaded" : "in a deleted one's place");
            tex_check(name, W, H, exp, 0);
            glDeleteTextures(1, &t);
         }
   }
   /* cube maps sampled with a direction made in the program (dEQP's
    * specification cases): one level everywhere, as Apple's renders
    * (helper invocations kept for the derivatives: Mesa 0066) */
   for (int k = 0; k < 3; ++k) {
      const int sz = 64 >> k;
      if (cube_check(sz, "nearest", 0, 1, 0)) {
         printf("tex: %-40s DIFFERS (levels along the triangle edge)\n", "cube, computed direction");
         tex_bad++;
      } else {
         printf("tex: cube %dx%d, computed direction        identical (one level)\n", sz, sz);
      }
   }
   printf("tex: %s (GL error %#x)\n", tex_bad ? "FAILED" : "all as expected", glGetError());
   return tex_bad != 0;
}

/* ---- prim: primitive types against references ---- */

static GLuint prim_vbo;
static int prim_bad;

/* draw n vertices (x, y in pixels, rgba) with mode */
static void prim_draw(GLenum mode, const float *v, int n)
{
   static float buf[4096 * 6];
   for (int i = 0; i < n; ++i) {
      buf[6 * i] = v[6 * i] / W * 2 - 1;
      buf[6 * i + 1] = v[6 * i + 1] / H * 2 - 1;
      memcpy(buf + 6 * i + 2, v + 6 * i + 2, 16);
   }
   glBindBuffer(GL_ARRAY_BUFFER, prim_vbo);
   glBufferData(GL_ARRAY_BUFFER, n * 24, buf, GL_STREAM_DRAW);
   glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 24, (void *)0);
   glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 24, (void *)8);
   glEnableVertexAttribArray(0);
   glEnableVertexAttribArray(1);
   glDrawArrays(mode, 0, n);
}

static void prim_read(unsigned char *px)
{
   glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
}

static void prim_compare(const char *name, const unsigned char *a, const unsigned char *b,
                         unsigned *drawn_out)
{
   unsigned d = 0, drawn = 0;
   int first = -1;
   for (int i = 0; i < W * H; ++i) {
      if (memcmp(a + 4 * i, b + 4 * i, 3)) {
         d++;
         if (first < 0)
            first = i;
      }
      drawn += a[4 * i] || a[4 * i + 1] || a[4 * i + 2];
   }
   printf("prim: %-44s %s (%u pixels differ, %u drawn)\n", name, d ? "DIFFERS" : "identical", d,
          drawn);
   if (d)
      printf("   first at (%d,%d): got %02x%02x%02x, want %02x%02x%02x\n", first % W, first / W,
             a[4 * first], a[4 * first + 1], a[4 * first + 2], b[4 * first], b[4 * first + 1],
             b[4 * first + 2]);
   prim_bad += d != 0 || !drawn;
   if (drawn_out)
      *drawn_out = drawn;
}

static int prim_suite(void)
{
   static unsigned char got[W * H * 4], ref[W * H * 4];
   static float v[4096 * 6], l[4096 * 6];
   GLuint p = glCreateProgram();
   GLint ok;

   glAttachShader(p, shader(GL_VERTEX_SHADER,
                            "attribute vec2 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
                            "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); v_col = a_col;\n"
                            "gl_PointSize = 1.0; }\n"));
   glAttachShader(p, shader(GL_FRAGMENT_SHADER, "precision mediump float;\nvarying vec4 v_col;\n"
                            "void main() { gl_FragColor = v_col; }\n"));
   glBindAttribLocation(p, 0, "a_pos");
   glBindAttribLocation(p, 1, "a_col");
   glLinkProgram(p);
   glGetProgramiv(p, GL_LINK_STATUS, &ok);
   if (!ok)
      die("link (prim)");
   glUseProgram(p);
   glGenBuffers(1, &prim_vbo);
   glViewport(0, 0, W, H);
   glClearColor(0, 0, 0, 1);

   /* a strip and a fan of 6 vertices (4 triangles each), smooth colours,
    * against the same triangles as a list (the strip's odd triangles with
    * their first two vertices swapped, as GL orders them) */
   static const float sv[6][6] = { { 4, 6, 1, 0, 0, 1 }, { 10, 50, 0, 1, 0, 1 },
                                   { 24, 10, 0, 0, 1, 1 }, { 30, 56, 1, 1, 0, 1 },
                                   { 50, 4, 0, 1, 1, 1 }, { 60, 44, 1, 0, 1, 1 } };
   static const float fv[6][6] = { { 32, 32, 1, 1, 1, 1 }, { 60, 32, 1, 0, 0, 1 },
                                   { 50, 58, 0, 1, 0, 1 }, { 14, 58, 0, 0, 1, 1 },
                                   { 4, 30, 1, 1, 0, 1 }, { 20, 6, 0, 1, 1, 1 } };
   for (int cull = 0; cull < 2; ++cull) {
      for (int kind = 0; kind < 2; ++kind) {
         /* culling: every triangle of a strip has GL's same winding, so the
          * strip culls its front faces here (the list must match either way) */
         if (cull) {
            glEnable(GL_CULL_FACE);
            glCullFace(kind ? GL_BACK : GL_FRONT);
            glFrontFace(GL_CCW);
         } else {
            glDisable(GL_CULL_FACE);
         }
         const float (*src)[6] = kind ? fv : sv;
         int n = 0;
         for (int t = 0; t < 4; ++t) {
            int a, b, c;
            if (kind) {
               a = 0; b = t + 1; c = t + 2;
            } else if (t & 1) {
               a = t + 1; b = t; c = t + 2;
            } else {
               a = t; b = t + 1; c = t + 2;
            }
            memcpy(l + 6 * n++, src[a], 24);
            memcpy(l + 6 * n++, src[b], 24);
            memcpy(l + 6 * n++, src[c], 24);
         }
         glClear(GL_COLOR_BUFFER_BIT);
         prim_draw(GL_TRIANGLES, l, n);
         prim_read(ref);
         memcpy(v, src, sizeof(sv));
         glClear(GL_COLOR_BUFFER_BIT);
         prim_draw(kind ? GL_TRIANGLE_FAN : GL_TRIANGLE_STRIP, v, 6);
         prim_read(got);
         char name[64];
         snprintf(name, sizeof(name), "%s against the list%s", kind ? "fan" : "strip",
                  cull ? (kind ? ", back faces culled" : ", front faces culled") : "");
         prim_compare(name, got, ref, NULL);
      }
   }
   glDisable(GL_CULL_FACE);

   /* lines: axis-aligned and 45 degrees between pixel centres, half-open
    * (GL's diamond-exit rule leaves the last pixel out) */
   {
      static const int seg[][4] = { { 2, 5, 40, 5 }, { 60, 9, 20, 9 }, { 7, 12, 7, 50 },
                                    { 12, 60, 12, 30 }, { 20, 14, 50, 44 }, { 58, 20, 30, 48 } };
      const int ns = sizeof(seg) / sizeof(seg[0]);
      int ends[2 * 6][2];
      memset(ref, 0, sizeof(ref));
      for (int i = 0; i < W * H; ++i)
         ref[4 * i + 3] = 255;
      int n = 0;
      for (int k = 0; k < ns; ++k) {
         int x0 = seg[k][0], y0 = seg[k][1], x1 = seg[k][2], y1 = seg[k][3];
         int dx = (x1 > x0) - (x1 < x0), dy = (y1 > y0) - (y1 < y0);
         int len = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
         for (int j = 1; j < len; ++j) {
            int x = x0 + j * dx, y = y0 + j * dy;
            ref[4 * (y * W + x)] = 255;
            ref[4 * (y * W + x) + 1] = 255;
         }
         /* the endpoints: GL recommends leaving out the last pixel (the
          * diamond-exit rule), the hardware leaves out the one at the
          * larger coordinate whatever the direction: either is fine, and
          * exactly one of the two must be drawn */
         ends[2 * k][0] = x0; ends[2 * k][1] = y0;
         ends[2 * k + 1][0] = x1; ends[2 * k + 1][1] = y1;
         const float a[6] = { x0 + 0.5f, y0 + 0.5f, 1, 1, 0, 1 };
         const float b[6] = { x1 + 0.5f, y1 + 0.5f, 1, 1, 0, 1 };
         memcpy(v + 6 * n++, a, 24);
         memcpy(v + 6 * n++, b, 24);
      }
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_LINES, v, n);
      prim_read(got);
      unsigned bad_ends = 0;
      for (int k = 0; k < ns; ++k) {
         int a = 4 * (ends[2 * k][1] * W + ends[2 * k][0]);
         int b = 4 * (ends[2 * k + 1][1] * W + ends[2 * k + 1][0]);
         bad_ends += (got[a] != 0) == (got[b] != 0);
         memcpy(ref + a, got + a, 4);
         memcpy(ref + b, got + b, 4);
      }
      prim_compare("lines, axis-aligned and 45 degrees", got, ref, NULL);
      printf("prim: %-44s %s (%u of %d lines)\n", "lines: exactly one endpoint drawn",
             bad_ends ? "DIFFERS" : "identical", ns - bad_ends, ns);
      prim_bad += bad_ends != 0;
   }
   /* a line strip and a loop against the same segments as lines */
   {
      static const float pv[5][6] = { { 5.5f, 5.5f, 1, 0, 0, 1 }, { 40.5f, 12.5f, 0, 1, 0, 1 },
                                      { 55.5f, 50.5f, 0, 0, 1, 1 }, { 20.5f, 58.5f, 1, 1, 0, 1 },
                                      { 9.5f, 30.5f, 1, 0, 1, 1 } };
      for (int loop = 0; loop < 2; ++loop) {
         int n = 0, segs = loop ? 5 : 4;
         for (int k = 0; k < segs; ++k) {
            memcpy(l + 6 * n++, pv[k], 24);
            memcpy(l + 6 * n++, pv[(k + 1) % 5], 24);
         }
         glClear(GL_COLOR_BUFFER_BIT);
         prim_draw(GL_LINES, l, n);
         prim_read(ref);
         memcpy(v, pv, sizeof(pv));
         glClear(GL_COLOR_BUFFER_BIT);
         prim_draw(loop ? GL_LINE_LOOP : GL_LINE_STRIP, v, 5);
         prim_read(got);
         prim_compare(loop ? "line loop against lines" : "line strip against lines", got, ref,
                      NULL);
      }
   }
   /* points at pixel centres: one pixel each */
   {
      int n = 0;
      memset(ref, 0, sizeof(ref));
      for (int i = 0; i < W * H; ++i)
         ref[4 * i + 3] = 255;
      for (int y = 3; y < H; y += 7)
         for (int x = 2; x < W; x += 5) {
            const float pt[6] = { x + 0.5f, y + 0.5f, (x * 4) / 255.0f, (y * 4) / 255.0f, 1, 1 };
            memcpy(v + 6 * n++, pt, 24);
            ref[4 * (y * W + x)] = (unsigned char)(x * 4);
            ref[4 * (y * W + x) + 1] = (unsigned char)(y * 4);
            ref[4 * (y * W + x) + 2] = 255;
         }
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_POINTS, v, n);
      prim_read(got);
      prim_compare("points at pixel centres", got, ref, NULL);
   }
   /* degenerate triangles cover nothing: one point three times, two
    * points, three on a line (Skia stencils zero-length paths so) */
   {
      static const float dv[9][6] = {
         { 20.3f, 20.7f, 1, 1, 1, 1 }, { 20.3f, 20.7f, 1, 1, 1, 1 }, { 20.3f, 20.7f, 1, 1, 1, 1 },
         { 10, 40, 1, 1, 1, 1 }, { 50, 12, 1, 1, 1, 1 }, { 10, 40, 1, 1, 1, 1 },
         { 4, 4, 1, 1, 1, 1 }, { 30, 30, 1, 1, 1, 1 }, { 60, 60, 1, 1, 1, 1 } };
      memset(ref, 0, sizeof(ref));
      for (int i = 0; i < W * H; ++i)
         ref[4 * i + 3] = 255;
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_TRIANGLES, &dv[0][0], 9);
      prim_read(got);
      int lit = 0;
      for (int i = 0; i < W * H * 4; ++i)
         lit += got[i] != ref[i];
      printf("prim: %-45s %s (%d pixel values drawn)\n", "degenerate triangles",
             lit ? "DIFFERS" : "identical", lit);
      prim_bad += lit != 0;
   }
   /* triangles reaching far outside: a half plane, y > 20, from vertices
    * 10^4, 10^6 and 10^8 pixels away (bug339297's huge path) */
   for (int e = 0; e < 3; ++e) {
      const float f = e == 0 ? 1e4f : e == 1 ? 1e6f : 1e8f;
      const float hv[3][6] = { { -f, 20, 0, 1, 0, 1 }, { f, 20, 0, 1, 0, 1 }, { 0, 20 + f, 0, 1, 0, 1 } };
      char name[64];
      memset(ref, 0, sizeof(ref));
      for (int y = 0; y < H; ++y)
         for (int x = 0; x < W; ++x) {
            ref[4 * (y * W + x) + 1] = y >= 20 ? 255 : 0;
            ref[4 * (y * W + x) + 3] = 255;
         }
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_TRIANGLES, &hv[0][0], 3);
      prim_read(got);
      snprintf(name, sizeof(name), "a half plane from vertices %g px away", f);
      prim_compare(name, got, ref, NULL);
   }
   printf("prim: %s (GL error %#x)\n", prim_bad ? "FAILED" : "all as expected", glGetError());
   return prim_bad != 0;
}

/* ---- scissor: scissored draws and clears against references ---- */

/* the reference: the readback (row 0 at the bottom) with rgb in the GL
 * rectangle x, y, w, h */
static void sc_fill(unsigned char *px, int x, int y, int w, int h, const unsigned char *rgb)
{
   for (int j = y; j < y + h; ++j)
      for (int i = x; i < x + w; ++i)
         if (i >= 0 && j >= 0 && i < W && j < H)
            memcpy(px + 4 * (j * W + i), rgb, 3);
}

static void sc_quad(float r, float g, float b)
{
   const float q[6][6] = { { 0, 0, r, g, b, 1 }, { W, 0, r, g, b, 1 }, { 0, H, r, g, b, 1 },
                           { W, 0, r, g, b, 1 }, { W, H, r, g, b, 1 }, { 0, H, r, g, b, 1 } };
   prim_draw(GL_TRIANGLES, &q[0][0], 6);
}

static void sc_black(unsigned char *ref)
{
   memset(ref, 0, W * H * 4);
   for (int i = 0; i < W * H; ++i)
      ref[4 * i + 3] = 255;
}

static int scissor_suite(void)
{
   static unsigned char got[W * H * 4], ref[W * H * 4];
   static const unsigned char red[3] = { 255, 0, 0 }, green[3] = { 0, 255, 0 },
                              blue[3] = { 0, 0, 255 }, yellow[3] = { 255, 255, 0 };
   GLuint p = glCreateProgram();
   GLint ok;

   glAttachShader(p, shader(GL_VERTEX_SHADER,
                            "attribute vec2 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
                            "uniform float u_z;\n"
                            "void main() { gl_Position = vec4(a_pos, u_z, 1.0); v_col = a_col; }\n"));
   glAttachShader(p, shader(GL_FRAGMENT_SHADER, "precision mediump float;\nvarying vec4 v_col;\n"
                            "void main() { gl_FragColor = v_col; }\n"));
   glBindAttribLocation(p, 0, "a_pos");
   glBindAttribLocation(p, 1, "a_col");
   glLinkProgram(p);
   glGetProgramiv(p, GL_LINK_STATUS, &ok);
   if (!ok)
      die("link (scissor)");
   glUseProgram(p);
   GLint u_z = glGetUniformLocation(p, "u_z");
   glGenBuffers(1, &prim_vbo);
   glViewport(0, 0, W, H);

   /* GL's clip volume: z from -w to w (the hardware's own is 0 to w) */
   glClear(GL_COLOR_BUFFER_BIT);
   glUniform1f(u_z, -0.5f);
   {
      const float t[6][6] = { { 0, 0, 1, 0, 0, 1 }, { 32, 0, 1, 0, 0, 1 }, { 0, 64, 1, 0, 0, 1 },
                              { 32, 0, 1, 0, 0, 1 }, { 32, 64, 1, 0, 0, 1 }, { 0, 64, 1, 0, 0, 1 } };
      prim_draw(GL_TRIANGLES, &t[0][0], 6);
   }
   glUniform1f(u_z, -0.999f);
   {
      const float t[6][6] = { { 32, 0, 0, 1, 0, 1 }, { 64, 0, 0, 1, 0, 1 }, { 32, 64, 0, 1, 0, 1 },
                              { 64, 0, 0, 1, 0, 1 }, { 64, 64, 0, 1, 0, 1 }, { 32, 64, 0, 1, 0, 1 } };
      prim_draw(GL_TRIANGLES, &t[0][0], 6);
   }
   glUniform1f(u_z, 0);
   prim_read(got);
   sc_black(ref);
   sc_fill(ref, 0, 0, 32, 64, red);
   sc_fill(ref, 32, 0, 32, 64, green);
   prim_compare("z below 0 (GL's clip volume)", got, ref, NULL);
   glClearColor(0, 0, 0, 1);
   glClearDepthf(1);
   glClearStencil(0);
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

   /* one draw: a rectangle across a tile boundary */
   glClear(GL_COLOR_BUFFER_BIT);
   glEnable(GL_SCISSOR_TEST);
   glScissor(10, 7, 23, 31);
   sc_quad(1, 0, 0);
   prim_read(got);
   sc_black(ref);
   sc_fill(ref, 10, 7, 23, 31, red);
   prim_compare("one draw, scissored", got, ref, NULL);

   /* three draws in one pass: two rectangles (two table entries), then
    * the test off */
   glDisable(GL_SCISSOR_TEST);
   glClear(GL_COLOR_BUFFER_BIT);
   glEnable(GL_SCISSOR_TEST);
   glScissor(3, 40, 50, 20);
   sc_quad(1, 0, 0);
   glScissor(30, 2, 33, 45);
   sc_quad(0, 1, 0);
   glScissor(3, 40, 50, 20);   /* the first rectangle again */
   {
      const float t[3][6] = { { 0, 30, 0, 0, 1, 1 }, { 40, 30, 0, 0, 1, 1 }, { 0, 64, 0, 0, 1, 1 } };
      prim_draw(GL_TRIANGLES, &t[0][0], 3);
   }
   glDisable(GL_SCISSOR_TEST);
   {
      const float t[6][6] = { { 60, 60, 1, 1, 0, 1 }, { 64, 60, 1, 1, 0, 1 }, { 60, 64, 1, 1, 0, 1 },
                              { 64, 60, 1, 1, 0, 1 }, { 64, 64, 1, 1, 0, 1 }, { 60, 64, 1, 1, 0, 1 } };
      prim_draw(GL_TRIANGLES, &t[0][0], 6);
   }
   prim_read(got);
   sc_black(ref);
   sc_fill(ref, 3, 40, 50, 20, red);
   sc_fill(ref, 30, 2, 33, 45, green);
   /* the blue triangle (x + y * 40/34 < 40 above y = 30, pixel centres)
    * inside the first rectangle */
   for (int y = 40; y < 60; ++y)
      for (int x = 3; x < 53; ++x)
         if ((x + 0.5f) * 34 + (y + 0.5f - 30) * 40 < 40 * 34)
            memcpy(ref + 4 * (y * W + x), blue, 3);
   sc_fill(ref, 60, 60, 4, 4, yellow);
   prim_compare("three draws, two rectangles, then off", got, ref, NULL);

   /* glClear with the scissor: colour */
   glDisable(GL_SCISSOR_TEST);
   glClear(GL_COLOR_BUFFER_BIT);
   glEnable(GL_SCISSOR_TEST);
   glScissor(17, 33, 40, 9);
   glClearColor(1, 1, 0, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   glClearColor(0, 0, 0, 1);
   prim_read(got);
   sc_black(ref);
   sc_fill(ref, 17, 33, 40, 9, yellow);
   prim_compare("colour clear, scissored", got, ref, NULL);

   /* depth: the rectangle cleared to 0, the rest stays 1; a quad at 0.5
    * with GL_LESS draws outside it (st draws the clear as a quad at z = -1:
    * GL's clip volume) */
   glDisable(GL_SCISSOR_TEST);
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   glEnable(GL_SCISSOR_TEST);
   glScissor(5, 12, 37, 26);
   glClearDepthf(0);
   glClear(GL_DEPTH_BUFFER_BIT);
   glClearDepthf(1);
   glDisable(GL_SCISSOR_TEST);
   glEnable(GL_DEPTH_TEST);
   glDepthFunc(GL_LESS);
   sc_quad(0, 0, 1);
   glDisable(GL_DEPTH_TEST);
   prim_read(got);
   for (int i = 0; i < W * H; ++i)
      memcpy(ref + 4 * i, blue, 3), ref[4 * i + 3] = 255;
   {
      static const unsigned char black[3] = { 0, 0, 0 };
      sc_fill(ref, 5, 12, 37, 26, black);
   }
   prim_compare("depth clear, scissored", got, ref, NULL);

   /* stencil: 1 in the rectangle; a quad where it equals 1 */
   glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
   glEnable(GL_SCISSOR_TEST);
   glScissor(40, 3, 19, 50);
   glClearStencil(1);
   glClear(GL_STENCIL_BUFFER_BIT);
   glClearStencil(0);
   glDisable(GL_SCISSOR_TEST);
   glEnable(GL_STENCIL_TEST);
   glStencilFunc(GL_EQUAL, 1, 0xff);
   glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
   sc_quad(0, 1, 0);
   glDisable(GL_STENCIL_TEST);
   prim_read(got);
   sc_black(ref);
   sc_fill(ref, 40, 3, 19, 50, green);
   prim_compare("stencil clear, scissored", got, ref, NULL);

   /* a rectangle past the surface's edges, and an empty one */
   glClear(GL_COLOR_BUFFER_BIT);
   glEnable(GL_SCISSOR_TEST);
   glScissor(-5, 50, 100, 100);
   sc_quad(1, 0, 0);
   glScissor(20, 20, 0, 10);
   sc_quad(0, 1, 0);
   glDisable(GL_SCISSOR_TEST);
   prim_read(got);
   sc_black(ref);
   sc_fill(ref, 0, 50, W, H - 50, red);
   prim_compare("past the edges; an empty rectangle", got, ref, NULL);

   printf("scissor: %s (GL error %#x)\n", prim_bad ? "FAILED" : "all as expected", glGetError());
   return prim_bad != 0;
}

/* ---- uniforms: past the 512 bytes of uniform registers, and indexed ---- */

static GLuint uni_prog(const char *vs, const char *fs)
{
   GLuint p = glCreateProgram();
   GLint ok;
   glAttachShader(p, shader(GL_VERTEX_SHADER, vs));
   glAttachShader(p, shader(GL_FRAGMENT_SHADER, fs));
   glBindAttribLocation(p, 0, "a_pos");
   glBindAttribLocation(p, 1, "a_col");
   glLinkProgram(p);
   glGetProgramiv(p, GL_LINK_STATUS, &ok);
   if (!ok) {
      char log[1024];
      glGetProgramInfoLog(p, sizeof(log), NULL, log);
      printf("uniforms: link failed: %s\n", log);
      die("link (uniforms)");
   }
   glUseProgram(p);
   return p;
}

/* distinct small values per vec4, so a uniform read from the wrong place
 * changes the sum */
static void uni_val(int i, float *v)
{
   v[0] = ((i * 37) % 101) / 101.0f / 8;
   v[1] = ((i * 53) % 103) / 103.0f / 8;
   v[2] = ((i * 71) % 107) / 107.0f / 8;
   v[3] = 1;
}

/* the whole surface (or the rectangle) expected at rgb (0-1 each), +-2 */
static void uni_check(const char *name, const float *rgb, int x0, int y0, int x1, int y1)
{
   static unsigned char got[W * H * 4];
   unsigned bad = 0;
   int first = -1;
   prim_read(got);
   for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x) {
         int in = x >= x0 && x < x1 && y >= y0 && y < y1;
         for (int c = 0; c < 3; ++c) {
            int want = in ? (int)(fminf(fmaxf(rgb[c], 0), 1) * 255 + 0.5f) : 0;
            if (abs(got[4 * (y * W + x) + c] - want) > 2) {
               bad++;
               if (first < 0)
                  first = y * W + x;
               break;
            }
         }
      }
   printf("uniforms: %-46s %s (%u pixels differ)\n", name, bad ? "DIFFERS" : "identical", bad);
   if (bad)
      printf("   first at (%d,%d): got %02x%02x%02x\n", first % W, first / W, got[4 * first],
             got[4 * first + 1], got[4 * first + 2]);
   prim_bad += bad != 0;
}

static int uniform_suite(void)
{
   static float u[256][4];
   const float quad[6][6] = { { 0, 0, 0, 0, 0, 1 }, { W, 0, 0, 0, 0, 1 }, { 0, H, 0, 0, 0, 1 },
                              { W, 0, 0, 0, 0, 1 }, { W, H, 0, 0, 0, 1 }, { 0, H, 0, 0, 0, 1 } };
   for (int i = 0; i < 256; ++i)
      uni_val(i, u[i]);
   glGenBuffers(1, &prim_vbo);
   glViewport(0, 0, W, H);
   glClearColor(0, 0, 0, 1);
   static const char *fs_vary = "precision mediump float;\nvarying vec4 v_col;\n"
                                "void main() { gl_FragColor = v_col; }\n";

   /* a 128-vec4 vertex array (2 KB, GLES 2's minimum), constant indices
    * from the first pushed one to the last in memory */
   {
      GLuint p = uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
                          "uniform vec4 u[128];\n"
                          "void main() { gl_Position = vec4(a_pos, 0.0, 1.0);\n"
                          "v_col = u[0] + u[5] + u[29] + u[30] + u[31] + u[64] + u[100] + u[127]; }\n",
                          fs_vary);
      glUniform4fv(glGetUniformLocation(p, "u"), 128, &u[0][0]);
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      static const int k[] = { 0, 5, 29, 30, 31, 64, 100, 127 };
      float e[3] = { 0, 0, 0 };
      for (unsigned j = 0; j < 8; ++j)
         for (int c = 0; c < 3; ++c)
            e[c] += u[k[j]][c];
      uni_check("vertex, 128 vec4, constant indices", e, 0, 0, W, H);
   }
   /* dynamic indices in the vertex shader, several draws in one pass;
    * one index past the array (undefined value, but no GPU fault) */
   {
      GLuint p = uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
                          "uniform vec4 u[128];\nuniform int idx;\n"
                          "void main() { gl_Position = vec4(a_pos, 0.0, 1.0);\n"
                          "v_col = u[idx] + u[idx + 3]; }\n", fs_vary);
      glUniform4fv(glGetUniformLocation(p, "u"), 128, &u[0][0]);
      GLint li = glGetUniformLocation(p, "idx");
      static const int idx[] = { 0, 17, 40, 77, 124 };
      for (unsigned j = 0; j < 5; ++j) {
         glClear(GL_COLOR_BUFFER_BIT);
         glUniform1i(li, idx[j]);
         prim_draw(GL_TRIANGLES, &quad[0][0], 6);
         float e[3];
         for (int c = 0; c < 3; ++c)
            e[c] = u[idx[j]][c] + u[idx[j] + 3][c];
         char name[64];
         snprintf(name, sizeof(name), "vertex, dynamic index %d", idx[j]);
         uni_check(name, e, 0, 0, W, H);
      }
      glClear(GL_COLOR_BUFFER_BIT);
      glUniform1i(li, 100000);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      static unsigned char got[W * H * 4];
      prim_read(got);
      printf("uniforms: %-46s %s\n", "vertex, index far past the array", "survived");
   }
   /* a mat4 array (20 matrices, 1280 bytes), one picked per draw moves the
    * quad: a skinning-like pattern */
   {
      GLuint p = uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
                          "uniform mat4 m[20];\nuniform int k;\nuniform vec4 col;\n"
                          "void main() { gl_Position = m[k] * vec4(a_pos, 0.0, 1.0);\n"
                          "v_col = col; }\n", fs_vary);
      static float m[20][16];
      for (int i = 0; i < 20; ++i) {
         /* scale by a half, then move: matrix i covers the quarter i % 4 */
         memset(m[i], 0, sizeof(m[i]));
         m[i][0] = 0.5f; m[i][5] = 0.5f; m[i][10] = 1; m[i][15] = 1;
         m[i][12] = (i & 1) ? 0.5f : -0.5f;
         m[i][13] = (i & 2) ? 0.5f : -0.5f;
      }
      glUniformMatrix4fv(glGetUniformLocation(p, "m"), 20, GL_FALSE, &m[0][0]);
      static const float green[4] = { 0, 1, 0, 1 };
      glUniform4fv(glGetUniformLocation(p, "col"), 1, green);
      for (int i = 2; i < 20; i += 5) {
         glClear(GL_COLOR_BUFFER_BIT);
         glUniform1i(glGetUniformLocation(p, "k"), i);
         prim_draw(GL_TRIANGLES, &quad[0][0], 6);
         int x0 = (i & 1) ? W / 2 : 0, y0 = (i & 2) ? H / 2 : 0;
         char name[64];
         snprintf(name, sizeof(name), "vertex, mat4 m[%d] of 20", i);
         uni_check(name, green, x0, y0, x0 + W / 2, y0 + H / 2);
      }
   }
   /* a 64-vec4 fragment array (1 KB) summed in a loop, and a fragment
    * index from a uniform */
   {
      GLuint p = uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\n"
                          "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n",
                          "precision highp float;\nuniform vec4 f[64];\nuniform int j;\n"
                          "void main() { vec4 s = vec4(0.0);\n"
                          "for (int i = 0; i < 64; i += 9) s += f[i];\n"
                          "gl_FragColor = s * 0.5 + f[j]; }\n");
      glUniform4fv(glGetUniformLocation(p, "f"), 64, &u[0][0]);
      static const int js[] = { 1, 33, 63 };
      for (unsigned q = 0; q < 3; ++q) {
         glClear(GL_COLOR_BUFFER_BIT);
         glUniform1i(glGetUniformLocation(p, "j"), js[q]);
         prim_draw(GL_TRIANGLES, &quad[0][0], 6);
         float e[3] = { 0, 0, 0 };
         for (int i = 0; i < 64; i += 9)
            for (int c = 0; c < 3; ++c)
               e[c] += u[i][c] * 0.5f;
         for (int c = 0; c < 3; ++c)
            e[c] += u[js[q]][c];
         char name[64];
         snprintf(name, sizeof(name), "fragment, 64 vec4, loop + index %d", js[q]);
         uni_check(name, e, 0, 0, W, H);
      }
   }
   printf("uniforms: %s (GL error %#x)\n", prim_bad ? "FAILED" : "all as expected", glGetError());
   return prim_bad != 0;
}

/* ---- builtins: gl_FrontFacing, two-sided stencil, loops with continue,
 * discard with blending, gl_FragCoord.z, matrix and array varyings ---- */

/* a counter-clockwise triangle (GL window coordinates) on the left, a
 * clockwise one on the right */
static const float bi_tris[6][6] = {
   { 4, 8, 1, 1, 1, 1 }, { 28, 8, 1, 1, 1, 1 }, { 16, 56, 1, 1, 1, 1 },
   { 36, 8, 1, 1, 1, 1 }, { 48, 56, 1, 1, 1, 1 }, { 60, 8, 1, 1, 1, 1 } };

/* inside triangle a-b-c (either winding), at the pixel centre */
static int bi_inside(const float *a, const float *b, const float *c, int x, int y)
{
   float px = x + 0.5f, py = y + 0.5f;
   float d1 = (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0]);
   float d2 = (c[0] - b[0]) * (py - b[1]) - (c[1] - b[1]) * (px - b[0]);
   float d3 = (a[0] - c[0]) * (py - c[1]) - (a[1] - c[1]) * (px - c[0]);
   return (d1 > 0 && d2 > 0 && d3 > 0) || (d1 < 0 && d2 < 0 && d3 < 0);
}

/* the two triangles coloured: left (ccw) and right (cw); edge pixels are
 * taken from what was drawn (either colour or black is fine there) */
static void bi_check_tris(const char *name, const unsigned char *lc, const unsigned char *rc)
{
   static unsigned char got[W * H * 4], ref[W * H * 4];
   prim_read(got);
   sc_black(ref);
   for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x) {
         int l = bi_inside(bi_tris[0], bi_tris[1], bi_tris[2], x, y);
         int r = bi_inside(bi_tris[3], bi_tris[4], bi_tris[5], x, y);
         if (l)
            memcpy(ref + 4 * (y * W + x), lc, 3);
         else if (r)
            memcpy(ref + 4 * (y * W + x), rc, 3);
      }
   /* the edges: GL's rule decides, these tests check the faces */
   for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x) {
         int i = 4 * (y * W + x);
         if (memcmp(got + i, ref + i, 3) && (!memcmp(got + i, lc, 3) || !memcmp(got + i, rc, 3) ||
                                             !(got[i] | got[i + 1] | got[i + 2])) &&
             (x > 0 && y > 0 && x < W - 1 && y < H - 1)) {
            /* only where a neighbour differs from this pixel's reference */
            int edge = 0;
            for (int dy = -1; dy <= 1; ++dy)
               for (int dx = -1; dx <= 1; ++dx)
                  edge |= memcmp(ref + 4 * ((y + dy) * W + x + dx), ref + i, 3) != 0;
            if (edge)
               memcpy(ref + i, got + i, 3);
         }
      }
   prim_compare(name, got, ref, NULL);
}

static int builtin_suite(void)
{
   static const unsigned char red[3] = { 255, 0, 0 }, green[3] = { 0, 255, 0 },
                              blue[3] = { 0, 0, 255 };
   glGenBuffers(1, &prim_vbo);
   glViewport(0, 0, W, H);
   glClearColor(0, 0, 0, 1);
   static const char *vs_plain =
      "attribute vec2 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
      "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); v_col = a_col; gl_PointSize = 1.0; }\n";

   /* gl_FrontFacing: front green, back red, with GL_CCW and GL_CW, in the
    * default framebuffer and in a framebuffer object (st/mesa flips y
    * between the two, and with it the winding) */
   GLuint ff = uni_prog(vs_plain, "precision mediump float;\nvarying vec4 v_col;\n"
                        "void main() { gl_FragColor = gl_FrontFacing ? vec4(0.0, 1.0, 0.0, 1.0)"
                        " : vec4(1.0, 0.0, 0.0, 1.0); }\n");
   GLuint fb, cb;
   glGenFramebuffers(1, &fb);
   glBindFramebuffer(GL_FRAMEBUFFER, fb);
   glGenRenderbuffers(1, &cb);
   glBindRenderbuffer(GL_RENDERBUFFER, cb);
   glRenderbufferStorage(GL_RENDERBUFFER, 0x8058 /* GL_RGBA8_OES */, W, H);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, cb);
   GLuint dsb;
   glGenRenderbuffers(1, &dsb);
   glBindRenderbuffer(GL_RENDERBUFFER, dsb);
   glRenderbufferStorage(GL_RENDERBUFFER, 0x88F0 /* GL_DEPTH24_STENCIL8_OES */, W, H);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, dsb);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, dsb);
   if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
      die("builtins: framebuffer incomplete");
   for (int fbo = 0; fbo < 2; ++fbo) {
      glBindFramebuffer(GL_FRAMEBUFFER, fbo ? fb : 0);
      for (int cw = 0; cw < 2; ++cw) {
         glUseProgram(ff);
         glFrontFace(cw ? GL_CW : GL_CCW);
         glClear(GL_COLOR_BUFFER_BIT);
         prim_draw(GL_TRIANGLES, &bi_tris[0][0], 6);
         char name[64];
         snprintf(name, sizeof(name), "gl_FrontFacing, %s, %s", cw ? "GL_CW" : "GL_CCW",
                  fbo ? "framebuffer object" : "default framebuffer");
         bi_check_tris(name, cw ? red : green, cw ? green : red);
      }
      glFrontFace(GL_CCW);
      /* points and lines are front facing */
      {
         static unsigned char got[W * H * 4], ref[W * H * 4];
         const float pl[4][6] = { { 10.5f, 10.5f, 1, 1, 1, 1 }, { 50.5f, 20.5f, 1, 1, 1, 1 },
                                  { 5.5f, 40.5f, 1, 1, 1, 1 }, { 30.5f, 40.5f, 1, 1, 1, 1 } };
         glClear(GL_COLOR_BUFFER_BIT);
         prim_draw(GL_POINTS, &pl[0][0], 2);
         prim_draw(GL_LINES, &pl[2][0], 2);
         prim_read(got);
         unsigned g = 0, r = 0;
         for (int i = 0; i < W * H; ++i) {
            g += !memcmp(got + 4 * i, green, 3);
            r += got[4 * i] != 0;
         }
         sc_black(ref);
         printf("prim: %-44s %s (%u green, %u red)\n",
                fbo ? "points, lines front facing (FBO)" : "points, lines front facing",
                g >= 2 + 24 && !r ? "identical" : "DIFFERS", g, r);
         prim_bad += !(g >= 2 + 24 && !r);
      }
   }

   /* two-sided stencil: front faces write 1, back faces 2; then green
    * where 1, blue where 2 */
   {
      GLuint pc = uni_prog(vs_plain, "precision mediump float;\nvarying vec4 v_col;\n"
                           "void main() { gl_FragColor = v_col; }\n");
      for (int k = 0; k < 3; ++k) {
         const int fbo = k == 1, cw = k == 2;
         glBindFramebuffer(GL_FRAMEBUFFER, fbo ? fb : 0);
         glFrontFace(cw ? GL_CW : GL_CCW);
         glUseProgram(pc);
         glClearStencil(0);
         glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
         glEnable(GL_STENCIL_TEST);
         glStencilFuncSeparate(GL_FRONT, GL_ALWAYS, 1, 0xff);
         glStencilFuncSeparate(GL_BACK, GL_ALWAYS, 2, 0xff);
         glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
         glColorMask(0, 0, 0, 0);
         prim_draw(GL_TRIANGLES, &bi_tris[0][0], 6);
         glColorMask(1, 1, 1, 1);
         glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
         const float full[6][6] = { { 0, 0, 0, 1, 0, 1 }, { W, 0, 0, 1, 0, 1 }, { 0, H, 0, 1, 0, 1 },
                                    { W, 0, 0, 1, 0, 1 }, { W, H, 0, 1, 0, 1 }, { 0, H, 0, 1, 0, 1 } };
         float fullb[6][6];
         memcpy(fullb, full, sizeof(full));
         for (int v = 0; v < 6; ++v) {
            fullb[v][3] = 0;
            fullb[v][4] = 1;
         }
         glStencilFunc(GL_EQUAL, 1, 0xff);
         prim_draw(GL_TRIANGLES, &full[0][0], 6);
         glStencilFunc(GL_EQUAL, 2, 0xff);
         prim_draw(GL_TRIANGLES, &fullb[0][0], 6);
         glDisable(GL_STENCIL_TEST);
         bi_check_tris(cw ? "two-sided stencil, GL_CW" : fbo ? "two-sided stencil (FBO)"
                          : "two-sided stencil", cw ? blue : green, cw ? green : blue);
      }
      glFrontFace(GL_CCW);
   }
   glBindFramebuffer(GL_FRAMEBUFFER, 0);

   const float quad[6][6] = { { 0, 0, 0.1f, 0.2f, 0.3f, 0.4f }, { W, 0, 0.1f, 0.2f, 0.3f, 0.4f },
                              { 0, H, 0.1f, 0.2f, 0.3f, 0.4f }, { W, 0, 0.1f, 0.2f, 0.3f, 0.4f },
                              { W, H, 0.1f, 0.2f, 0.3f, 0.4f }, { 0, H, 0.1f, 0.2f, 0.3f, 0.4f } };
   static const char *vs_quad =
      "attribute vec2 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
      "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); v_col = a_col; }\n";

   /* continue in a loop the compiler keeps (its bound a uniform) */
   {
      GLuint p = uni_prog(vs_quad, "precision highp float;\nvarying vec4 v_col;\nuniform int n;\n"
                          "void main() { float s = 0.0;\n"
                          "for (int i = 0; i < 64; i++) { if (i >= n) break;\n"
                          "  if (i == 3 * (i / 3)) continue; s += 0.05; }\n"
                          "gl_FragColor = vec4(s, v_col.g, 0.0, 1.0); }\n");
      glUniform1i(glGetUniformLocation(p, "n"), 10);
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      const float e[3] = { 0.3f, 0.2f, 0 }; /* i = 1, 2, 4, 5, 7, 8 */
      uni_check("continue in a loop (6 of 10 iterations)", e, 0, 0, W, H);
   }
   /* the tile read (blending, colour masks) in a program with control
    * flow, where r0 is the execution-mask counter: the same loop (s = 0.3)
    * blended half and half onto red, then also discarding the left half,
    * then through a red-only colour mask onto green */
   for (int k = 0; k < 3; ++k) {
      GLuint p = uni_prog(vs_quad, k == 1
                          ? "precision highp float;\nvarying vec4 v_col;\nuniform int n;\n"
                            "void main() { float s = 0.0;\n"
                            "for (int i = 0; i < 64; i++) { if (i >= n) break;\n"
                            "  if (i == 3 * (i / 3)) continue; s += 0.05; }\n"
                            "if (gl_FragCoord.x < 32.0) discard;\n"
                            "gl_FragColor = vec4(s, v_col.g, 0.0, 0.5); }\n"
                          : "precision highp float;\nvarying vec4 v_col;\nuniform int n;\n"
                            "void main() { float s = 0.0;\n"
                            "for (int i = 0; i < 64; i++) { if (i >= n) break;\n"
                            "  if (i == 3 * (i / 3)) continue; s += 0.05; }\n"
                            "gl_FragColor = vec4(s, v_col.g, 0.0, 0.5); }\n");
      glUniform1i(glGetUniformLocation(p, "n"), 10);
      if (k == 2)
         glClearColor(0, 1, 0, 1);
      else
         glClearColor(1, 0, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      glClearColor(0, 0, 0, 1);
      if (k < 2) {
         glEnable(GL_BLEND);
         glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
      } else {
         glColorMask(1, 0, 0, 0);
      }
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      glDisable(GL_BLEND);
      glColorMask(1, 1, 1, 1);
      static unsigned char got[W * H * 4], ref[W * H * 4];
      prim_read(got);
      for (int y = 0; y < H; ++y)
         for (int x = 0; x < W; ++x) {
            unsigned char *r = ref + 4 * (y * W + x);
            if (k == 2) {          /* red 0.3, green kept */
               r[0] = 77; r[1] = 255; r[2] = 0;
            } else if (k == 1 && x < 32) {
               r[0] = 255; r[1] = 0; r[2] = 0;
            } else {               /* (0.3, 0.2, 0) * 0.5 + red * 0.5 */
               r[0] = 166; r[1] = 26; r[2] = 0;
            }
            r[3] = 255;
         }
      /* +-1 for the blend's rounding; alpha not checked (the window's) */
      for (int i = 0; i < W * H * 4; ++i)
         if (abs(got[i] - ref[i]) <= 1 || i % 4 == 3)
            ref[i] = got[i];
      prim_compare(k == 0 ? "blending in a program with a loop"
                   : k == 1 ? "blending, a loop and discard"
                            : "colour mask in a program with a loop", got, ref, NULL);
   }
   /* discard with blending: the left half discarded, the right blended
    * half and half onto red */
   {
      GLuint p = uni_prog(vs_quad, "precision highp float;\nvarying vec4 v_col;\n"
                          "void main() { if (gl_FragCoord.x < 32.0) discard;\n"
                          "gl_FragColor = vec4(0.0, 0.0, 1.0, 0.5); }\n");
      (void)p;
      glClearColor(1, 0, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      glClearColor(0, 0, 0, 1);
      glEnable(GL_BLEND);
      glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      glDisable(GL_BLEND);
      static unsigned char got[W * H * 4], ref[W * H * 4];
      prim_read(got);
      for (int y = 0; y < H; ++y)
         for (int x = 0; x < W; ++x) {
            unsigned char *r = ref + 4 * (y * W + x);
            r[0] = x < 32 ? 255 : 128; r[1] = 0; r[2] = x < 32 ? 0 : 128; r[3] = 255;
         }
      /* +-1 for the blend's rounding */
      for (int i = 0; i < W * H * 4; ++i)
         if (abs(got[i] - ref[i]) <= 1)
            ref[i] = got[i];
      prim_compare("discard with blending", got, ref, NULL);
   }
   /* stencil values set by scissored clears (dEQP's depth and stencil
    * cases): 4 quadrants, then 16 strips (dEQP's 16 values and ~50
    * translucent objects on each tile), read back through GL_EQUAL draws
    * into green */
   GLuint fbt, ctex;
   glGenTextures(1, &ctex);
   glBindTexture(GL_TEXTURE_2D, ctex);
   glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   glGenFramebuffers(1, &fbt);
   glBindFramebuffer(GL_FRAMEBUFFER, fbt);
   glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ctex, 0);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, dsb);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, dsb);
   if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
      die("builtins: texture framebuffer incomplete");
   for (int k = 0; k < 7; ++k) {
      GLuint pc = uni_prog(vs_quad, "precision mediump float;\nvarying vec4 v_col;\n"
                           "uniform vec4 u_col;\nvoid main() { gl_FragColor = u_col; }\n");
      glBindFramebuffer(GL_FRAMEBUFFER, k == 4 ? fbt : k == 3 ? fb : 0);
      static const int vals[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 248, 249, 250, 251, 252, 253, 254, 255 };
      const int n = k ? 16 : 4;
      const int kk = k ? 1 : 0;
      glClearColor(0, 0, 0, 1);
      glClearStencil(0);
      glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
      glEnable(GL_SCISSOR_TEST);
      if (k == 5) {
         /* dEQP's first command: a scissored colour clear (an opaque quad) */
         glScissor(0, 0, W, H - 1);
         glClearColor(0, 0, 0, 1);
         glClear(GL_COLOR_BUFFER_BIT);
      }
      for (int rep = 0; rep < (k ? 3 : 1); ++rep)
         for (int q = 0; q < n; ++q) {
            if (kk)
               glScissor(q * W / 16, 0, W / 16, H);
            else
               glScissor((q & 1) * W / 2, (q >> 1) * H / 2, W / 2, H / 2);
            glClearStencil(kk ? vals[q] : vals[q * 4 + 1]);
            glClear(GL_STENCIL_BUFFER_BIT);
         }
      glDisable(GL_SCISSOR_TEST);
      if (k >= 2) {
         /* dEQP's depth quads per cell: their own viewport, no colour,
          * the depth test always passing and writing */
         glColorMask(0, 0, 0, 0);
         glEnable(GL_DEPTH_TEST);
         glDepthFunc(GL_ALWAYS);
         for (int q = 0; q < n; ++q) {
            glViewport(q * W / 16, 0, W / 16, H);
            prim_draw(GL_TRIANGLES, &quad[0][0], 6);
         }
         glDisable(GL_DEPTH_TEST);
         glDepthFunc(GL_LESS);
         glViewport(0, 0, W, H);
         glColorMask(1, 1, 1, 1);
      }
      if (k == 6) {
         /* dEQP's stencil_ops case: an opaque back-facing quad, front state
          * ALWAYS/REPLACE with 0 and back state LESS 4/KEEP: the stencil
          * must keep its values (only the back state applies) */
         const float bq[6][6] = { { W, 0, 0, 0, 0, 1 }, { 0, 0, 0, 0, 0, 1 }, { W, H, 0, 0, 0, 1 },
                                  { 0, 0, 0, 0, 0, 1 }, { 0, H, 0, 0, 0, 1 }, { W, H, 0, 0, 0, 1 } };
         glUseProgram(pc);
         glUniform4f(glGetUniformLocation(pc, "u_col"), 0, 0, 1, 1);
         glEnable(GL_STENCIL_TEST);
         glStencilFuncSeparate(GL_FRONT, GL_ALWAYS, 0, 0xff);
         glStencilOpSeparate(GL_FRONT, GL_REPLACE, GL_REPLACE, GL_REPLACE);
         glStencilFuncSeparate(GL_BACK, GL_LESS, 4, 0xff);
         glStencilOpSeparate(GL_BACK, GL_KEEP, GL_KEEP, GL_KEEP);
         glEnable(GL_DEPTH_TEST);
         glDepthFunc(GL_LEQUAL);
         prim_draw(GL_TRIANGLES, &bq[0][0], 6);
         glDisable(GL_DEPTH_TEST);
         glDepthFunc(GL_LESS);
         glDisable(GL_STENCIL_TEST);
      }
      glEnable(GL_STENCIL_TEST);
      glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
      glColorMask(0, 1, 0, 0);
      for (int q = 0; q < n; ++q) {
         glStencilFunc(GL_EQUAL, kk ? vals[q] : vals[q * 4 + 1], 0xff);
         glUniform4f(glGetUniformLocation(pc, "u_col"), 0, (q + 1) / (float)n, 0, 0);
         prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      }
      glColorMask(1, 1, 1, 1);
      glDisable(GL_STENCIL_TEST);
      static unsigned char got[W * H * 4], ref[W * H * 4];
      prim_read(got);
      for (int y = 0; y < H; ++y)
         for (int x = 0; x < W; ++x) {
            unsigned char *r = ref + 4 * (y * W + x);
            int q = kk ? x / (W / 16) : (x >= W / 2) | (y >= H / 2) << 1;
            r[0] = 0; r[1] = (unsigned char)((q + 1) / (float)n * 255 + 0.5f); r[2] = 0; r[3] = 255;
         }
      for (int i = 0; i < W * H * 4; ++i)
         if (abs(got[i] - ref[i]) <= 1 || i % 4 == 3 || (k == 6 && i % 4 == 2))
            ref[i] = got[i];
      prim_compare(k == 6 ? "stencil kept under a back-facing opaque quad"
                   : k == 5 ? "stencil clears after a scissored colour clear"
                   : k == 4 ? "stencil clears, depth quads (texture FBO)"
                   : k == 3 ? "stencil clears, depth quads per viewport (FBO)"
                   : k == 2 ? "stencil clears, depth quads per viewport"
                   : k ? "scissored stencil clears, 16 values" : "scissored stencil clears, read back",
                   got, ref, NULL);
   }
   glBindFramebuffer(GL_FRAMEBUFFER, 0);
   /* Skia's stencil-then-cover (its non-antialiased paths): colour and
    * stencil cleared together, a stencil-only draw (no colour, INVERT
    * under write mask 0x7f), then a blended cover where the stencil is
    * not 0, zeroing it; alpha included in the comparison */
   for (int k = 0; k < 4; ++k) {
      GLuint pc = uni_prog(vs_quad, "precision mediump float;\nvarying vec4 v_col;\n"
                           "uniform vec4 u_col;\nvoid main() { gl_FragColor = u_col; }\n");
      /* k 2, 3: the stencil pass's program writes no colour (Skia's) */
      GLuint pn = uni_prog(vs_quad, "precision mediump float;\nvarying vec4 v_col;\n"
                           "void main() { }\n");
      const float left[6][6] = { { 0, 0, 0, 0, 0, 1 }, { W / 2, 0, 0, 0, 0, 1 }, { W / 2, H, 0, 0, 0, 1 },
                                 { 0, 0, 0, 0, 0, 1 }, { W / 2, H, 0, 0, 0, 1 }, { 0, H, 0, 0, 0, 1 } };
      glBindFramebuffer(GL_FRAMEBUFFER, k & 1 ? fbt : 0);
      glUseProgram(k >= 2 ? pn : pc);
      glClearColor(1, 1, 1, 1);
      glClearStencil(0);
      glStencilMask(0xff);
      glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
      glEnable(GL_STENCIL_TEST);
      glColorMask(0, 0, 0, 0);
      glStencilMask(0x7f);
      glStencilFunc(GL_ALWAYS, 0, 0x7f);
      glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT);
      prim_draw(GL_TRIANGLES, &left[0][0], 6);
      glColorMask(1, 1, 1, 1);
      glUseProgram(pc);
      glStencilFunc(GL_NOTEQUAL, 0, 0x7f);
      glStencilOp(GL_ZERO, GL_ZERO, GL_ZERO);
      glEnable(GL_BLEND);
      glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
      glUniform4f(glGetUniformLocation(pc, "u_col"), 0.5f, 0, 0, 0.5f);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      glDisable(GL_BLEND);
      glDisable(GL_STENCIL_TEST);
      glStencilMask(0xff);
      static unsigned char got[W * H * 4], ref[W * H * 4];
      prim_read(got);
      for (int y = 0; y < H; ++y)
         for (int x = 0; x < W; ++x) {
            unsigned char *r = ref + 4 * (y * W + x);
            r[0] = 255; r[1] = r[2] = x < W / 2 ? 128 : 255; r[3] = 255;
         }
      for (int i = 0; i < W * H * 4; ++i)
         if (abs(got[i] - ref[i]) <= 1)
            ref[i] = got[i];
      prim_compare(k == 3 ? "stencil (no colour written) then cover (texture FBO)"
                   : k == 2 ? "stencil (no colour written) then cover"
                   : k ? "stencil then cover, white clear (texture FBO)"
                   : "stencil then cover, white clear", got, ref, NULL);
   }
   glBindFramebuffer(GL_FRAMEBUFFER, 0);
   /* depth textures (GL_OES_depth_texture): an uploaded pattern sampled
    * (32- and 16-bit), then depth rendered into a depth texture and
    * sampled; red = the depth at the pixel */
   {
      GLuint sp = uni_prog(vs_quad, "precision highp float;\nvarying vec4 v_col;\n"
                           "uniform sampler2D t;\n"
                           "void main() { gl_FragColor = vec4(texture2D(t, gl_FragCoord.xy / 64.0).r,"
                           " 0.0, 0.0, 1.0); }\n");
      GLuint dt;
      static unsigned char got[W * H * 4], ref[W * H * 4];
      static uint32_t d32[W * H];
      static uint16_t d16[W * H];
      glGenTextures(1, &dt);
      for (int k = 0; k < 3; ++k) {
         glBindFramebuffer(GL_FRAMEBUFFER, 0);
         glBindTexture(GL_TEXTURE_2D, dt);
         if (k < 2) {
            for (int i = 0; i < W * H; ++i) {
               const int x = i % W, y = i / W, v = (x * 4 + y * 7) % 256;
               d32[i] = (uint32_t)((double)v / 255.0 * 4294967295.0);
               d16[i] = (uint16_t)(v * 257);
            }
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, W, H, 0, GL_DEPTH_COMPONENT,
                         k ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, k ? (void *)d16 : (void *)d32);
         } else {
            /* render: a quad whose depth runs from 0 (left) to 1 (right) */
            GLuint dfb, dcb;
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, W, H, 0, GL_DEPTH_COMPONENT,
                         GL_UNSIGNED_INT, NULL);
            glGenFramebuffers(1, &dfb);
            glBindFramebuffer(GL_FRAMEBUFFER, dfb);
            glGenRenderbuffers(1, &dcb);
            glBindRenderbuffer(GL_RENDERBUFFER, dcb);
            glRenderbufferStorage(GL_RENDERBUFFER, 0x8058 /* GL_RGBA8_OES */, W, H);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, dcb);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, dt, 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
               die("builtins: depth texture framebuffer incomplete");
            GLuint zp = uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\n"
                                 "void main() { gl_Position = vec4(a_pos, a_pos.x, 1.0); }\n",
                                 "precision mediump float;\n"
                                 "void main() { gl_FragColor = vec4(1.0); }\n");
            (void)zp;
            glClearDepthf(1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_ALWAYS);
            prim_draw(GL_TRIANGLES, &quad[0][0], 6);
            glDisable(GL_DEPTH_TEST);
            glDepthFunc(GL_LESS);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteFramebuffers(1, &dfb);
            glDeleteRenderbuffers(1, &dcb);
         }
         glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
         glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
         glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
         glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
         glUseProgram(sp);
         glUniform1i(glGetUniformLocation(sp, "t"), 0);
         glClearColor(0, 0, 0, 1);
         glClear(GL_COLOR_BUFFER_BIT);
         prim_draw(GL_TRIANGLES, &quad[0][0], 6);
         prim_read(got);
         for (int i = 0; i < W * H; ++i) {
            const int x = i % W, y = i / W;
            unsigned char *r = ref + 4 * i;
            /* rendered: z = NDC x at the pixel centre, depth = (z + 1) / 2 */
            r[0] = k < 2 ? (x * 4 + y * 7) % 256 : (unsigned char)((x + 0.5f) / W * 255 + 0.5f);
            r[1] = 0; r[2] = 0; r[3] = 255;
         }
         for (int i = 0; i < W * H * 4; ++i)
            if (abs(got[i] - ref[i]) <= (k == 2 ? 2 : 1) || i % 4 == 3)
               ref[i] = got[i];
         prim_compare(k == 2 ? "depth texture: rendered, then sampled"
                      : k ? "depth texture: 16-bit upload sampled"
                          : "depth texture: 32-bit upload sampled", got, ref, NULL);
      }
      glDeleteTextures(1, &dt);
   }
   /* mediump varyings read by component (dEQP's float_compare cases):
    * v_col = (0.1, 0.2, 0.3, 0.4); first .w and .y straight out, then
    * lessThan(v.wy, v.zw) = (false, true) into green and blue */
   for (int k = 0; k < 3; ++k) {
      /* k = 2: dEQP's own shaders (two mediump vec4 varyings, one read
       * as halves) */
      static const char *vs2 =
         "attribute vec2 a_pos;\nattribute vec4 a_col;\n"
         "varying mediump vec4 v_in0;\nvarying mediump vec4 v_in1;\n"
         "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); v_in0 = a_col;\n"
         "v_in1 = a_col.wzyx; }\n";
      GLuint p = k == 2 ? uni_prog(vs2, "varying mediump vec4 v_in0;\nvarying mediump vec4 v_in1;\n"
                                   "void main() { mediump vec2 in0 = v_in0.wy;\n"
                                   "mediump vec2 in1 = v_in1.yx;\nbvec2 res = bvec2(0.0);\n"
                                   "res = lessThan(in0, in1);\n"
                                   "mediump vec4 color = vec4(0.0, 0.0, 0.0, 1.0);\n"
                                   "color.yz = vec2(res);\ngl_FragColor = color; }\n")
                : uni_prog(vs_quad, k == 0
                          ? "varying mediump vec4 v_col;\n"
                            "void main() { mediump vec2 a = v_col.wy;\n"
                            "gl_FragColor = vec4(a.x, a.y, 0.0, 1.0); }\n"
                          : "varying mediump vec4 v_col;\n"
                            "void main() { mediump vec2 a = v_col.wy; mediump vec2 c = v_col.zw;\n"
                            "bvec2 r = lessThan(a, c);\n"
                            "mediump vec4 o = vec4(0.0, 0.0, 0.0, 1.0); o.yz = vec2(r);\n"
                            "gl_FragColor = o; }\n");
      (void)p;
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      /* k = 2: in0 = (0.4, 0.2), in1 = v_in1.yx = (0.3, 0.4): (false, true) */
      const float e0[3] = { 0.4f, 0.2f, 0 }, e1[3] = { 0, 0, 1 };
      uni_check(k == 2 ? "dEQP's mediump lessThan, two varyings"
                : k ? "mediump lessThan(v.wy, v.zw)" : "mediump varying components .wy",
                k ? e1 : e0, 0, 0, W, H);
   }
   /* cube map layout: every face and level a solid colour of its own
    * (RGB565: faces under 16 KiB; RGBA8: over), each level drawn at its
    * size so the sampler picks it; the colour read back names the face
    * and level actually sampled */
   for (int k = 0; k < 3; ++k) {
      /* k = 2: L8A8 (dEQP's la88_cube), each face and level updated by
       * glTexSubImage2D after the full uploads */
      static const char *cfs =
         "precision highp float;\nuniform samplerCube t;\nuniform vec3 u_dir;\n"
         "uniform vec2 u_ax;\nuniform float u_s;\nuniform float u_la;\n"
         "void main() { vec2 p = (gl_FragCoord.xy / u_s) * 2.0 - 1.0;\n"
         "vec3 d = u_dir;\n"
         "if (u_ax.x == 0.0) d += vec3(0.0, p.x, p.y); else if (u_ax.x == 1.0) d += vec3(p.x, 0.0, p.y);"
         " else d += vec3(p.x, p.y, 0.0);\n"
         "vec4 c = textureCube(t, d);\n"
         "gl_FragColor = u_la > 0.5 ? vec4(c.r, c.a, c.b, 1.0) : c; }\n";
      GLuint cp = uni_prog(vs_quad, cfs), ct;
      static const float dirs[6][4] = { { 1, 0, 0, 0 }, { -1, 0, 0, 0 }, { 0, 1, 0, 1 },
                                        { 0, -1, 0, 1 }, { 0, 0, 1, 2 }, { 0, 0, -1, 2 } };
      static unsigned char px[64 * 64 * 4];
      unsigned bad = 0, firstf = 99, firstl = 99, gotc = 0, wantc = 0;
      glGenTextures(1, &ct);
      glBindTexture(GL_TEXTURE_CUBE_MAP, ct);
      for (int f = 0; f < 6; ++f)
         for (int l = 0, s = 64; s >= 1; ++l, s /= 2) {
            /* colour: red = face * 40, green = level * 36, blue 200 */
            const unsigned r = f * 40, g = l * 36, b = 200;
            for (int i = 0; i < s * s; ++i) {
               if (k == 2) {
                  px[2 * i] = r; px[2 * i + 1] = g;
               } else if (k) {
                  px[4 * i] = r; px[4 * i + 1] = g; px[4 * i + 2] = b; px[4 * i + 3] = 255;
               } else {
                  const uint16_t v = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
                  memcpy(px + 2 * i, &v, 2);
               }
            }
            if (k == 2) {
               glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
               glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, l, GL_LUMINANCE_ALPHA, s, s, 0,
                            GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, NULL);
               glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, l, 0, 0, s, s,
                               GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, px);
               glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
               continue;
            }
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, l, k ? GL_RGBA : GL_RGB, s, s, 0,
                         k ? GL_RGBA : GL_RGB, k ? GL_UNSIGNED_BYTE : GL_UNSIGNED_SHORT_5_6_5, px);
         }
      glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
      glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glUseProgram(cp);
      glUniform1i(glGetUniformLocation(cp, "t"), 0);
      for (int f = 0; f < 6; ++f)
         for (int l = 0, s = 64; s >= 1; ++l, s /= 2) {
            glViewport(0, 0, s, s);
            glUniform3f(glGetUniformLocation(cp, "u_dir"), dirs[f][0], dirs[f][1], dirs[f][2]);
            glUniform2f(glGetUniformLocation(cp, "u_ax"), dirs[f][3], 0);
            glUniform1f(glGetUniformLocation(cp, "u_s"), (float)s);
            glUniform1f(glGetUniformLocation(cp, "u_la"), k == 2 ? 1.0f : 0.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            prim_draw(GL_TRIANGLES, &quad[0][0], 6);
            unsigned char c[4];
            glReadPixels(s / 2, s / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, c);
            /* L8A8: red = luminance (face), alpha = level (moved to green) */
            const int ef = c[0] / 40.0f + 0.5f, el = c[1] / 36.0f + 0.5f;
            if (ef != f || el != l) {
               if (!bad) {
                  firstf = f; firstl = l; gotc = ef << 8 | el; wantc = f << 8 | l;
               }
               bad++;
            }
         }
      glViewport(0, 0, W, H);
      printf("prim: %-44s %s (%u of 42 face/levels wrong",
             k == 2 ? "cube map layout, L8A8 sub-images" : k ? "cube map layout, RGBA8"
                                                             : "cube map layout, RGB565",
             bad ? "DIFFERS" : "identical", bad);
      if (bad)
         printf("; first face %u level %u read face %u level %u", firstf, firstl, gotc >> 8, gotc & 0xff);
      printf(")\n");
      (void)wantc;
      prim_bad += bad != 0;
      glDeleteTextures(1, &ct);
   }
   /* destination alpha (dEQP's dst_alpha cases), RGBA8 framebuffer object:
    * clear (0, 0, 0, 0.5); draw (0.4, 0.2, 0.1, 0.3) with RGB (DST_ALPHA,
    * ONE), alpha (ONE, ONE): (0.2, 0.1, 0.05, 0.8); then (0.6, 0.6, 0.6,
    * 0.25) with RGB (DST_ALPHA, ZERO), alpha (ONE, ZERO): (0.48, 0.48,
    * 0.48, 0.25) */
   {
      GLuint p = uni_prog(vs_quad, "precision mediump float;\nuniform vec4 u_col;\n"
                          "void main() { gl_FragColor = u_col; }\n");
      glBindFramebuffer(GL_FRAMEBUFFER, fb);
      glClearColor(0, 0, 0, 0.5f);
      glClear(GL_COLOR_BUFFER_BIT);
      glClearColor(0, 0, 0, 1);
      glEnable(GL_BLEND);
      glBlendFuncSeparate(GL_DST_ALPHA, GL_ONE, GL_ONE, GL_ONE);
      glUniform4f(glGetUniformLocation(p, "u_col"), 0.4f, 0.2f, 0.1f, 0.3f);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      glBlendFuncSeparate(GL_DST_ALPHA, GL_ZERO, GL_ONE, GL_ZERO);
      glUniform4f(glGetUniformLocation(p, "u_col"), 0.6f, 0.6f, 0.6f, 0.25f);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      glDisable(GL_BLEND);
      unsigned char c[4];
      glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, c);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      const int ok = abs(c[0] - 122) <= 2 && abs(c[1] - 122) <= 2 && abs(c[3] - 64) <= 2;
      printf("prim: %-44s %s (got %d %d %d %d, want 122 122 122 64)\n",
             "blending with destination alpha", ok ? "identical" : "DIFFERS", c[0], c[1], c[2], c[3]);
      prim_bad += !ok;
   }
   /* masked clears (dEQP color_clear.masked_*): a full clear, then 30
    * clears of random colours through random colour masks, read back once
    * (k = 0) or after every clear (k = 1) */
   for (int k = 0; k < 2; ++k) {
      unsigned seed = 12345, want[4] = { 0, 0, 0, 0 };
      static unsigned char got[W * H * 4], ref[W * H * 4];
      for (int n = 0; n < 31; ++n) {
         unsigned c[4], m = n ? 0 : 0xf;
         for (int i = 0; i < 4; ++i) {
            seed = seed * 1103515245u + 12345u;
            c[i] = (seed >> 16) & 0xff;
         }
         if (n) {
            seed = seed * 1103515245u + 12345u;
            m = (seed >> 16) & 0xf;
         }
         glClearColor(c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, c[3] / 255.0f);
         glColorMask(m & 1, (m >> 1) & 1, (m >> 2) & 1, (m >> 3) & 1);
         glClear(GL_COLOR_BUFFER_BIT);
         for (int i = 0; i < 4; ++i)
            if (m >> i & 1)
               want[i] = c[i];
         if (k)
            prim_read(got);
      }
      glColorMask(1, 1, 1, 1);
      glClearColor(0, 0, 0, 1);
      prim_read(got);
      for (int i = 0; i < W * H; ++i) {
         for (int j = 0; j < 3; ++j)
            ref[4 * i + j] = want[j];
         ref[4 * i + 3] = got[4 * i + 3];
      }
      for (int i = 0; i < W * H * 4; ++i)
         if (abs(got[i] - ref[i]) <= 1)
            ref[i] = got[i];
      prim_compare(k ? "masked clears, read after each" : "masked clears", got, ref, NULL);
   }
   /* gl_FragCoord.xy: the pixel centre (x + 0.5, y + 0.5), GL's lower-left
    * origin */
   {
      GLuint p = uni_prog(vs_quad, "precision highp float;\nvarying vec4 v_col;\n"
                          "void main() { gl_FragColor = vec4(gl_FragCoord.x / 64.0,\n"
                          "gl_FragCoord.y / 64.0, v_col.b, 1.0); }\n");
      (void)p;
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      static unsigned char got[W * H * 4];
      prim_read(got);
      unsigned bad = 0;
      int first = -1;
      for (int y = 0; y < H; ++y)
         for (int x = 0; x < W; ++x) {
            const unsigned char *g = got + 4 * (y * W + x);
            int er = (int)((x + 0.5f) / 64 * 255 + 0.5f), eg = (int)((y + 0.5f) / 64 * 255 + 0.5f);
            if (abs(g[0] - er) > 1 || abs(g[1] - eg) > 1) {
               bad++;
               if (first < 0)
                  first = y * W + x;
            }
         }
      printf("prim: %-44s %s (%u pixels differ)\n", "gl_FragCoord.xy", bad ? "DIFFERS" : "identical", bad);
      if (bad)
         printf("   first at (%d,%d): got %02x%02x%02x\n", first % W, first / W, got[4 * first],
                got[4 * first + 1], got[4 * first + 2]);
      prim_bad += bad != 0;
   }
   /* discard from a varying: red 0 on the left vertices, 1 on the right */
   {
      GLuint p = uni_prog(vs_quad, "precision highp float;\nvarying vec4 v_col;\n"
                          "void main() { if (v_col.r < 0.5) discard;\n"
                          "gl_FragColor = vec4(0.0, 0.0, 1.0, 1.0); }\n");
      (void)p;
      float q2[6][6];
      memcpy(q2, quad, sizeof(q2));
      for (int v = 0; v < 6; ++v)
         q2[v][2] = q2[v][0] > 0 ? 1.0f : 0.0f;
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_TRIANGLES, &q2[0][0], 6);
      static unsigned char got[W * H * 4], ref[W * H * 4];
      prim_read(got);
      /* red interpolates 0..1 across x: kept where (x + 0.5) / 64 >= 0.5 */
      for (int y = 0; y < H; ++y)
         for (int x = 0; x < W; ++x) {
            unsigned char *r = ref + 4 * (y * W + x);
            r[0] = 0; r[1] = 0; r[2] = x >= 32 ? 255 : 0; r[3] = 255;
         }
      for (int y = 0; y < H; ++y) /* the boundary column: either */
         memcpy(ref + 4 * (y * W + 31), got + 4 * (y * W + 31), 4),
         memcpy(ref + 4 * (y * W + 32), got + 4 * (y * W + 32), 4);
      prim_compare("discard from a varying", got, ref, NULL);
   }
   /* discard with depth: the discarded half writes no depth, so a farther
    * green quad shows there and not on the kept (blue) half */
   {
      GLuint p = uni_prog(vs_quad, "precision highp float;\nvarying vec4 v_col;\n"
                          "void main() { if (gl_FragCoord.x < 32.0) discard;\n"
                          "gl_FragColor = vec4(0.0, 0.0, 1.0, 1.0); }\n");
      GLuint g = uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\n"
                          "void main() { gl_Position = vec4(a_pos, 0.5, 1.0); }\n",
                          "precision mediump float;\n"
                          "void main() { gl_FragColor = vec4(0.0, 1.0, 0.0, 1.0); }\n");
      glEnable(GL_DEPTH_TEST);
      glDepthFunc(GL_LESS);
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      glUseProgram(p);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      glUseProgram(g);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      glDisable(GL_DEPTH_TEST);
      static unsigned char got[W * H * 4], ref[W * H * 4];
      prim_read(got);
      for (int y = 0; y < H; ++y)
         for (int x = 0; x < W; ++x) {
            unsigned char *r = ref + 4 * (y * W + x);
            r[0] = 0; r[1] = x < 32 ? 255 : 0; r[2] = x < 32 ? 0 : 255; r[3] = 255;
         }
      prim_compare("discard with depth: no depth where discarded", got, ref, NULL);
   }
   /* gl_FragCoord.z with varyings: z = x / 2 in NDC, so depth = 0.5 +
    * 0.25 * x; with one varying and with eight */
   for (int many = 0; many < 2; ++many) {
      GLuint p = many
         ? uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\n"
                    "varying float v0, v1, v2, v3, v4, v5, v6, v7;\n"
                    "void main() { gl_Position = vec4(a_pos, a_pos.x * 0.5, 1.0);\n"
                    "v0 = a_col.r * 0.2; v1 = a_col.r * 0.4; v2 = a_col.r * 0.6;\n"
                    "v3 = a_col.r * 0.8; v4 = a_col.r; v5 = a_col.r * 1.2; v6 = a_col.r * 1.4;\n"
                    "v7 = a_col.r * 1.6; }\n",
                    "precision highp float;\nvarying float v0, v1, v2, v3, v4, v5, v6, v7;\n"
                    "void main() { gl_FragColor = vec4(gl_FragCoord.z,\n"
                    "v0 + v1 + v2 + v3 + v4 + v5 + v6 + v7, v7 - v0, 1.0); }\n")
         : uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
                    "void main() { gl_Position = vec4(a_pos, a_pos.x * 0.5, 1.0);\n"
                    "v_col = a_col; }\n",
                    "precision highp float;\nvarying vec4 v_col;\n"
                    "void main() { gl_FragColor = vec4(gl_FragCoord.z, v_col.g, v_col.b, 1.0); }\n");
      (void)p;
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      static unsigned char got[W * H * 4];
      prim_read(got);
      unsigned bad = 0;
      int first = -1;
      for (int y = 0; y < H; ++y)
         for (int x = 0; x < W; ++x) {
            const unsigned char *g = got + 4 * (y * W + x);
            float xn = (x + 0.5f) / (W / 2) - 1, d = 0.5f + 0.25f * xn;
            int er = (int)(d * 255 + 0.5f);
            int eg = many ? (int)(0.72f * 255 + 0.5f) : (int)(0.2f * 255 + 0.5f);
            int eb = many ? (int)(0.14f * 255 + 0.5f) : (int)(0.3f * 255 + 0.5f);
            if (abs(g[0] - er) > 1 || abs(g[1] - eg) > 1 || abs(g[2] - eb) > 1) {
               bad++;
               if (first < 0)
                  first = y * W + x;
            }
         }
      printf("prim: %-44s %s (%u pixels differ)\n",
             many ? "gl_FragCoord.z with 8 varyings" : "gl_FragCoord.z with a varying",
             bad ? "DIFFERS" : "identical", bad);
      if (bad)
         printf("   first at (%d,%d): got %02x%02x%02x\n", first % W, first / W, got[4 * first],
                got[4 * first + 1], got[4 * first + 2]);
      prim_bad += bad != 0;
   }
   /* matrix and array varyings (from an attribute, so the linker cannot
    * fold them) */
   {
      GLuint p = uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\n"
                          "varying mat2 vm;\nvarying vec3 va[2];\n"
                          "void main() { gl_Position = vec4(a_pos, 0.0, 1.0);\n"
                          "vm = mat2(a_col.r, a_col.g, a_col.b, a_col.a);\n"
                          "va[0] = a_col.abg; va[1] = a_col.rrr * 3.0; }\n",
                          "precision highp float;\nvarying mat2 vm;\nvarying vec3 va[2];\n"
                          "void main() { gl_FragColor = vec4(vm[0][1] + vm[1][0], va[1].y,\n"
                          "va[0].x - vm[1][1] + va[0].z, 1.0); }\n");
      (void)p;
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      const float e[3] = { 0.2f + 0.3f, 0.3f, 0.4f - 0.4f + 0.2f };
      uni_check("mat2 and vec3[2] varyings", e, 0, 0, W, H);
   }
   /* sixteen vec4 varyings (vertex slots 4-67, fragment slots 1-64: past
    * the 6-bit slot fields' 63), each picked in turn; then fifteen and a
    * flat vec4 with gl_FragCoord.z, whose flat components are read one by
    * one from fragment slots 62-65 (GLSL ES 3.00, for flat; Mesa's context
    * is 3.0 under MESA_GLES_VERSION_OVERRIDE). Each is a_col (0.1, 0.2, 0.3,
    * 0.4), rotated by i, times 0.5 + 0.1 (i % 5) plus i / 40 */
   for (int k = 0; k < 2; ++k) {
      static char vs[4096], fs[4096];
      int nv = 0, nf = 0;
      nv += snprintf(vs + nv, sizeof(vs) - nv, k ? "#version 300 es\nin vec2 a_pos;\nin vec4 a_col;\n"
                                                    : "attribute vec2 a_pos;\nattribute vec4 a_col;\n");
      nf += snprintf(fs + nf, sizeof(fs) - nf, k ? "#version 300 es\nprecision highp float;\n"
                                                    "uniform int n;\nout vec4 o;\n"
                                                  : "precision highp float;\nuniform int n;\n");
      for (int i = 0; i < 16; ++i) {
         const char *q = !k ? "varying" : i == 15 ? "flat out" : "out";
         nv += snprintf(vs + nv, sizeof(vs) - nv, "%s vec4 v%d;\n", q, i);
         q = !k ? "varying" : i == 15 ? "flat in" : "in";
         nf += snprintf(fs + nf, sizeof(fs) - nf, "%s vec4 v%d;\n", q, i);
      }
      nv += snprintf(vs + nv, sizeof(vs) - nv, "void main() { gl_Position = vec4(a_pos, 0.25, 1.0);\n");
      for (int i = 0; i < 16; ++i) {
         static const char *rot[4] = { "rgba", "gbar", "barg", "argb" };
         nv += snprintf(vs + nv, sizeof(vs) - nv, "v%d = a_col.%s * %.1f + %.3f;\n", i,
                        rot[i % 4], 0.5 + 0.1 * (i % 5), i / 40.0);
      }
      nv += snprintf(vs + nv, sizeof(vs) - nv, "}\n");
      nf += snprintf(fs + nf, sizeof(fs) - nf, "void main() { vec4 v = v0;\n");
      for (int i = 1; i < 16; ++i)
         nf += snprintf(fs + nf, sizeof(fs) - nf, "if (n == %d) v = v%d;\n", i, i);
      nf += snprintf(fs + nf, sizeof(fs) - nf, k ? "if (n == 16) v = vec4(gl_FragCoord.z);\n"
                                                    "o = vec4(v.rgb, 1.0); }\n"
                                                  : "gl_FragColor = vec4(v.rgb, 1.0); }\n");
      GLuint p = uni_prog(vs, fs);
      GLint un = glGetUniformLocation(p, "n");
      unsigned before = prim_bad;
      for (int i = 0; i < 16 + k; ++i) {
         static const float col[4] = { 0.1f, 0.2f, 0.3f, 0.4f };
         float e[3];
         char name[64];
         for (int c = 0; c < 3; ++c)
            e[c] = i == 16 ? 0.625f : col[(c + i) % 4] * (0.5f + 0.1f * (i % 5)) + i / 40.0f;
         glUniform1i(un, i);
         glClear(GL_COLOR_BUFFER_BIT);
         prim_draw(GL_TRIANGLES, &quad[0][0], 6);
         snprintf(name, sizeof(name), "%s: %s %d", k ? "15 + flat vec4, z" : "16 vec4 varyings",
                  i == 16 ? "z" : "varying", i);
         uni_check(name, e, 0, 0, W, H);
      }
      if (prim_bad == before)
         printf("prim: %-44s identical\n", k ? "16 varyings with flat and z" : "16 vec4 varyings");
   }
   /* gl_PointCoord: one-pixel points, (0.5, 0.5) */
   {
      GLuint p = uni_prog(vs_plain, "precision mediump float;\nvarying vec4 v_col;\n"
                          "void main() { gl_FragColor = vec4(gl_PointCoord, 0.0, 1.0); }\n");
      (void)p;
      const float pt[2][6] = { { 10.5f, 10.5f, 1, 1, 1, 1 }, { 40.5f, 30.5f, 1, 1, 1, 1 } };
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_POINTS, &pt[0][0], 2);
      static unsigned char got[W * H * 4];
      prim_read(got);
      const unsigned char *a = got + 4 * (10 * W + 10), *b = got + 4 * (30 * W + 40);
      int ok = abs(a[0] - 128) <= 1 && abs(a[1] - 128) <= 1 && abs(b[0] - 128) <= 1 &&
               abs(b[1] - 128) <= 1 && !a[2] && !b[2];
      printf("prim: %-44s %s (%02x%02x%02x, %02x%02x%02x)\n", "gl_PointCoord", ok ? "identical" : "DIFFERS",
             a[0], a[1], a[2], b[0], b[1], b[2]);
      prim_bad += !ok;
   }

   /* colour masks on 16-bit targets: 565 and 4444 renderbuffers cleared,
    * then a quad with some channels masked */
   {
      static const struct { GLenum fmt; const char *name; int bits[4]; } t16[2] = {
         { GL_RGB565, "565", { 5, 6, 5, 0 } }, { GL_RGBA4, "4444", { 4, 4, 4, 4 } } };
      GLuint p = uni_prog(vs_quad, "precision mediump float;\nvarying vec4 v_col;\n"
                          "void main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 0.0); }\n");
      (void)p;
      for (int k = 0; k < 2; ++k) {
         GLuint fb16, rb16;
         glGenFramebuffers(1, &fb16);
         glBindFramebuffer(GL_FRAMEBUFFER, fb16);
         glGenRenderbuffers(1, &rb16);
         glBindRenderbuffer(GL_RENDERBUFFER, rb16);
         glRenderbufferStorage(GL_RENDERBUFFER, t16[k].fmt, W, H);
         glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb16);
         if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            die("builtins: 16-bit framebuffer incomplete");
         const float clr[4] = { 0.0f, 0.6f, 1.0f, 1.0f };
         glClearColor(clr[0], clr[1], clr[2], clr[3]);
         glClear(GL_COLOR_BUFFER_BIT);
         glClearColor(0, 0, 0, 1);
         glColorMask(GL_TRUE, GL_FALSE, GL_FALSE, GL_TRUE);
         prim_draw(GL_TRIANGLES, &quad[0][0], 6);
         glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
         static unsigned char got[W * H * 4];
         prim_read(got);
         /* red and alpha drawn (1, 0), green and blue the clear's,
          * quantized to the format */
         const float drawn[4] = { 1, clr[1], clr[2], 0 };
         int want[4];
         for (int c = 0; c < 4; ++c) {
            int n = t16[k].bits[c];
            if (!n) {
               want[c] = 255;
               continue;
            }
            int q = (int)(drawn[c] * ((1 << n) - 1) + 0.5f);
            want[c] = (q * 255 + ((1 << n) - 1) / 2) / ((1 << n) - 1);
         }
         unsigned bad = 0;
         for (int i = 0; i < W * H; ++i)
            for (int c = 0; c < 4; ++c)
               bad += abs(got[4 * i + c] - want[c]) > 2;
         char name[64];
         snprintf(name, sizeof(name), "colour mask on %s (red, alpha)", t16[k].name);
         printf("prim: %-44s %s (%02x%02x%02x%02x, want %02x%02x%02x%02x)\n", name,
                bad ? "DIFFERS" : "identical", got[0], got[1], got[2], got[3], want[0], want[1],
                want[2], want[3]);
         prim_bad += bad != 0;
         glBindFramebuffer(GL_FRAMEBUFFER, 0);
      }
   }

   printf("builtins: %s (GL error %#x)\n", prim_bad ? "FAILED" : "all as expected", glGetError());
   return prim_bad != 0;
}

/* ---- points: gl_PointSize and gl_PointCoord against GL's rule ---- */

/* the pixels a point of size sz at (x, y) covers: centres inside the
 * square [x - sz/2, x + sz/2) on both axes (GL's non-antialiased points) */
static void pt_fill(unsigned char *ref, float x, float y, float sz, const unsigned char *rgb)
{
   for (int j = 0; j < H; ++j)
      for (int i = 0; i < W; ++i)
         if (i + 0.5f >= x - sz / 2 && i + 0.5f < x + sz / 2 && j + 0.5f >= y - sz / 2 &&
             j + 0.5f < y + sz / 2)
            memcpy(ref + 4 * (j * W + i), rgb, 3);
}

/* ---- queries: occlusion (ES 3.0's GL_ANY_SAMPLES_PASSED) ---- */

typedef void (GL_APIENTRY *gen_queries_fn)(GLsizei, GLuint *);
typedef void (GL_APIENTRY *query_fn)(GLenum, GLuint);
typedef void (GL_APIENTRY *end_query_fn)(GLenum);
typedef void (GL_APIENTRY *query_result_fn)(GLuint, GLenum, GLuint *);
#define XT_ANY_SAMPLES_PASSED              0x8C2F
#define XT_ANY_SAMPLES_PASSED_CONSERVATIVE 0x8D6A
#define XT_QUERY_RESULT                    0x8866

/*
 * Each answer against what must be: a visible quad, one failing the depth
 * test (the same depth, GL_LESS), one outside the target, no draw at all,
 * a query over a glFlush (two render passes) with the visible draw in the
 * first or the second pass (a pass without visible samples must not undo
 * the other's), two queries in one pass (separate slots), the conservative
 * kind, and a query begun again (the old answer gone).
 */
/* ---- rtformats: render targets of ES 3.0's formats, drawn and cleared ---- */

typedef void (GL_APIENTRY *tex_storage_fn)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
typedef void (GL_APIENTRY *clear_bufferfv_fn)(GLenum, GLint, const GLfloat *);
typedef void (GL_APIENTRY *clear_bufferuiv_fn)(GLenum, GLint, const GLuint *);
typedef void (GL_APIENTRY *clear_bufferiv_fn)(GLenum, GLint, const GLint *);

/*
 * Each format as a framebuffer's only colour buffer: a quad of a constant
 * (floats 1.5, -2.5, 3.25, 100000; integers 1, 2, 3, 4 / -1, 2, -3, 4)
 * read back, then a glClearBuffer of another constant read back. Prints
 * what came back; the values say whether the draw, the clear or the
 * readback goes wrong.
 */
/*
 * msaazs: known depth patterns in a 64x64 4-sample depth buffer, for the
 * driver's XD_DUMP_ZS (the per-sample layout): pass 1 clears to 1.0 and
 * writes 0.5 where x < 16; pass 2 writes 0.25 where y < 8 (glFinish
 * between); pass 3 a triangle over the lower right corner at 0.75
 * (partly covered pixels along its edge).
 */
static int msaa_zs_layout(void)
{
   GLuint fb, rb[2];
   const int S = 64;
   typedef void (*rb_ms_fn)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
   rb_ms_fn rb_ms = (rb_ms_fn)eglGetProcAddress("glRenderbufferStorageMultisample");
   glGenFramebuffers(1, &fb);
   glGenRenderbuffers(2, rb);
   glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
   rb_ms(GL_RENDERBUFFER, 4, 0x8058 /* RGBA8 */, S, S);
   glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
   rb_ms(GL_RENDERBUFFER, 4, 0x8CAC /* DEPTH_COMPONENT32F */, S, S);
   glBindFramebuffer(GL_FRAMEBUFFER, fb);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
   printf("msaazs: status %#x\n", glCheckFramebufferStatus(GL_FRAMEBUFFER));
   GLuint p = uni_prog("attribute vec3 a_pos;\nvoid main() { gl_Position = vec4(a_pos, 1.0); }\n",
                       "precision mediump float;\nvoid main() { gl_FragColor = vec4(1.0); }\n");
   glUseProgram(p);
   glViewport(0, 0, S, S);
   glEnable(GL_DEPTH_TEST);
   glDepthFunc(GL_ALWAYS);
   glClearDepthf(1.0f);
   glClearColor(0, 0, 0, 1);
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   /* window depth = z * 0.5 + 0.5 */
   const float left[] = { -1, -1, 0, -0.5f, -1, 0, -1, 1, 0, -0.5f, -1, 0, -0.5f, 1, 0, -1, 1, 0 };
   const float bottom[] = { -1, -1, -0.5f, 1, -1, -0.5f, -1, -0.75f, -0.5f,
                            1, -1, -0.5f, 1, -0.75f, -0.5f, -1, -0.75f, -0.5f };
   const float tri[] = { 1, -1, 0.5f, 1, 0.3f, 0.5f, -0.1f, -1, 0.5f };
   glEnableVertexAttribArray(0);
   glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, left);
   glDrawArrays(GL_TRIANGLES, 0, 6);
   glFinish();
   glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, bottom);
   glDrawArrays(GL_TRIANGLES, 0, 6);
   glFinish();
   glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, tri);
   glDrawArrays(GL_TRIANGLES, 0, 3);
   glFinish();
   printf("msaazs: GL error %#x\n", glGetError());
   return 0;
}

/*
 * msrtt: EXT_multisampled_render_to_texture against a multisampled
 * renderbuffer. One triangle (white on black) into a 64x64 RGBA8 texture
 * attached with glFramebufferTexture2DMultisampleEXT at 4 samples, and into
 * a 4-sample renderbuffer resolved by glBlitFramebuffer: both images must be
 * the same, and pixels along the edge must be partly covered (neither 0 nor
 * 255), which a single-sampled draw never gives.
 */
static int msrtt_check(void)
{
   typedef void (*fbt_ms_fn)(GLenum, GLenum, GLenum, GLuint, GLint, GLsizei);
   typedef void (*rb_ms_fn)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
   typedef void (*blit_fn)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield,
                           GLenum);
   fbt_ms_fn fbt_ms = (fbt_ms_fn)eglGetProcAddress("glFramebufferTexture2DMultisampleEXT");
   rb_ms_fn rb_ms = (rb_ms_fn)eglGetProcAddress("glRenderbufferStorageMultisample");
   blit_fn blit = (blit_fn)eglGetProcAddress("glBlitFramebuffer");
   const int S = 64;
   static unsigned char a[64 * 64 * 4], b[64 * 64 * 4];
   if (!fbt_ms || !rb_ms || !blit) {
      printf("msrtt: entry points missing\n");
      return 1;
   }
   GLuint p = uni_prog("attribute vec2 a_pos;\nvoid main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n",
                       "precision mediump float;\nvoid main() { gl_FragColor = vec4(1.0); }\n");
   const float tri[] = { -0.9f, -0.8f, 0.85f, -0.3f, -0.2f, 0.9f };
   GLuint fb[3], tex[2], rb;
   glGenFramebuffers(3, fb);
   glGenTextures(2, tex);
   glGenRenderbuffers(1, &rb);
   for (int i = 0; i < 2; ++i) {
      glBindTexture(GL_TEXTURE_2D, tex[i]);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, S, S, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   }
   /* fb[0]: the texture rendered at 4 samples */
   glBindFramebuffer(GL_FRAMEBUFFER, fb[0]);
   fbt_ms(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[0], 0, 4);
   GLint got = 0;
   glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                         0x8D6C /* TEXTURE_SAMPLES_EXT */, &got);
   printf("msrtt: status %#x, samples %d\n", glCheckFramebufferStatus(GL_FRAMEBUFFER), got);
   /* fb[1]: a 4-sample renderbuffer, resolved into fb[2]'s texture */
   glBindRenderbuffer(GL_RENDERBUFFER, rb);
   rb_ms(GL_RENDERBUFFER, 4, 0x8058 /* RGBA8 */, S, S);
   glBindFramebuffer(GL_FRAMEBUFFER, fb[1]);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
   glBindFramebuffer(GL_FRAMEBUFFER, fb[2]);
   glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[1], 0);
   glUseProgram(p);
   glViewport(0, 0, S, S);
   glEnableVertexAttribArray(0);
   glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, tri);
   for (int i = 0; i < 2; ++i) {
      glBindFramebuffer(GL_FRAMEBUFFER, fb[i]);
      glClearColor(0, 0, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLES, 0, 3);
   }
   glBindFramebuffer(0x8CA8 /* READ */, fb[1]);
   glBindFramebuffer(0x8CA9 /* DRAW */, fb[2]);
   blit(0, 0, S, S, 0, 0, S, S, GL_COLOR_BUFFER_BIT, GL_NEAREST);
   glBindFramebuffer(GL_FRAMEBUFFER, fb[0]);
   glReadPixels(0, 0, S, S, GL_RGBA, GL_UNSIGNED_BYTE, a);
   glBindFramebuffer(GL_FRAMEBUFFER, fb[2]);
   glReadPixels(0, 0, S, S, GL_RGBA, GL_UNSIGNED_BYTE, b);
   int diff = 0, partial = 0, lit = 0, worst = 0;
   for (int i = 0; i < S * S; ++i) {
      const int d = abs(a[4 * i] - b[4 * i]);
      diff += d > 1;
      worst = d > worst ? d : worst;
      partial += a[4 * i] > 0 && a[4 * i] < 255;
      lit += a[4 * i] == 255;
   }
   const int ok = diff == 0 && partial > 0 && lit > 0 && glGetError() == GL_NO_ERROR;
   printf("msrtt: against a resolved 4-sample renderbuffer %-8s (%d pixels differ, worst %d; "
          "%d lit, %d partly covered)\n", ok ? "same" : "WRONG", diff, worst, lit, partial);
   return !ok;
}

/*
 * msstencil: stencil-then-cover (Skia's atlas path renderer draws its
 * masks so) at 4 samples against 1. A hexagram's two triangles invert the
 * stencil (even-odd: the six points set, the middle clear), then a quad
 * covers where the stencil is set. Colour RGBA8 or R8, stencil
 * STENCIL_INDEX8 or DEPTH24_STENCIL8, resolved by glBlitFramebuffer; a
 * pixel that is on in one and off in the other (difference over 200)
 * is wrong, edges may differ by coverage.
 */
static int msstencil_check(void)
{
   typedef void (*rb_ms_fn)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
   typedef void (*blit_fn)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield,
                           GLenum);
   rb_ms_fn rb_ms = (rb_ms_fn)eglGetProcAddress("glRenderbufferStorageMultisample");
   blit_fn blit = (blit_fn)eglGetProcAddress("glBlitFramebuffer");
   const int S = 64;
   static unsigned char img[2][64 * 64 * 4];
   const GLenum colors[] = { 0x8058 /* RGBA8 */, 0x8229 /* R8 */ };
   const GLenum stencils[] = { 0x8D48 /* STENCIL_INDEX8 */, 0x88F0 /* DEPTH24_STENCIL8 */ };
   const char *cname[] = { "RGBA8", "R8" }, *sname[] = { "S8", "D24S8" };
   int fails = 0;
   GLuint p = uni_prog("attribute vec2 a_pos;\nvoid main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n",
                       "precision mediump float;\nvoid main() { gl_FragColor = vec4(1.0); }\n");
   const float hex[] = { 0.0f, 0.9f, -0.8f, -0.5f, 0.8f, -0.5f,
                         0.0f, -0.9f, 0.8f, 0.5f, -0.8f, 0.5f };
   const float quad[] = { -1, -1, 1, -1, -1, 1, 1, -1, 1, 1, -1, 1 };
   glUseProgram(p);
   glViewport(0, 0, S, S);
   glEnableVertexAttribArray(0);
   for (int ci = 0; ci < 2; ++ci)
   for (int si = 0; si < 2; ++si) {
      for (int k = 0; k < 2; ++k) {
         const int samples = k ? 4 : 0;
         GLuint fb[2], rb[2], tex;
         glGenFramebuffers(2, fb);
         glGenRenderbuffers(2, rb);
         glGenTextures(1, &tex);
         glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
         rb_ms(GL_RENDERBUFFER, samples, colors[ci], S, S);
         glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
         rb_ms(GL_RENDERBUFFER, samples, stencils[si], S, S);
         glBindFramebuffer(GL_FRAMEBUFFER, fb[0]);
         glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
         glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
         if (si)
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
         const GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
         glClearColor(0, 0, 0, 0);
         glClearStencil(0);
         glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
         glEnable(GL_STENCIL_TEST);
         glStencilFunc(GL_ALWAYS, 0, 0xff);
         glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT);
         glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
         glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, hex);
         glDrawArrays(GL_TRIANGLES, 0, 6);
         glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
         glStencilFunc(GL_NOTEQUAL, 0, 0xff);
         glStencilOp(GL_KEEP, GL_KEEP, GL_ZERO);
         glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, quad);
         glDrawArrays(GL_TRIANGLES, 0, 6);
         glDisable(GL_STENCIL_TEST);
         /* resolve (or copy) into an RGBA8 texture and read that */
         glBindTexture(GL_TEXTURE_2D, tex);
         glTexImage2D(GL_TEXTURE_2D, 0, ci ? 0x8229 : GL_RGBA, S, S, 0, ci ? 0x1903 : GL_RGBA,
                      GL_UNSIGNED_BYTE, NULL);
         glBindFramebuffer(GL_FRAMEBUFFER, fb[1]);
         glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
         glBindFramebuffer(0x8CA8, fb[0]);
         glBindFramebuffer(0x8CA9, fb[1]);
         blit(0, 0, S, S, 0, 0, S, S, GL_COLOR_BUFFER_BIT, GL_NEAREST);
         glBindFramebuffer(GL_FRAMEBUFFER, fb[1]);
         glReadPixels(0, 0, S, S, GL_RGBA, GL_UNSIGNED_BYTE, img[k]);
         if (st != GL_FRAMEBUFFER_COMPLETE)
            printf("msstencil: %s %s %d samples: status %#x\n", cname[ci], sname[si], samples, st);
         glBindFramebuffer(GL_FRAMEBUFFER, 0);
         glDeleteFramebuffers(2, fb);
         glDeleteRenderbuffers(2, rb);
         glDeleteTextures(1, &tex);
      }
      int wrong = 0, on = 0, partial = 0;
      for (int i = 0; i < S * S; ++i) {
         wrong += abs(img[0][4 * i] - img[1][4 * i]) > 200;
         on += img[0][4 * i] == 255;
         partial += img[1][4 * i] > 0 && img[1][4 * i] < 255;
      }
      const int ok = !wrong && on > 0 && partial > 0;
      fails += !ok;
      printf("msstencil: %-5s %-5s 4 samples against 1 %-6s (%d pixels wrong, %d on, %d partly "
             "covered; GL error %#x)\n", cname[ci], sname[si], ok ? "same" : "WRONG", wrong, on,
             partial, glGetError());
   }
   return fails != 0;
}

/*
 * mswedge: Skia's atlas mask of a round cap 1.1 pixels wide (zero-length
 * paths GM): four wedges from the pixel centre (1.5, 1.5) of a 64x16 R8
 * target to a circle of radius 0.55 (the wedges' shared corner is the
 * pixel centre itself), stencilled with wrapping increments (front) and
 * decrements (back), then the circle's bounding box covered where the
 * stencil is not 0. At 4 samples each sample lies in one wedge: the pixel
 * must come out set. Prints the pixel at 1 and 4 samples.
 */
static int mswedge_check(void)
{
   typedef void (*rb_ms_fn)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
   typedef void (*blit_fn)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield,
                           GLenum);
   rb_ms_fn rb_ms = (rb_ms_fn)eglGetProcAddress("glRenderbufferStorageMultisample");
   blit_fn blit = (blit_fn)eglGetProcAddress("glBlitFramebuffer");
   const int AW = 64, AH = 16;
   static unsigned char px[64 * 16 * 4];
   int ret = 0;
   GLuint p = uni_prog("attribute vec2 a_pos;\nvoid main() { gl_Position = vec4(a_pos / vec2(32.0, 8.0) - 1.0, 0.0, 1.0); }\n",
                       "precision mediump float;\nvoid main() { gl_FragColor = vec4(1.0); }\n");
   const float c = getenv("MSW_C") ? atof(getenv("MSW_C")) : 1.5f;
   const float r = getenv("MSW_R") ? atof(getenv("MSW_R")) : 0.55f;
   const int mode = getenv("MSW_MODE") ? atoi(getenv("MSW_MODE")) : 0; /* 1 invert, 2 colour */
   /* fan point, p0, p2 of each quarter (as Skia's resolve level 0 wedges) */
   const float wedges[] = { c, c, c + r, c, c, c + r,   c, c, c, c + r, c - r, c,
                            c, c, c - r, c, c, c - r,   c, c, c, c - r, c + r, c };
   const float cover[] = { c - r, c - r, c + r, c - r, c - r, c + r,
                           c + r, c - r, c + r, c + r, c - r, c + r };
   glUseProgram(p);
   glEnableVertexAttribArray(0);
   for (int k = 0; k < 2; ++k) {
      const int samples = k ? 4 : 0;
      GLuint fb[2], rb[2], tex;
      glGenFramebuffers(2, fb);
      glGenRenderbuffers(2, rb);
      glGenTextures(1, &tex);
      glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
      rb_ms(GL_RENDERBUFFER, samples, 0x8229 /* R8 */, AW, AH);
      glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
      rb_ms(GL_RENDERBUFFER, samples, 0x88F0 /* DEPTH24_STENCIL8 */, AW, AH);
      glBindFramebuffer(GL_FRAMEBUFFER, fb[0]);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
      glViewport(0, 0, AW, AH);
      glClearColor(0, 0, 0, 0);
      glClearStencil(0);
      glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
      if (mode == 2) {
         glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, wedges);
         glDrawArrays(GL_TRIANGLES, 0, 12);
      } else {
         glEnable(GL_STENCIL_TEST);
         glStencilFunc(GL_ALWAYS, 0, 0xff);
         if (mode == 1) {
            glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT);
         } else {
            glStencilOpSeparate(GL_FRONT, GL_KEEP, GL_KEEP, 0x8507 /* INCR_WRAP */);
            glStencilOpSeparate(GL_BACK, GL_KEEP, GL_KEEP, 0x8508 /* DECR_WRAP */);
         }
         glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
         glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, wedges);
         glDrawArrays(GL_TRIANGLES, 0, 12);
         glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
         glStencilFunc(GL_NOTEQUAL, 0, 0xff);
         glStencilOp(GL_KEEP, GL_KEEP, GL_ZERO);
         glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, cover);
         glDrawArrays(GL_TRIANGLES, 0, 6);
         glDisable(GL_STENCIL_TEST);
      }
      glBindTexture(GL_TEXTURE_2D, tex);
      glTexImage2D(GL_TEXTURE_2D, 0, 0x8229, AW, AH, 0, 0x1903, GL_UNSIGNED_BYTE, NULL);
      glBindFramebuffer(GL_FRAMEBUFFER, fb[1]);
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
      glBindFramebuffer(0x8CA8, fb[0]);
      glBindFramebuffer(0x8CA9, fb[1]);
      blit(0, 0, AW, AH, 0, 0, AW, AH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
      glBindFramebuffer(GL_FRAMEBUFFER, fb[1]);
      glReadPixels(0, 0, AW, AH, GL_RGBA, GL_UNSIGNED_BYTE, px);
      int lit = 0;
      for (int i = 0; i < AW * AH; ++i)
         lit += px[4 * i] != 0;
      printf("mswedge: %d samples: pixel (1,1) %3u, %d pixels set (GL error %#x)\n", samples,
             px[4 * (AW + 1)], lit, glGetError());
      if (samples && !px[4 * (AW + 1)])
         ret = 1;
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      glDeleteFramebuffers(2, fb);
      glDeleteRenderbuffers(2, rb);
      glDeleteTextures(1, &tex);
   }
   return ret;
}

/*
 * msspos: where the 4 samples of a pixel are. A rectangle from the left
 * edge to x = 1 + t/16 (then from the bottom to y = 1 + t/16) drawn into a
 * 4-sample RGBA8 renderbuffer, resolved; pixel (1,1)'s value counts the
 * samples left of (below) the edge. The steps give the samples' x and y in
 * 16ths of a pixel (GL's standard positions: 2, 6, 10, 14).
 */
static int msspos_check(void)
{
   typedef void (*rb_ms_fn)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
   typedef void (*blit_fn)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield,
                           GLenum);
   rb_ms_fn rb_ms = (rb_ms_fn)eglGetProcAddress("glRenderbufferStorageMultisample");
   blit_fn blit = (blit_fn)eglGetProcAddress("glBlitFramebuffer");
   const int S = 16;
   unsigned char px[16 * 16 * 4];
   GLuint p = uni_prog("attribute vec2 a_pos;\nvoid main() { gl_Position = vec4(a_pos / 8.0 - 1.0, 0.0, 1.0); }\n",
                       "precision mediump float;\nvoid main() { gl_FragColor = vec4(1.0); }\n");
   GLuint fb[2], rb, tex;
   glGenFramebuffers(2, fb);
   glGenRenderbuffers(1, &rb);
   glGenTextures(1, &tex);
   glBindRenderbuffer(GL_RENDERBUFFER, rb);
   rb_ms(GL_RENDERBUFFER, 4, 0x8058, S, S);
   glBindFramebuffer(GL_FRAMEBUFFER, fb[0]);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
   glBindTexture(GL_TEXTURE_2D, tex);
   glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, S, S, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   glBindFramebuffer(GL_FRAMEBUFFER, fb[1]);
   glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
   glUseProgram(p);
   glViewport(0, 0, S, S);
   glEnableVertexAttribArray(0);
   for (int axis = 0; axis < 2; ++axis) {
      printf("msspos: %s:", axis ? "y" : "x");
      for (int t = 0; t <= 16; ++t) {
         const float e = 1.0f + t / 16.0f;
         const float q[] = { 0, 0, axis ? 16 : e, 0, 0, axis ? e : 16,
                             axis ? 16 : e, 0, axis ? 16 : e, axis ? e : 16, 0, axis ? e : 16 };
         glBindFramebuffer(GL_FRAMEBUFFER, fb[0]);
         glClearColor(0, 0, 0, 0);
         glClear(GL_COLOR_BUFFER_BIT);
         glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, q);
         glDrawArrays(GL_TRIANGLES, 0, 6);
         glBindFramebuffer(0x8CA8, fb[0]);
         glBindFramebuffer(0x8CA9, fb[1]);
         blit(0, 0, S, S, 0, 0, S, S, GL_COLOR_BUFFER_BIT, GL_NEAREST);
         glBindFramebuffer(GL_FRAMEBUFFER, fb[1]);
         glReadPixels(0, 0, S, S, GL_RGBA, GL_UNSIGNED_BYTE, px);
         printf(" %d", (px[4 * (S + 1)] * 4 + 127) / 255);
      }
      printf("\n");
   }
   return 0;
}

static int rtformat_suite(void)
{
   tex_storage_fn storage = (tex_storage_fn)eglGetProcAddress("glTexStorage2D");
   clear_bufferfv_fn cfv = (clear_bufferfv_fn)eglGetProcAddress("glClearBufferfv");
   clear_bufferuiv_fn cuiv = (clear_bufferuiv_fn)eglGetProcAddress("glClearBufferuiv");
   clear_bufferiv_fn civ = (clear_bufferiv_fn)eglGetProcAddress("glClearBufferiv");
   static const struct { const char *name; GLenum ifmt, fmt, type; int kind, comps; } f[] = {
      { "r32f", 0x822E, 0x1903, GL_FLOAT, 0, 1 },        { "rg32f", 0x8230, 0x8227, GL_FLOAT, 0, 2 },
      { "rgba32f", 0x8814, GL_RGBA, GL_FLOAT, 0, 4 },    { "rgba16f", 0x881A, GL_RGBA, GL_FLOAT, 0, 4 },
      { "r32ui", 0x8236, 0x8D94, GL_UNSIGNED_INT, 1, 1 }, { "rg32ui", 0x823C, 0x8228, GL_UNSIGNED_INT, 1, 2 },
      { "rgba32ui", 0x8D70, 0x8D99, GL_UNSIGNED_INT, 1, 4 }, { "rgba32i", 0x8D82, 0x8D99, GL_INT, 2, 4 },
      { "rgba16ui", 0x8D76, 0x8D99, GL_UNSIGNED_INT, 1, 4 }, { "rgba8", GL_RGBA8_OES, GL_RGBA, GL_UNSIGNED_BYTE, 3, 4 },
   };
   if (!storage || !cfv || !cuiv || !civ) {
      printf("rtformats: no ES 3.0 entry points\n");
      return 1;
   }
   glGenBuffers(1, &prim_vbo);
   for (unsigned i = 0; i < sizeof(f) / sizeof(f[0]); ++i) {
      GLuint tex, fbo;
      glGenTextures(1, &tex);
      glBindTexture(GL_TEXTURE_2D, tex);
      storage(GL_TEXTURE_2D, 1, f[i].ifmt, 16, 16);
      glGenFramebuffers(1, &fbo);
      glBindFramebuffer(GL_FRAMEBUFFER, fbo);
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
      GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
      glViewport(0, 0, 16, 16);
      static const char *vs = "#version 300 es\nin vec2 a_pos;\nin vec4 a_col;\n"
                              "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n";
      const char *fs = f[i].kind == 1 ? "#version 300 es\nout highp uvec4 o;\nvoid main() { o = uvec4(1u, 2u, 3u, 4u); }\n"
                     : f[i].kind == 2 ? "#version 300 es\nout highp ivec4 o;\nvoid main() { o = ivec4(-1, 2, -3, 4); }\n"
                     : f[i].kind == 3 ? "#version 300 es\nout highp vec4 o;\nvoid main() { o = vec4(0.25, 0.5, 0.75, 1.0); }\n"
                                      : "#version 300 es\nout highp vec4 o;\nvoid main() { o = vec4(1.5, -2.5, 3.25, 100000.0); }\n";
      /* first an upload read back without drawing: the layout and the
       * readback alone (rows of 16 pixels, 16 bytes each at most) */
      {
         static uint32_t up[16 * 16 * 4];
         for (unsigned k = 0; k < 16 * 16 * 4; ++k)
            up[k] = f[i].kind == 0 && f[i].type == GL_FLOAT ? 0x40400000u + k : 0x10 + k;
         if (f[i].ifmt != 0x881A) {   /* not rgba16f (half floats to upload) */
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 16, 16, f[i].fmt, f[i].type, up);
            uint32_t rb[4] = { 0xdeadbeef, 0xdeadbeef, 0xdeadbeef, 0xdeadbeef };
            glReadPixels(1, 0, 1, 1, f[i].kind == 3 ? GL_RGBA : f[i].kind ? 0x8D99 : GL_RGBA,
                         f[i].kind == 3 ? GL_UNSIGNED_BYTE : f[i].type, rb);
            printf("rtformats: %-9s upload  %08x %08x %08x %08x (pixel 1 uploaded as %08x...; GL error %#x)\n",
                   f[i].name, rb[0], rb[1], rb[2], rb[3], up[f[i].kind == 3 ? 1 : f[i].comps],
                   glGetError());
         }
      }
      uni_prog(vs, fs);
      const float quad[6][6] = { { 0, 0, 0, 0, 0, 1 }, { W, 0, 0, 0, 0, 1 }, { 0, H, 0, 0, 0, 1 },
                                 { W, 0, 0, 0, 0, 1 }, { W, H, 0, 0, 0, 1 }, { 0, H, 0, 0, 0, 1 } };
      prim_draw(GL_TRIANGLES, &quad[0][0], 6);
      uint32_t px[4] = { 0xdeadbeef, 0xdeadbeef, 0xdeadbeef, 0xdeadbeef };
      GLenum rfmt = f[i].kind == 3 ? GL_RGBA : f[i].kind ? 0x8D99 : GL_RGBA;   /* RGBA, RGBA_INTEGER */
      GLenum rtype = f[i].kind == 3 ? GL_UNSIGNED_BYTE : f[i].type;
      glReadPixels(8, 8, 1, 1, rfmt, rtype, px);
      GLenum e1 = glGetError();
      printf("rtformats: %-9s status %#x draw  %08x %08x %08x %08x (GL error %#x)\n", f[i].name, st,
             px[0], px[1], px[2], px[3], e1);
      if (f[i].kind == 0) {
         static const float c[4] = { -7.5f, 0.125f, 65504.0f, 2.0f };
         cfv(0x1800 /* GL_COLOR */, 0, c);
      } else if (f[i].kind == 1) {
         static const GLuint c[4] = { 9, 10, 11, 12 };
         cuiv(0x1800 /* GL_COLOR */, 0, c);
      } else if (f[i].kind == 2) {
         static const GLint c[4] = { -9, 10, -11, 12 };
         civ(0x1800 /* GL_COLOR */, 0, c);
      } else {
         static const float c[4] = { 1.0f, 0.0f, 0.5f, 1.0f };
         cfv(0x1800 /* GL_COLOR */, 0, c);
      }
      memset(px, 0xef, sizeof(px));
      glReadPixels(8, 8, 1, 1, rfmt, rtype, px);
      GLenum e2 = glGetError();
      printf("rtformats: %-9s clear %08x %08x %08x %08x (GL error %#x)\n", f[i].name,
             px[0], px[1], px[2], px[3], e2);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      glDeleteFramebuffers(1, &fbo);
      glDeleteTextures(1, &tex);
   }
   return 0;
}

static int query_suite(void)
{
   gen_queries_fn gen = (gen_queries_fn)eglGetProcAddress("glGenQueries");
   query_fn begin = (query_fn)eglGetProcAddress("glBeginQuery");
   end_query_fn end = (end_query_fn)eglGetProcAddress("glEndQuery");
   query_result_fn result = (query_result_fn)eglGetProcAddress("glGetQueryObjectuiv");
   if (!gen || !begin || !end || !result) {
      printf("queries: no glGenQueries (an ES 3.0 context is needed)\n");
      return 1;
   }
   glGenBuffers(1, &prim_vbo);
   glViewport(0, 0, W, H);
   glClearColor(0, 0, 0, 1);
   uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
            "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); v_col = a_col; }\n",
            "precision mediump float;\nvarying vec4 v_col;\n"
            "void main() { gl_FragColor = v_col; }\n");
   const float in[6][6] = { { 8, 8, 0, 1, 0, 1 },  { 40, 8, 0, 1, 0, 1 },  { 8, 40, 0, 1, 0, 1 },
                            { 40, 8, 0, 1, 0, 1 }, { 40, 40, 0, 1, 0, 1 }, { 8, 40, 0, 1, 0, 1 } };
   float out[6][6], hidden[6][6];
   memcpy(out, in, sizeof(out));
   memcpy(hidden, in, sizeof(hidden));
   for (int v = 0; v < 6; ++v) {
      out[v][0] += 3 * W;           /* off to the right */
      hidden[v][0] += 16;           /* overlapping the visible quad's depth */
   }
   GLuint q[3];   /* q[2]: the conservative kind (a query's target stays its first) */
   gen(3, q);
   GLenum err = glGetError();

   /* the depth: everything at 0 where the hidden quad goes, written first */
   struct { const char *name; int flush_first, vis_first, hid, conservative; GLuint want; } cases[] = {
      { "visible quad", 0, 1, 0, 0, 1 },
      { "quad failing the depth test", 0, 0, 1, 0, 0 },
      { "quad outside the target", 0, 0, 0, 0, 0 },
      { "no draw", 0, -1, 0, 0, 0 },
      { "visible, glFlush, hidden", 1, 1, 1, 0, 1 },
      { "hidden, glFlush, visible", 1, 0, 1, 0, 1 },
      { "conservative, visible quad", 0, 1, 0, 1, 1 },
   };
   for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      glEnable(GL_DEPTH_TEST);
      glDepthFunc(GL_ALWAYS);
      prim_draw(GL_TRIANGLES, &hidden[0][0], 6);   /* depth 0.5 there */
      glDepthFunc(GL_LESS);
      const GLuint qc = cases[c].conservative ? q[2] : q[0];
      begin(cases[c].conservative ? XT_ANY_SAMPLES_PASSED_CONSERVATIVE : XT_ANY_SAMPLES_PASSED,
            qc);
      if (cases[c].flush_first) {
         prim_draw(GL_TRIANGLES, cases[c].vis_first ? &in[0][0] : &hidden[0][0], 6);
         glFlush();
         prim_draw(GL_TRIANGLES, cases[c].vis_first ? &hidden[0][0] : &in[0][0], 6);
      } else if (cases[c].vis_first == 1) {
         /* the visible quad, nearer than the hidden one's depth: draw it at
          * the left, where the depth is still the clear */
         prim_draw(GL_TRIANGLES, &in[0][0], 6);
      } else if (cases[c].vis_first == 0) {
         prim_draw(GL_TRIANGLES, cases[c].hid ? &hidden[0][0] : &out[0][0], 6);
      }
      end(cases[c].conservative ? XT_ANY_SAMPLES_PASSED_CONSERVATIVE : XT_ANY_SAMPLES_PASSED);
      GLuint got = 2;
      result(qc, XT_QUERY_RESULT, &got);
      glDisable(GL_DEPTH_TEST);
      printf("queries: %-44s %s (got %u, want %u)\n", cases[c].name,
             got == cases[c].want ? "as expected" : "WRONG", got, cases[c].want);
      prim_bad += got != cases[c].want;
   }
   /* two queries in one pass: visible into q[0], hidden into q[1] */
   {
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      glEnable(GL_DEPTH_TEST);
      glDepthFunc(GL_ALWAYS);
      prim_draw(GL_TRIANGLES, &hidden[0][0], 6);
      glDepthFunc(GL_LESS);
      begin(XT_ANY_SAMPLES_PASSED, q[0]);
      prim_draw(GL_TRIANGLES, &in[0][0], 6);
      end(XT_ANY_SAMPLES_PASSED);
      begin(XT_ANY_SAMPLES_PASSED, q[1]);
      prim_draw(GL_TRIANGLES, &hidden[0][0], 6);
      end(XT_ANY_SAMPLES_PASSED);
      GLuint a = 2, b = 2;
      result(q[0], XT_QUERY_RESULT, &a);
      result(q[1], XT_QUERY_RESULT, &b);
      glDisable(GL_DEPTH_TEST);
      printf("queries: %-44s %s (got %u %u, want 1 0)\n", "two queries in one pass",
             a == 1 && b == 0 ? "as expected" : "WRONG", a, b);
      prim_bad += !(a == 1 && b == 0);
      /* q[0] begun again over the hidden quad alone: its old 1 is gone */
      begin(XT_ANY_SAMPLES_PASSED, q[0]);
      glEnable(GL_DEPTH_TEST);
      prim_draw(GL_TRIANGLES, &hidden[0][0], 6);
      glDisable(GL_DEPTH_TEST);
      end(XT_ANY_SAMPLES_PASSED);
      a = 2;
      result(q[0], XT_QUERY_RESULT, &a);
      printf("queries: %-44s %s (got %u, want 0)\n", "a query begun again",
             a == 0 ? "as expected" : "WRONG", a);
      prim_bad += a != 0;
   }
   err |= glGetError();
   printf("queries: %s (GL error %#x)\n", prim_bad ? "SOME WRONG" : "all as expected", err);
   return prim_bad || err ? 1 : 0;
}

static int point_suite(void)
{
   static unsigned char got[W * H * 4], ref[W * H * 4];
   static const unsigned char green[3] = { 0, 255, 0 };
   glGenBuffers(1, &prim_vbo);
   glViewport(0, 0, W, H);
   glClearColor(0, 0, 0, 1);
   /* the size from the colour attribute's alpha * 64 */
   GLuint ps = uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
                        "void main() { gl_Position = vec4(a_pos, 0.0, 1.0);\n"
                        "gl_PointSize = a_col.a * 64.0; v_col = vec4(a_col.rgb, 1.0); }\n",
                        "precision mediump float;\nvarying vec4 v_col;\n"
                        "void main() { gl_FragColor = v_col; }\n");
   GLint range[2] = { 0, 0 };
   glGetIntegerv(GL_ALIASED_POINT_SIZE_RANGE, range);
   printf("points: GL_ALIASED_POINT_SIZE_RANGE %d..%d\n", range[0], range[1]);

   /* one size per draw, odd sizes on pixel centres, even on corners */
   static const int sizes[] = { 1, 2, 3, 4, 7, 8, 16, 31 };
   for (unsigned k = 0; k < sizeof(sizes) / sizeof(sizes[0]); ++k) {
      const float sz = sizes[k], x = sizes[k] & 1 ? 30.5f : 30.0f, y = sizes[k] & 1 ? 33.5f : 33.0f;
      const float v[6] = { x, y, 0, 1, 0, sz / 64 };
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_POINTS, v, 1);
      prim_read(got);
      sc_black(ref);
      pt_fill(ref, x, y, sz, green);
      char name[64];
      snprintf(name, sizeof(name), "size %d", sizes[k]);
      prim_compare(name, got, ref, NULL);
   }
   /* several sizes in one draw (per vertex) */
   {
      const float v[4][6] = { { 8.5f, 8.5f, 1, 0, 0, 5 / 64.0f }, { 40, 12, 0, 1, 0, 10 / 64.0f },
                              { 20, 44, 0, 0, 1, 14 / 64.0f }, { 52.5f, 50.5f, 1, 1, 0, 9 / 64.0f } };
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_POINTS, &v[0][0], 4);
      prim_read(got);
      sc_black(ref);
      for (int i = 0; i < 4; ++i) {
         const unsigned char c[3] = { (unsigned char)(v[i][2] * 255), (unsigned char)(v[i][3] * 255),
                                      (unsigned char)(v[i][4] * 255) };
         pt_fill(ref, v[i][0], v[i][1], v[i][5] * 64, c);
      }
      prim_compare("four sizes in one draw", got, ref, NULL);
   }
   /* the clamps: 0 draws one pixel, 1000 (past the range) covers it all */
   {
      const float v0[6] = { 20.5f, 20.5f, 0, 1, 0, 0 };
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_POINTS, v0, 1);
      prim_read(got);
      sc_black(ref);
      pt_fill(ref, 20.5f, 20.5f, 1, green);
      prim_compare("size 0 drawn as 1", got, ref, NULL);
      const float v1[6] = { 32, 32, 0, 1, 0, 1000 / 64.0f };
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_POINTS, v1, 1);
      prim_read(got);
      sc_black(ref);
      pt_fill(ref, 32, 32, 511, green);
      prim_compare("size 1000 clamped (covers the surface)", got, ref, NULL);
   }
   /* gl_PointCoord across a 16-pixel point: (0, 0) at its top left */
   {
      GLuint pc = uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\n"
                           "void main() { gl_Position = vec4(a_pos, 0.0, 1.0);\n"
                           "gl_PointSize = 16.0; }\n",
                           "precision mediump float;\n"
                           "void main() { gl_FragColor = vec4(gl_PointCoord, 0.0, 1.0); }\n");
      (void)pc;
      GLuint fb, cb;
      glGenFramebuffers(1, &fb);
      glBindFramebuffer(GL_FRAMEBUFFER, fb);
      glGenRenderbuffers(1, &cb);
      glBindRenderbuffer(GL_RENDERBUFFER, cb);
      glRenderbufferStorage(GL_RENDERBUFFER, 0x8058 /* GL_RGBA8_OES */, W, H);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, cb);
      for (int fbo = 0; fbo < 2; ++fbo) {
         glBindFramebuffer(GL_FRAMEBUFFER, fbo ? fb : 0);
         const float v[6] = { 24, 40, 1, 1, 1, 1 };
         glClear(GL_COLOR_BUFFER_BIT);
         prim_draw(GL_POINTS, v, 1);
         prim_read(got);
         unsigned bad = 0;
         int first = -1;
         for (int j = 0; j < H; ++j)
            for (int i = 0; i < W; ++i) {
               const unsigned char *g = got + 4 * (j * W + i);
               int in = i >= 16 && i < 32 && j >= 32 && j < 48;
               /* GL's window y grows upwards: the point's top is y 48 */
               int er = in ? (int)((i + 0.5f - 16) / 16 * 255 + 0.5f) : 0;
               int eg = in ? (int)((48 - (j + 0.5f)) / 16 * 255 + 0.5f) : 0;
               if (abs(g[0] - er) > 2 || abs(g[1] - eg) > 2 || g[2]) {
                  bad++;
                  if (first < 0)
                     first = j * W + i;
               }
            }
         printf("prim: %-44s %s (%u pixels differ)\n",
                fbo ? "gl_PointCoord, 16 pixels (FBO)" : "gl_PointCoord, 16 pixels",
                bad ? "DIFFERS" : "identical", bad);
         if (bad)
            printf("   first at (%d,%d): got %02x%02x%02x\n", first % W, first / W, got[4 * first],
                   got[4 * first + 1], got[4 * first + 2]);
         prim_bad += bad != 0;
      }
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
   }
   (void)ps;
   printf("points: %s (GL error %#x)\n", prim_bad ? "FAILED" : "all as expected", glGetError());
   return prim_bad != 0;
}

/* ---- offset: glPolygonOffset against depths worked out on the CPU ---- */

static GLint po_z, po_zx;

/* a quad over GL pixels x0..x1 (all rows), z = z0 + zx * NDC x */
static void po_quad(int x0, int x1, float z0, float zx, float r, float g, float b)
{
   const float q[6][6] = { { x0, 0, r, g, b, 1 }, { x1, 0, r, g, b, 1 }, { x0, H, r, g, b, 1 },
                           { x1, 0, r, g, b, 1 }, { x1, H, r, g, b, 1 }, { x0, H, r, g, b, 1 } };
   glUniform1f(po_z, z0);
   glUniform1f(po_zx, zx);
   prim_draw(GL_TRIANGLES, &q[0][0], 6);
}

/* a red base quad, then a green one over x0..x1 at z1 with the offset
 * (units, factor); expected green over gx0..gx1, red elsewhere */
static void po_case(const char *name, float z0, float z1, float zx, float factor, float units,
                    int gx0, int gx1)
{
   static unsigned char got[W * H * 4], ref[W * H * 4];
   static const unsigned char red[3] = { 255, 0, 0 }, green[3] = { 0, 255, 0 };

   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   po_quad(0, W, z0, zx, 1, 0, 0);
   glEnable(GL_POLYGON_OFFSET_FILL);
   glPolygonOffset(factor, units);
   po_quad(0, W, z1, zx, 0, 1, 0);
   glDisable(GL_POLYGON_OFFSET_FILL);
   prim_read(got);
   sc_black(ref);
   sc_fill(ref, 0, 0, W, H, red);
   sc_fill(ref, gx0, 0, gx1 - gx0, H, green);
   prim_compare(name, got, ref, NULL);
}

static int offset_suite(void)
{
   static unsigned char got[W * H * 4], ref[W * H * 4];
   static const unsigned char red[3] = { 255, 0, 0 }, green[3] = { 0, 255, 0 };
   GLuint p = glCreateProgram();
   GLint ok;

   glAttachShader(p, shader(GL_VERTEX_SHADER,
                            "attribute vec2 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
                            "uniform highp float u_z, u_zx;\n"
                            "void main() { gl_Position = vec4(a_pos, u_z + u_zx * a_pos.x, 1.0);\n"
                            "v_col = a_col; }\n"));
   glAttachShader(p, shader(GL_FRAGMENT_SHADER, "precision mediump float;\nvarying vec4 v_col;\n"
                            "void main() { gl_FragColor = v_col; }\n"));
   glBindAttribLocation(p, 0, "a_pos");
   glBindAttribLocation(p, 1, "a_col");
   glLinkProgram(p);
   glGetProgramiv(p, GL_LINK_STATUS, &ok);
   if (!ok)
      die("link (offset)");
   glUseProgram(p);
   po_z = glGetUniformLocation(p, "u_z");
   po_zx = glGetUniformLocation(p, "u_zx");
   glGenBuffers(1, &prim_vbo);
   glViewport(0, 0, W, H);
   glClearColor(0, 0, 0, 1);
   glClearDepthf(1);
   glEnable(GL_DEPTH_TEST);
   glDepthFunc(GL_LESS);

   /* coplanar quads at depth 0.75 (z = 0.5): GL_LESS keeps the first
    * unless the second is pulled forward */
   po_case("coplanar, no offset (red stays)", 0.5f, 0.5f, 0, 0, 0, 0, 0);
   po_case("coplanar, units -1 (green)", 0.5f, 0.5f, 0, 0, -1, 0, W);
   po_case("coplanar, units +1 (red stays)", 0.5f, 0.5f, 0, 0, 1, 0, 0);
   po_case("flat, factor -1 (no slope: red stays)", 0.5f, 0.5f, 0, -1, 0, 0, 0);
   po_case("sloped, factor -1 (green)", 0.4f, 0.4f, 0.3f, -1, 0, 0, W);
   po_case("sloped, factor +1 (red stays)", 0.4f, 0.4f, 0.3f, 1, 0, 0, 0);
   /* the units' size: the green quad 8 steps of 2^-24 behind (depth 0.75
    * + 2^-21, exact in floats); 32-bit float depth's r is 2^(e - 23) =
    * 2^-24 there, so -32 units pull it in front and -2 do not */
   po_case("8 steps behind, units -32 (green)", 0.5f, 0.5f + 1.0f / (1 << 20), 0, 0, -32, 0, W);
   po_case("8 steps behind, units -2 (red stays)", 0.5f, 0.5f + 1.0f / (1 << 20), 0, 0, -2, 0, 0);
   po_case("8 steps behind, units -9 (green)", 0.5f, 0.5f + 1.0f / (1 << 20), 0, 0, -9, 0, W);
   po_case("8 steps behind, units -7 (red stays)", 0.5f, 0.5f + 1.0f / (1 << 20), 0, 0, -7, 0, 0);

   /* three offsets in one pass, three table entries (12 bytes each):
    * thirds of the surface pulled forward, pushed back, pulled forward */
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   po_quad(0, W, 0.5f, 0, 1, 0, 0);
   glEnable(GL_POLYGON_OFFSET_FILL);
   glPolygonOffset(0, -1);
   po_quad(0, 21, 0.5f, 0, 0, 1, 0);
   glPolygonOffset(0, 1);
   po_quad(21, 43, 0.5f, 0, 0, 1, 0);
   glPolygonOffset(0, -3);
   po_quad(43, W, 0.5f, 0, 0, 1, 0);
   glDisable(GL_POLYGON_OFFSET_FILL);
   prim_read(got);
   sc_black(ref);
   sc_fill(ref, 0, 0, W, H, red);
   sc_fill(ref, 0, 0, 21, H, green);
   sc_fill(ref, 43, 0, W - 43, H, green);
   prim_compare("three offsets in one pass", got, ref, NULL);

   /* 16-bit depth across two passes: the base stored as unorm16 and
    * loaded again, then the coplanar quad with one unit either way */
   {
      GLuint fb, cb, db;
      glGenFramebuffers(1, &fb);
      glBindFramebuffer(GL_FRAMEBUFFER, fb);
      glGenRenderbuffers(1, &cb);
      glBindRenderbuffer(GL_RENDERBUFFER, cb);
      glRenderbufferStorage(GL_RENDERBUFFER, 0x8058 /* GL_RGBA8_OES */, W, H);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, cb);
      glGenRenderbuffers(1, &db);
      glBindRenderbuffer(GL_RENDERBUFFER, db);
      glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, W, H);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, db);
      if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
         die("offset: 16-bit depth framebuffer incomplete");
      for (int k = 0; k < 2; ++k) {
         glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
         po_quad(0, W, 0.5f, 0, 1, 0, 0);
         prim_read(got);   /* ends the pass: depth stored */
         glEnable(GL_POLYGON_OFFSET_FILL);
         glPolygonOffset(0, k ? 1 : -1);
         po_quad(0, W, 0.5f, 0, 0, 1, 0);
         glDisable(GL_POLYGON_OFFSET_FILL);
         prim_read(got);
         sc_black(ref);
         sc_fill(ref, 0, 0, W, H, k ? red : green);
         prim_compare(k ? "16-bit depth, next pass, units +1 (red stays)"
                        : "16-bit depth, next pass, units -1 (green)", got, ref, NULL);
      }
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
   }

   printf("offset: %s (GL error %#x)\n", prim_bad ? "FAILED" : "all as expected", glGetError());
   return prim_bad != 0;
}

/* ---- tilecheck: one pixel's raw bytes after a constant-colour draw into
 * an RGBA8 texture (with XD_TILE_F16=1 and the kernel's PBE overrides: the
 * tile's layout) ---- */

static int tile_check(void)
{
   GLuint t, fbo;
   unsigned char px[4 * 4];

   glGenBuffers(1, &tex_vbo);
   glGenTextures(1, &t);
   glBindTexture(GL_TEXTURE_2D, t);
   if (getenv("TILE_FMT") && !strcmp(getenv("TILE_FMT"), "565"))
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 32, 32, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, NULL);
   else if (getenv("TILE_FMT") && !strcmp(getenv("TILE_FMT"), "4444"))
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, NULL);
   else if (getenv("TILE_FMT") && !strcmp(getenv("TILE_FMT"), "5551"))
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, NULL);
   else
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   glGenFramebuffers(1, &fbo);
   glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
   glViewport(0, 0, 32, 32);
   glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
   glClear(GL_COLOR_BUFFER_BIT);
   tex_prog(0, "gl_FragColor = vec4(0.25, 0.5, 0.75, 1.0);");
   tex_quad(0, 0, 1, 1);
   glReadPixels(4, 4, 4, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
   printf("tilecheck: pixels (4..7,4):");
   for (int i = 0; i < 16; ++i)
      printf("%s%02x", i % 4 ? "" : " ", px[i]);
   printf("\n");
   return 0;
}

/* ---- show: a GL cube on the screen ---- */

static int kms(int fd, unsigned long req, void *arg)
{
   int r;

   do {
      r = ioctl(fd, req, arg);
   } while (r == -1 && (errno == EINTR || errno == EAGAIN));
   return r == -1 ? -errno : 0;
}

static double now_s(void)
{
   struct timespec ts;

   clock_gettime(CLOCK_MONOTONIC, &ts);
   return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void mat_mul(float r[16], const float a[16], const float b[16])
{
   float t[16];

   for (int c = 0; c < 4; ++c)          /* column-major */
      for (int rw = 0; rw < 4; ++rw) {
         t[c * 4 + rw] = 0;
         for (int k = 0; k < 4; ++k)
            t[c * 4 + rw] += a[k * 4 + rw] * b[c * 4 + k];
      }
   memcpy(r, t, sizeof(t));
}

/* the lab's cube (gpu-lab.py cube_mvp), column-major; flip: y flipped for a
 * framebuffer object scanned out top row first */
static void cube_mvp_f(double t, unsigned w, unsigned h, int flip, float m[16])
{
   const float n = 1, f = 10, sx = 0.8f * sqrtf(4.5f * 4.5f - 3) / sqrtf(3);
   const float cy = cosf(t), sy = sinf(t), cx = cosf(0.7f * t), sxr = sinf(0.7f * t);
   const float proj[16] = { sx, 0, 0, 0, 0, (flip ? -1 : 1) * sx * w / h, 0, 0, 0, 0, f / (n - f), -1,
                            0, 0, n * f / (n - f), 0 };
   const float view[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, -4.5f, 1 };
   const float ry[16] = { cy, 0, -sy, 0, 0, 1, 0, 0, sy, 0, cy, 0, 0, 0, 0, 1 };
   const float rx[16] = { 1, 0, 0, 0, 0, cx, sxr, 0, 0, -sxr, cx, 0, 0, 0, 0, 1 };

   mat_mul(m, ry, rx);
   mat_mul(m, view, m);
   mat_mul(m, proj, m);
}

static void cube_mvp(double t, unsigned w, unsigned h, float m[16])
{
   cube_mvp_f(t, w, h, 1, m);
}

/* 36 vertices: x y z, r g b a (the lab's cube_tris) */
static void cube_verts(float *out)
{
   static const int faces[6][5] = {
      { 0, 1, 1, 0, 0 }, { 0, -1, 0, 1, 1 }, { 1, 1, 0, 1, 0 },
      { 1, -1, 1, 0, 1 }, { 2, 1, 0, 0, 1 }, { 2, -1, 1, 1, 0 },
   };
   static const int quad[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
   static const int order[6] = { 0, 1, 2, 0, 2, 3 };
   int n = 0;

   for (int fc = 0; fc < 6; ++fc) {
      int ax = faces[fc][0], sg = faces[fc][1], u = (ax + 1) % 3, v = (ax + 2) % 3;
      for (int i = 0; i < 6; ++i) {
         float q[3];
         q[ax] = sg;
         q[u] = quad[order[i]][0] * sg;
         q[v] = quad[order[i]][1];
         out[n++] = q[0]; out[n++] = q[1]; out[n++] = q[2];
         out[n++] = faces[fc][2]; out[n++] = faces[fc][3]; out[n++] = faces[fc][4]; out[n++] = 1;
      }
   }
}

/* ---- suite: the cube scene drawn several ways ---- */

static GLuint cube_program(GLint *u_mvp)
{
   GLuint prog = glCreateProgram();
   GLint ok;

   glAttachShader(prog, shader(GL_VERTEX_SHADER,
                               "uniform mat4 u_mvp;\n"
                               "attribute vec3 a_pos;\n"
                               "attribute vec4 a_col;\n"
                               "varying vec4 v_col;\n"
                               "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0); v_col = a_col; }\n"));
   glAttachShader(prog, shader(GL_FRAGMENT_SHADER,
                               "precision mediump float;\n"
                               "varying vec4 v_col;\n"
                               "void main() { gl_FragColor = v_col; }\n"));
   glBindAttribLocation(prog, 0, "a_pos");
   glBindAttribLocation(prog, 1, "a_col");
   glLinkProgram(prog);
   glGetProgramiv(prog, GL_LINK_STATUS, &ok);
   if (!ok)
      die("link");
   *u_mvp = glGetUniformLocation(prog, "u_mvp");
   return prog;
}

static void read_rgba(unsigned char *px)
{
   glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
}

static int suite(const char *out)
{
   static float v[36 * 7];
   static unsigned char ref[W * H * 4], got[W * H * 4];
   GLint u_mvp;
   GLuint prog = cube_program(&u_mvp), vbo, ibo;
   float m[16];
   int bad = 0;

   cube_verts(v);
   cube_mvp_f(0.6, W, H, 0, m);   /* the lab's cube at t = 0.6 */
   glUseProgram(prog);
   glUniformMatrix4fv(u_mvp, 1, GL_FALSE, m);
   glEnable(GL_CULL_FACE);
   glCullFace(GL_BACK);
   glFrontFace(GL_CCW);
   glGenBuffers(1, &vbo);
   glGenBuffers(1, &ibo);
   glEnableVertexAttribArray(0);
   glEnableVertexAttribArray(1);
   glClearColor(0, 0, 0, 1);

#define BEGIN() do { glClear(GL_COLOR_BUFFER_BIT); } while (0)
#define CHECK(name) do { \
      read_rgba(got); \
      unsigned d = 0; \
      for (int i = 0; i < W * H; ++i) d += memcmp(got + 4 * i, ref + 4 * i, 4) != 0; \
      printf("suite: %-34s %s (%u pixels differ)\n", name, d ? "DIFFERS" : "identical", d); \
      bad += d != 0; \
   } while (0)

   /* the reference: floats, not indexed */
   glBindBuffer(GL_ARRAY_BUFFER, vbo);
   glBufferData(GL_ARRAY_BUFFER, sizeof(v), v, GL_STATIC_DRAW);
   glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void *)0);
   glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 28, (void *)12);
   BEGIN();
   glDrawArrays(GL_TRIANGLES, 0, 36);
   read_rgba(ref);
   unsigned drawn = 0;
   for (int i = 0; i < W * H; ++i)
      drawn += memcmp(ref + 4 * i, ref, 4) != 0;
   printf("suite: reference (floats, glDrawArrays)      %u pixels drawn\n", drawn);
   if (out) {
      FILE *f = fopen(out, "wb");
      fwrite(ref, 1, sizeof(ref), f);
      fclose(f);
   }

   /* two passes: a readback between the draws ends the first pass, so the
    * second starts without a clear and must load the target's pixels */
   BEGIN();
   glDrawArrays(GL_TRIANGLES, 0, 18);
   {
      unsigned char px1[4];
      glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px1);
   }
   glDrawArrays(GL_TRIANGLES, 18, 18);
   CHECK("two passes (the second loads)");

   /* a vertex buffer rewritten between draws: the first draw keeps the
    * data it was given (moved off screen, the rewritten vertices) */
   {
      static float moved[36 * 7];
      memcpy(moved, v, sizeof(moved));
      for (int i = 0; i < 18; ++i)
         moved[7 * i] += 100.0f;
      BEGIN();
      glDrawArrays(GL_TRIANGLES, 0, 18);
      glBufferSubData(GL_ARRAY_BUFFER, 0, 18 * 28, moved);
      glDrawArrays(GL_TRIANGLES, 18, 18);
      CHECK("buffer rewritten between draws (sub)");
      glBufferData(GL_ARRAY_BUFFER, sizeof(v), v, GL_STATIC_DRAW);
      BEGIN();
      glDrawArrays(GL_TRIANGLES, 0, 18);
      glBufferData(GL_ARRAY_BUFFER, sizeof(moved), moved, GL_STATIC_DRAW);
      glDrawArrays(GL_TRIANGLES, 18, 18);
      CHECK("buffer replaced between draws (data)");
      glBufferData(GL_ARRAY_BUFFER, sizeof(v), v, GL_STATIC_DRAW);
   }

   /* split draws, the second from vertex 6 */
   BEGIN();
   glDrawArrays(GL_TRIANGLES, 6, 30);
   glDrawArrays(GL_TRIANGLES, 0, 6);
   CHECK("glDrawArrays from first vertex 6");

   /* 8-bit indices in a buffer */
   unsigned char i8[36];
   for (int i = 0; i < 36; ++i)
      i8[i] = i;
   glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
   glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(i8), i8, GL_STATIC_DRAW);
   BEGIN();
   glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_BYTE, 0);
   CHECK("glDrawElements, 8-bit indices");

   /* 16-bit client-memory indices into a reversed vertex buffer */
   static float rv[36 * 7];
   unsigned short i16[36];
   for (int i = 0; i < 36; ++i) {
      memcpy(rv + 7 * (35 - i), v + 7 * i, 28);
      i16[i] = 35 - i;
   }
   glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
   glBufferData(GL_ARRAY_BUFFER, sizeof(rv), rv, GL_STATIC_DRAW);
   BEGIN();
   glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, i16);
   CHECK("glDrawElements, 16-bit user indices");

   /* normalized byte colours, normalized short positions */
   struct { short p[3], pad; unsigned char c[4]; } nv[36];
   for (int i = 0; i < 36; ++i) {
      for (int k = 0; k < 3; ++k)
         nv[i].p[k] = v[7 * i + k] > 0 ? 32767 : -32767;
      nv[i].pad = 0;
      for (int k = 0; k < 4; ++k)
         nv[i].c[k] = v[7 * i + 3 + k] > 0.5f ? 255 : 0;
   }
   glBufferData(GL_ARRAY_BUFFER, sizeof(nv), nv, GL_STATIC_DRAW);
   glVertexAttribPointer(0, 3, GL_SHORT, GL_TRUE, sizeof(nv[0]), (void *)0);
   glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(nv[0]), (void *)8);
   BEGIN();
   glDrawArrays(GL_TRIANGLES, 0, 36);
   CHECK("normalized short positions, byte colours");

   /* uniforms past one 128-byte load: the matrix at the end of a 26-vec4
    * array (the vertex push block is 464 bytes: four loads), terms from
    * every load that cancel only when each lands where it belongs; the
    * colour likewise from a 24-vec4 array (384 bytes: three loads). Each
    * stage alone, then both */
   static const char *vs_big =
      "uniform vec4 u[26];\n"
      "attribute vec3 a_pos;\n"
      "attribute vec4 a_col;\n"
      "varying vec4 v_col;\n"
      "void main() {\n"
      "   mat4 m = mat4(u[22], u[23], u[24], u[25]);\n"
      "   gl_Position = m * vec4(a_pos, 1.0) + (u[1] + u[9] + u[16]);\n"
      "   v_col = a_col;\n"
      "}\n";
   static const char *vs_small =
      "uniform mat4 u_mvp;\n"
      "attribute vec3 a_pos;\n"
      "attribute vec4 a_col;\n"
      "varying vec4 v_col;\n"
      "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0); v_col = a_col; }\n";
   static const char *fs_big =
      "precision mediump float;\n"
      "uniform vec4 f[24];\n"
      "varying vec4 v_col;\n"
      "void main() { gl_FragColor = v_col * f[23] + (f[2] + f[12] - f[20]); }\n";
   static const char *fs_big_highp =
      "precision highp float;\n"
      "uniform vec4 f[24];\n"
      "varying vec4 v_col;\n"
      "void main() { gl_FragColor = v_col * f[23] + (f[2] + f[12] - f[20]); }\n";
   static const char *fs_small_mediump =
      "precision mediump float;\n"
      "uniform vec4 g[4];\n"
      "varying vec4 v_col;\n"
      "void main() { gl_FragColor = v_col * g[3] + (g[0] + g[1] - g[2]); }\n";
   static const char *fs_small =
      "precision mediump float;\n"
      "varying vec4 v_col;\n"
      "void main() { gl_FragColor = v_col; }\n";
   float ua[26][4], fa[24][4];
   for (int i = 0; i < 26; ++i)          /* the rest: values that would show */
      for (int k = 0; k < 4; ++k)
         ua[i][k] = 100.0f + i;
   for (int i = 0; i < 24; ++i)
      for (int k = 0; k < 4; ++k)
         fa[i][k] = 0.5f;
   static const float u1[4] = {0.25f, 0.5f, -0.25f, 0}, u9[4] = {-0.25f, 0, 0.25f, 0},
                      u16[4] = {0, -0.5f, 0, 0};
   static const float f2[4] = {0.25f, 0.5f, 0, 0}, f12[4] = {0.5f, 0.25f, 0.75f, 0},
                      f20[4] = {0.75f, 0.75f, 0.75f, 0}, f23[4] = {1, 1, 1, 1};
   memcpy(ua[1], u1, 16);
   memcpy(ua[9], u9, 16);
   memcpy(ua[16], u16, 16);
   memcpy(ua[22], m, 64);
   memcpy(fa[2], f2, 16);
   memcpy(fa[12], f12, 16);
   memcpy(fa[20], f20, 16);
   memcpy(fa[23], f23, 16);
   glBufferData(GL_ARRAY_BUFFER, sizeof(v), v, GL_STATIC_DRAW);
   glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void *)0);
   glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 28, (void *)12);
   float ga[4][4];
   memcpy(ga[0], f2, 16);
   memcpy(ga[1], f12, 16);
   memcpy(ga[2], f20, 16);
   memcpy(ga[3], f23, 16);
   for (int c = 1; c <= 5; ++c) {
      static const char *names[] = { 0, "vertex uniforms past 128 bytes",
                                     "fragment uniforms past 128 bytes",
                                     "both stages past 128 bytes",
                                     "fragment, highp, past 128 bytes",
                                     "fragment, mediump, 64 bytes" };
      const char *fsrc = c == 4 ? fs_big_highp : c == 5 ? fs_small_mediump :
                         c & 2 ? fs_big : fs_small;
      GLuint big = glCreateProgram();
      GLint ok, loc;
      glAttachShader(big, shader(GL_VERTEX_SHADER, c & 1 ? vs_big : vs_small));
      glAttachShader(big, shader(GL_FRAGMENT_SHADER, fsrc));
      glBindAttribLocation(big, 0, "a_pos");
      glBindAttribLocation(big, 1, "a_col");
      glLinkProgram(big);
      glGetProgramiv(big, GL_LINK_STATUS, &ok);
      if (!ok)
         die("link (uniform arrays)");
      glUseProgram(big);
      if ((loc = glGetUniformLocation(big, "u")) >= 0)
         glUniform4fv(loc, 26, &ua[0][0]);
      if ((loc = glGetUniformLocation(big, "u_mvp")) >= 0)
         glUniformMatrix4fv(loc, 1, GL_FALSE, m);
      if ((loc = glGetUniformLocation(big, "f")) >= 0)
         glUniform4fv(loc, 24, &fa[0][0]);
      if ((loc = glGetUniformLocation(big, "g")) >= 0)
         glUniform4fv(loc, 4, &ga[0][0]);
      BEGIN();
      glDrawArrays(GL_TRIANGLES, 0, 36);
      CHECK(names[c]);
      if (getenv("GLES_TEST_DIFF")) {    /* the first pixels that differ */
         for (int i = 0, n = 0; i < W * H && n < 4; ++i)
            if (memcmp(got + 4 * i, ref + 4 * i, 4)) {
               printf("   (%d,%d) got %02x%02x%02x%02x want %02x%02x%02x%02x\n", i % W, i / W,
                      got[4 * i], got[4 * i + 1], got[4 * i + 2], got[4 * i + 3],
                      ref[4 * i], ref[4 * i + 1], ref[4 * i + 2], ref[4 * i + 3]);
               ++n;
            }
      }
      glDeleteProgram(big);
   }
   glUseProgram(prog);

   /* several varyings: the colour split across them, put together again */
   static const char *vary_vs[] = {
      "uniform mat4 u_mvp;\nattribute vec3 a_pos;\nattribute vec4 a_col;\n"
      "varying vec2 v_a;\nvarying vec2 v_b;\n"
      "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0); v_a = a_col.xy; v_b = a_col.zw; }\n",
      "uniform mat4 u_mvp;\nattribute vec3 a_pos;\nattribute vec4 a_col;\n"
      "varying float v_a;\nvarying vec2 v_b;\nvarying float v_c;\n"
      "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0);\n"
      "   v_a = a_col.x; v_b = a_col.yz; v_c = a_col.w; }\n",
      "uniform mat4 u_mvp;\nattribute vec3 a_pos;\nattribute vec4 a_col;\n"
      "varying float v_w;\nvarying vec3 v_xyz;\n"
      "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0); v_w = a_col.w; v_xyz = a_col.xyz; }\n",
      /* eight: each channel once and doubled (exact: halves and quarters) */
      "uniform mat4 u_mvp;\nattribute vec3 a_pos;\nattribute vec4 a_col;\n"
      "varying float v0, v1, v2, v3, v4, v5, v6, v7;\n"
      "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0);\n"
      "   v0 = a_col.x; v1 = a_col.y; v2 = a_col.z; v3 = a_col.w;\n"
      "   v4 = a_col.x * 2.0; v5 = a_col.y * 2.0; v6 = a_col.z * 2.0; v7 = a_col.w * 2.0; }\n",
   };
   static const char *vary_fs[] = {
      "precision mediump float;\nvarying vec2 v_a;\nvarying vec2 v_b;\n"
      "void main() { gl_FragColor = vec4(v_a, v_b); }\n",
      "precision mediump float;\nvarying float v_a;\nvarying vec2 v_b;\nvarying float v_c;\n"
      "void main() { gl_FragColor = vec4(v_a, v_b, v_c); }\n",
      "precision mediump float;\nvarying float v_w;\nvarying vec3 v_xyz;\n"
      "void main() { gl_FragColor = vec4(v_xyz, v_w); }\n",
      "precision mediump float;\nvarying float v0, v1, v2, v3, v4, v5, v6, v7;\n"
      "void main() { gl_FragColor = vec4(v0, v1, v2, v3) * 0.5 + vec4(v4, v5, v6, v7) * 0.25; }\n",
   };
   static const char *vary_names[] = { "varyings: two vec2",
                                       "varyings: float, vec2, float",
                                       "varyings: float, vec3",
                                       "varyings: eight floats" };
   for (int c = 0; c < 4; ++c) {
      GLuint vp = glCreateProgram();
      GLint ok;
      glAttachShader(vp, shader(GL_VERTEX_SHADER, vary_vs[c]));
      glAttachShader(vp, shader(GL_FRAGMENT_SHADER, vary_fs[c]));
      glBindAttribLocation(vp, 0, "a_pos");
      glBindAttribLocation(vp, 1, "a_col");
      glLinkProgram(vp);
      glGetProgramiv(vp, GL_LINK_STATUS, &ok);
      if (!ok)
         die("link (varyings)");
      glUseProgram(vp);
      glUniformMatrix4fv(glGetUniformLocation(vp, "u_mvp"), 1, GL_FALSE, m);
      BEGIN();
      glDrawArrays(GL_TRIANGLES, 0, 36);
      CHECK(vary_names[c]);
      glDeleteProgram(vp);
   }
   glUseProgram(prog);

   /* depth: the cube without culling, its back faces hidden by the test */
   glDisable(GL_CULL_FACE);
   glEnable(GL_DEPTH_TEST);
   glDepthFunc(GL_LESS);
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   glDrawArrays(GL_TRIANGLES, 0, 36);
   CHECK("depth: unculled cube, GL_LESS");
   /* a texture upload between the draws must not end the pass (the depth
    * lives in the tile) */
   {
      GLuint tex;
      static unsigned char texels[4 * 4 * 4];
      glGenTextures(1, &tex);
      glBindTexture(GL_TEXTURE_2D, tex);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLES, 0, 18);
      memset(texels, 0x80, sizeof(texels));
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, texels);
      glDrawArrays(GL_TRIANGLES, 18, 18);
      CHECK("depth: texture upload between draws");
      glDeleteTextures(1, &tex);
   }
   /* depth across passes: a readback ends the first pass, the second
    * loads the first's depth (x-droid kernel patch 0036) */
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   glDrawArrays(GL_TRIANGLES, 0, 18);
   {
      unsigned char px1[4];
      glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px1);
   }
   glDrawArrays(GL_TRIANGLES, 18, 18);
   CHECK("depth: kept across two passes");
   /* the clear depth: 0.0, and nothing passes GL_LESS */
   glClearDepthf(0.0f);
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   glDrawArrays(GL_TRIANGLES, 0, 36);
   glClearDepthf(1.0f);
   read_rgba(got);
   {
      unsigned d = 0;
      for (int i = 0; i < W * H; ++i)
         d += got[4 * i] || got[4 * i + 1] || got[4 * i + 2];
      printf("suite: %-34s %s (%u pixels drawn)\n", "depth: cleared to 0.0, nothing drawn",
             d ? "DIFFERS" : "identical", d);
      bad += d != 0;
   }
   /* 16-bit depth (a GL_DEPTH_COMPONENT16 renderbuffer: stored as 16-bit
    * unorm, x-droid kernel patch 0038): the same cases in a framebuffer
    * object, and a clear depth that hides about half the cube against the
    * default framebuffer's */
   {
      static unsigned char half_ref[W * H * 4];
      GLuint zfbo, zrb[2];
      float half_z = 1.0f;
      unsigned best = ~0u;
      for (float z = 0.5f; z < 1.0f; z += 0.005f) {   /* the clear depth for half */
         unsigned c = 0;
         glClearDepthf(z);
         glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
         glDrawArrays(GL_TRIANGLES, 0, 36);
         read_rgba(got);
         for (int i = 0; i < W * H; ++i)
            c += memcmp(got + 4 * i, got, 4) != 0;
         if ((unsigned)abs((int)c - (int)drawn / 2) < best) {
            best = abs((int)c - (int)drawn / 2);
            half_z = z;
            memcpy(half_ref, got, sizeof(half_ref));
         }
      }
      glClearDepthf(1.0f);
      glGenFramebuffers(1, &zfbo);
      glGenRenderbuffers(2, zrb);
      glBindRenderbuffer(GL_RENDERBUFFER, zrb[0]);
      glRenderbufferStorage(GL_RENDERBUFFER, 0x8058 /* GL_RGBA8_OES */, W, H);
      glBindRenderbuffer(GL_RENDERBUFFER, zrb[1]);
      glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, W, H);
      glBindFramebuffer(GL_FRAMEBUFFER, zfbo);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, zrb[0]);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, zrb[1]);
      if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
         die("16-bit depth framebuffer incomplete");
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLES, 0, 36);
      CHECK("depth16: unculled cube, GL_LESS");
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLES, 0, 18);
      {
         unsigned char px1[4];
         glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px1);
      }
      glDrawArrays(GL_TRIANGLES, 18, 18);
      CHECK("depth16: kept across two passes");
      glClearDepthf(half_z);
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLES, 0, 36);
      glClearDepthf(1.0f);
      read_rgba(got);
      unsigned d = 0, n = 0;
      for (int i = 0; i < W * H; ++i) {
         d += memcmp(got + 4 * i, half_ref + 4 * i, 4) != 0;
         n += memcmp(half_ref + 4 * i, half_ref, 4) != 0;
      }
      /* 16-bit rounding may move a pixel or two right at the clear depth */
      char name[40];
      snprintf(name, sizeof(name), "depth16: cleared to %.3f", half_z);
      printf("suite: %-34s %s (%u pixels differ, %u of %u drawn)\n", name,
             d > 8 || !n || n >= drawn ? "DIFFERS" : d ? "within rounding" : "identical", d, n,
             drawn);
      bad += d > 8 || !n || n >= drawn;
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      glDeleteFramebuffers(1, &zfbo);
      glDeleteRenderbuffers(2, zrb);
   }
   /* stencil: a quad over the left half writes 1 (no colour), the cube is
    * then drawn where the stencil equals 1; once in one pass, once with a
    * readback between (the stencil plane stored and loaded, patch 0037) */
   {
      GLuint sp = glCreateProgram(), sbuf;
      GLint sok;
      static const float half[12] = { -1, -1, 0, -1, 0, 1, -1, -1, 0, 1, -1, 1 };
      glAttachShader(sp, shader(GL_VERTEX_SHADER, "attribute vec2 a_pos;\n"
                                "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n"));
      glAttachShader(sp, shader(GL_FRAGMENT_SHADER, "precision mediump float;\n"
                                "void main() { gl_FragColor = vec4(1.0); }\n"));
      glBindAttribLocation(sp, 0, "a_pos");
      glLinkProgram(sp);
      glGetProgramiv(sp, GL_LINK_STATUS, &sok);
      if (!sok)
         die("link (stencil quad)");
      glGenBuffers(1, &sbuf);
      glBindBuffer(GL_ARRAY_BUFFER, sbuf);
      glBufferData(GL_ARRAY_BUFFER, sizeof(half), half, GL_STATIC_DRAW);
      glDisable(GL_DEPTH_TEST);
      glEnable(GL_CULL_FACE);          /* the depth section turned it off */
      for (int c = 0; c < 2; ++c) {
         glClearStencil(0);
         glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
         glEnable(GL_STENCIL_TEST);
         glStencilFunc(GL_ALWAYS, 1, 0xff);
         glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
         glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
         glUseProgram(sp);
         glBindBuffer(GL_ARRAY_BUFFER, sbuf);
         glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (void *)0);
         glDisableVertexAttribArray(1);
         glDrawArrays(GL_TRIANGLES, 0, 6);
         glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
         if (c == 1) {
            unsigned char px1[4];
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px1);
         }
         glStencilFunc(GL_EQUAL, 1, 0xff);
         glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
         glUseProgram(prog);
         glBindBuffer(GL_ARRAY_BUFFER, vbo);
         glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void *)0);
         glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 28, (void *)12);
         glEnableVertexAttribArray(1);
         glDrawArrays(GL_TRIANGLES, 0, 36);
         glDisable(GL_STENCIL_TEST);
         read_rgba(got);
         unsigned d = 0;
         for (int i = 0; i < W * H; ++i) {
            static const unsigned char clr[4] = { 0, 0, 0, 255 };
            const unsigned char *want = i % W < W / 2 ? ref + 4 * i : clr;
            d += memcmp(got + 4 * i, want, 4) != 0;
         }
         unsigned dl = 0, drawn_r = 0;
         for (int i = 0; i < W * H; ++i) {
            if (i % W < W / 2)
               dl += memcmp(got + 4 * i, ref + 4 * i, 4) != 0;
            else
               drawn_r += got[4 * i] || got[4 * i + 1] || got[4 * i + 2];
         }
         for (int i = 0; i < W * H && getenv("STENCIL_PROBE"); ++i)
            if (i % W < W / 2 && memcmp(got + 4 * i, ref + 4 * i, 4)) {
               printf("   first left difference at %d,%d: got %02x%02x%02x%02x, reference %02x%02x%02x%02x\n",
                      i % W, i / W, got[4 * i], got[4 * i + 1], got[4 * i + 2], got[4 * i + 3],
                      ref[4 * i], ref[4 * i + 1], ref[4 * i + 2], ref[4 * i + 3]);
               break;
            }
         printf("suite: %-34s %s (%u pixels differ: left %u, right drawn %u)\n",
                c ? "stencil: mask across two passes" : "stencil: mask from a quad",
                d ? "DIFFERS" : "identical", d, dl, drawn_r);
         bad += d != 0;
      }
      /* STENCIL_PROBE: the cube under each compare function against a
       * stencil of 1 on the left, 0 on the right (which halves draw) */
      if (getenv("STENCIL_PROBE")) {
         static const struct { GLenum f; GLint ref; const char *n; } pr[] = {
            { GL_ALWAYS, 1, "always" }, { GL_NEVER, 1, "never" }, { GL_EQUAL, 0, "equal 0" },
            { GL_EQUAL, 1, "equal 1" }, { GL_NOTEQUAL, 1, "notequal 1" },
            { GL_LESS, 0, "0 < s" }, { GL_GREATER, 0, "0 > s" }, { GL_EQUAL, 2, "equal 2" },
            { GL_EQUAL, 255, "equal 255" }, { GL_LEQUAL, 1, "1 <= s" },
         };
         for (unsigned k = 0; k < sizeof(pr) / sizeof(pr[0]); ++k) {
            glClearStencil(0);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
            glEnable(GL_STENCIL_TEST);
            glStencilFunc(GL_ALWAYS, 1, 0xff);
            glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
            glUseProgram(sp);
            glBindBuffer(GL_ARRAY_BUFFER, sbuf);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (void *)0);
            glDisableVertexAttribArray(1);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glStencilFunc(pr[k].f, pr[k].ref, 0xff);
            glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
            glUseProgram(prog);
            glBindBuffer(GL_ARRAY_BUFFER, vbo);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void *)0);
            glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 28, (void *)12);
            glEnableVertexAttribArray(1);
            glDrawArrays(GL_TRIANGLES, 0, 36);
            glDisable(GL_STENCIL_TEST);
            read_rgba(got);
            unsigned l = 0, r = 0;
            for (int i = 0; i < W * H; ++i)
               if (got[4 * i] || got[4 * i + 1] || got[4 * i + 2]) {
                  if (i % W < W / 2)
                     l++;
                  else
                     r++;
               }
            printf("stencil-probe: %-11s left drawn %4u, right drawn %4u\n", pr[k].n, l, r);
         }
      }
      glDeleteProgram(sp);
      glDisable(GL_CULL_FACE);
      glEnable(GL_DEPTH_TEST);
   }
   glDepthFunc(GL_GREATER);           /* nothing passes against the 1.0 clear */
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   glDrawArrays(GL_TRIANGLES, 0, 36);
   read_rgba(got);
   {
      unsigned d = 0;
      for (int i = 0; i < W * H; ++i)
         d += got[4 * i] || got[4 * i + 1] || got[4 * i + 2];
      printf("suite: %-34s %s (%u pixels drawn)\n", "depth: GL_GREATER draws nothing",
             d ? "DIFFERS" : "identical", d);
      bad += d != 0;
   }
   glDisable(GL_DEPTH_TEST);          /* and without the test the back faces show */
   glClear(GL_COLOR_BUFFER_BIT);
   glDrawArrays(GL_TRIANGLES, 0, 36);
   read_rgba(got);
   {
      unsigned d = 0;
      for (int i = 0; i < W * H; ++i)
         d += memcmp(got + 4 * i, ref + 4 * i, 4) != 0;
      printf("suite: %-34s %s (%u pixels differ)\n", "depth: off, unculled cube differs",
             d ? "as expected" : "UNEXPECTED", d);
      bad += d == 0;
   }
   glEnable(GL_CULL_FACE);

   /* blending: a quad over the reference cube, against the blend worked
    * out here from the reference pixels (red, green, blue within 1/255) */
   GLuint qp = glCreateProgram(), qbuf;
   GLint qok;
   glAttachShader(qp, shader(GL_VERTEX_SHADER,
                             "attribute vec2 a_pos;\n"
                             "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n"));
   glAttachShader(qp, shader(GL_FRAGMENT_SHADER,
                             "precision mediump float;\nuniform vec4 u_col;\n"
                             "void main() { gl_FragColor = u_col; }\n"));
   glBindAttribLocation(qp, 0, "a_pos");
   glLinkProgram(qp);
   glGetProgramiv(qp, GL_LINK_STATUS, &qok);
   if (!qok)
      die("link (quad)");
   static const float quad[12] = { -1, -1, 1, -1, 1, 1, -1, -1, 1, 1, -1, 1 };
   static const float qcol[4] = { 0.25f, 0.5f, 0.75f, 0.5f }, bcol[4] = { 0.5f, 0.25f, 1, 1 };
   glGenBuffers(1, &qbuf);
   for (int mode = 0; mode < 4; ++mode) {
      static const char *names[] = { "blend: src alpha, 1 - src alpha", "blend: one, one",
                                     "blend: colour mask red only", "blend: constant colour" };
      glUseProgram(prog);
      glBindBuffer(GL_ARRAY_BUFFER, vbo);
      glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void *)0);
      glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 28, (void *)12);
      glEnableVertexAttribArray(1);
      BEGIN();
      glDrawArrays(GL_TRIANGLES, 0, 36);
      glUseProgram(qp);
      glUniform4fv(glGetUniformLocation(qp, "u_col"), 1, qcol);
      glBindBuffer(GL_ARRAY_BUFFER, qbuf);
      glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
      glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (void *)0);
      glDisableVertexAttribArray(1);
      if (mode == 0) {
         glEnable(GL_BLEND);
         glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
      } else if (mode == 1) {
         glEnable(GL_BLEND);
         glBlendFunc(GL_ONE, GL_ONE);
      } else if (mode == 2) {
         glColorMask(GL_TRUE, GL_FALSE, GL_FALSE, GL_FALSE);
      } else {
         glEnable(GL_BLEND);
         glBlendColor(bcol[0], bcol[1], bcol[2], bcol[3]);
         glBlendFunc(GL_CONSTANT_COLOR, GL_ZERO);
      }
      glDrawArrays(GL_TRIANGLES, 0, 6);
      read_rgba(got);
      glDisable(GL_BLEND);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
      unsigned d = 0, worst = 0, first = ~0u;
      for (int i = 0; i < W * H; ++i) {
         for (int k = 0; k < 3; ++k) {
            float dst = ref[4 * i + k] / 255.0f, sc = qcol[k], r;
            r = mode == 0 ? sc * qcol[3] + dst * (1 - qcol[3])
                : mode == 1 ? sc + dst
                : mode == 2 ? (k == 0 ? sc : dst)
                : sc * bcol[k];
            int want = (int)((r > 1 ? 1 : r) * 255 + 0.5f), e = abs(got[4 * i + k] - want);
            worst = e > (int)worst ? (unsigned)e : worst;
            if (e > 1) {
               d++;
               if (first == ~0u)
                  first = i;
            }
         }
      }
      printf("suite: %-34s %s (worst %u/255", names[mode], d ? "DIFFERS" : "identical", worst);
      if (d)
         printf(", %u channels off, first at %u,%u: %02x%02x%02x", d, first % W, first / W,
                got[4 * first], got[4 * first + 1], got[4 * first + 2]);
      printf(")\n");
      bad += d != 0;
   }
   glDeleteProgram(qp);
   glUseProgram(prog);
   glBindBuffer(GL_ARRAY_BUFFER, vbo);
   glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void *)0);
   glEnableVertexAttribArray(1);

   printf("suite: %s\n", bad ? "FAILED" : "all identical to the reference");
   return bad != 0;
}

/* ---- demo: the features of the latest slices in one scene ---- */

/* proj * view * translate(tx, ty, tz) * rotation(t) * scale(sc), as cube_mvp_f */
static void scene_mvp(double t, unsigned w, unsigned h, float tx, float ty, float tz, float sc,
                      float m[16])
{
   const float n = 1, f = 10, sx = 0.8f * sqrtf(4.5f * 4.5f - 3) / sqrtf(3);
   const float cy = cosf(t), sy = sinf(t), cx = cosf(0.7f * t), sxr = sinf(0.7f * t);
   const float proj[16] = { sx, 0, 0, 0, 0, -sx * w / h, 0, 0, 0, 0, f / (n - f), -1,
                            0, 0, n * f / (n - f), 0 };
   const float view[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, -4.5f, 1 };
   const float tr[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, tx, ty, tz, 1 };
   const float scl[16] = { sc, 0, 0, 0, 0, sc, 0, 0, 0, 0, sc, 0, 0, 0, 0, 1 };
   const float ry[16] = { cy, 0, -sy, 0, 0, 1, 0, 0, sy, 0, cy, 0, 0, 0, 0, 1 };
   const float rx[16] = { 1, 0, 0, 0, 0, cx, sxr, 0, 0, -sxr, cx, 0, 0, 0, 0, 1 };

   mat_mul(m, ry, rx);
   mat_mul(m, m, scl);
   mat_mul(m, tr, m);
   mat_mul(m, view, m);
   mat_mul(m, proj, m);
}

struct demo {
   GLuint cube, band, vbo, qbuf;
   GLint u_mvp, u_x;
};

static void demo_setup(struct demo *d)
{
   GLint ok;

   /* the cubes: the colour split across two varyings */
   d->cube = glCreateProgram();
   glAttachShader(d->cube, shader(GL_VERTEX_SHADER,
                                  "uniform mat4 u_mvp;\n"
                                  "attribute vec3 a_pos;\nattribute vec4 a_col;\n"
                                  "varying vec2 v_rg;\nvarying vec2 v_ba;\n"
                                  "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0);\n"
                                  "   v_rg = a_col.xy; v_ba = a_col.zw; }\n"));
   glAttachShader(d->cube, shader(GL_FRAGMENT_SHADER,
                                  "precision mediump float;\n"
                                  "varying vec2 v_rg;\nvarying vec2 v_ba;\n"
                                  "void main() { gl_FragColor = vec4(v_rg, v_ba); }\n"));
   glBindAttribLocation(d->cube, 0, "a_pos");
   glBindAttribLocation(d->cube, 1, "a_col");
   glLinkProgram(d->cube);
   glGetProgramiv(d->cube, GL_LINK_STATUS, &ok);
   if (!ok)
      die("link (demo cube)");
   d->u_mvp = glGetUniformLocation(d->cube, "u_mvp");

   /* the band: a translucent vertical stripe, blended over the cubes */
   d->band = glCreateProgram();
   glAttachShader(d->band, shader(GL_VERTEX_SHADER,
                                  "uniform float u_x;\nattribute vec2 a_pos;\n"
                                  "void main() { gl_Position = vec4(a_pos.x * 0.3 + u_x, a_pos.y, 0.0, 1.0); }\n"));
   glAttachShader(d->band, shader(GL_FRAGMENT_SHADER,
                                  "precision mediump float;\n"
                                  "void main() { gl_FragColor = vec4(0.95, 0.95, 0.6, 0.45); }\n"));
   glBindAttribLocation(d->band, 0, "a_pos");
   glLinkProgram(d->band);
   glGetProgramiv(d->band, GL_LINK_STATUS, &ok);
   if (!ok)
      die("link (demo band)");
   d->u_x = glGetUniformLocation(d->band, "u_x");

   static float verts[36 * 7];
   static const float quad[12] = { -1, -1, 1, -1, 1, 1, -1, -1, 1, 1, -1, 1 };
   cube_verts(verts);
   glGenBuffers(1, &d->vbo);
   glBindBuffer(GL_ARRAY_BUFFER, d->vbo);
   glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
   glGenBuffers(1, &d->qbuf);
   glBindBuffer(GL_ARRAY_BUFFER, d->qbuf);
   glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
}

/*
 * One frame: two interpenetrating cubes without culling, sorted by the
 * depth test alone; glFlush ends that render pass; the band is then
 * blended over the image, in a pass that starts by loading it
 */
static void demo_draw(struct demo *d, double t, unsigned w, unsigned h)
{
   float m[16];

   glViewport(0, 0, w, h);
   glClearColor(0.45f, 0.1f, 0.35f, 1.0f);
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   glDisable(GL_CULL_FACE);
   if (getenv("DEMO_NODEPTH"))        /* switches for finding faults */
      glEnable(GL_CULL_FACE);
   else
      glEnable(GL_DEPTH_TEST);
   glDepthFunc(GL_LESS);
   glUseProgram(d->cube);
   glBindBuffer(GL_ARRAY_BUFFER, d->vbo);
   glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void *)0);
   glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 28, (void *)12);
   glEnableVertexAttribArray(0);
   glEnableVertexAttribArray(1);
   scene_mvp(t, w, h, -0.35f, 0.25f, 0, 1.0f, m);
   glUniformMatrix4fv(d->u_mvp, 1, GL_FALSE, m);
   glDrawArrays(GL_TRIANGLES, 0, 36);
   if (getenv("DEMO_SPLIT"))          /* the second cube tested against loaded depth */
      glFlush();
   scene_mvp(-1.3 * t + 0.5, w, h, 0.55f, -0.35f, 0.3f, 0.75f, m);
   glUniformMatrix4fv(d->u_mvp, 1, GL_FALSE, m);
   glDrawArrays(GL_TRIANGLES, 0, 36);
   if (!getenv("DEMO_NOFLUSH"))
      glFlush();                       /* the end of the first pass */
   if (getenv("DEMO_NOBAND"))
      return;

   glDisable(GL_DEPTH_TEST);
   glEnable(GL_BLEND);
   glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
   glUseProgram(d->band);
   glUniform1f(d->u_x, 0.9f * sinf(0.8f * t));
   glBindBuffer(GL_ARRAY_BUFFER, d->qbuf);
   glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (void *)0);
   glDisableVertexAttribArray(1);
   glDrawArrays(GL_TRIANGLES, 0, 6);
   glDisable(GL_BLEND);
}

/*
 * Passes that load, frame after frame, alternating two framebuffers as
 * the display path does: each frame clears to its own colour, ends the
 * pass, then draws a quad over the left half in a pass that loads; the
 * right half must be that frame's colour
 */
static int load_check(int frames, unsigned w, unsigned h)
{
   GLuint fbo[2], rb[2], qp, qbuf;
   GLint ok;
   int bad = 0;
   static const float quad[12] = { -1, -1, 0, -1, 0, 1, -1, -1, 0, 1, -1, 1 };

   glGenFramebuffers(2, fbo);
   glGenRenderbuffers(2, rb);
   for (int i = 0; i < 2; ++i) {
      glBindRenderbuffer(GL_RENDERBUFFER, rb[i]);
      glRenderbufferStorage(GL_RENDERBUFFER, 0x8058 /* GL_RGBA8_OES */, w, h);
      glBindFramebuffer(GL_FRAMEBUFFER, fbo[i]);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[i]);
   }
   qp = glCreateProgram();
   glAttachShader(qp, shader(GL_VERTEX_SHADER, "attribute vec2 a_pos;\n"
                             "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n"));
   glAttachShader(qp, shader(GL_FRAGMENT_SHADER, "precision mediump float;\n"
                             "void main() { gl_FragColor = vec4(1.0, 1.0, 1.0, 1.0); }\n"));
   glBindAttribLocation(qp, 0, "a_pos");
   glLinkProgram(qp);
   glGetProgramiv(qp, GL_LINK_STATUS, &ok);
   if (!ok)
      die("link (load check)");
   glUseProgram(qp);
   glGenBuffers(1, &qbuf);
   glBindBuffer(GL_ARRAY_BUFFER, qbuf);
   glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
   glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (void *)0);
   glEnableVertexAttribArray(0);
   glViewport(0, 0, w, h);
   unsigned char *px = malloc((size_t)w * h * 4);
   for (int i = 0; i < frames; ++i) {
      int r = 40 + (20 * i) % 200;
      glBindFramebuffer(GL_FRAMEBUFFER, fbo[i & 1]);
      glClearColor(r / 255.0f, 0, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      glFlush();
      glDrawArrays(GL_TRIANGLES, 0, 6);
      glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
      unsigned wrong = 0, got = 0;
      for (unsigned y = 0; y < h; ++y)
         for (unsigned x = w * 5 / 8; x < w; ++x)
            if (abs(px[4 * (w * y + x)] - r) > 1) {
               if (!wrong)
                  got = px[4 * (w * y + x)];
               wrong++;
            }
      printf("load-check: frame %d (buffer %d): clear red %d, right half %s", i, i & 1, r,
             wrong ? "WRONG" : "right");
      if (wrong)
         printf(" (%u pixels, first red %u)", wrong, got);
      printf("\n");
      fflush(stdout);
      bad += wrong != 0;
   }
   free(px);
   printf("load-check: %ux%u: %s\n", w, h, bad ? "FAILED" : "all frames right");
   return bad != 0;
}

/* one demo frame into a framebuffer object, read back (OUT: RGBA rows) */
static int demo_shot(const char *out, double t, unsigned w, unsigned h)
{
   GLuint fbo, rb[2];
   struct demo d;

   glGenFramebuffers(1, &fbo);
   glGenRenderbuffers(2, rb);
   glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
   glRenderbufferStorage(GL_RENDERBUFFER, 0x8058 /* GL_RGBA8_OES */, w, h);
   glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
   /* DEMO_STENCIL: a packed depth-stencil buffer (GL_OES_packed_depth_stencil) */
   glRenderbufferStorage(GL_RENDERBUFFER, getenv("DEMO_STENCIL") ? 0x88F0 : GL_DEPTH_COMPONENT16,
                         w, h);
   glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
   if (getenv("DEMO_STENCIL"))
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
   if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
      die("demo-shot: framebuffer incomplete");
   demo_setup(&d);
   demo_draw(&d, t, w, h);
   unsigned char *px = malloc((size_t)w * h * 4);
   glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
   FILE *f = fopen(out, "wb");
   if (!f)
      die("demo-shot: output");
   fwrite(px, 1, (size_t)w * h * 4, f);
   free(px);
   fclose(f);
   printf("gles-test demo-shot: %ux%u at t = %.2f, GL error %#x\n", w, h, t, glGetError());
   return 0;
}

/* ---- limits: GLES 2.0's queryable limits against the spec's minimums ---- */

/* ---- cube: dEQP's cube-map quad, against Apple's renders (iOS capture
 * tools/ios-capture/capture.m --cube): face +Z drawn at SIZE x SIZE from a
 * 64x64 RGBA8 cube with every level, face f level l solid (40 f + 20, 36 l,
 * 0x80 + 16 l); MODE nearest (mip nearest), linear (linear, mip nearest) or
 * trilinear; magnification nearest. Prints how many pixels show each face
 * and level (a blend shows as fractions), with "map" the level per pixel,
 * with "highp" the direction at high precision (dEQP's is mediump), with
 * "computed" the direction made in the fragment shader (dEQP's
 * specification cases). OPTS is one word: e.g. highp,computed. ---- */

static int cube_check(int size, const char *mode, int highp, int computed, int map)
{
   static const float pos[4][2] = { { -1, -1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
   static const float dir[4][3] = { { -1, 1, 1 }, { -1, -1, 1 }, { 1, 1, 1 }, { 1, -1, 1 } };
   static const int idx[6] = { 0, 1, 2, 2, 1, 3 };
   float v[6 * 5];
   for (int k = 0; k < 6; ++k) {
      memcpy(v + 5 * k, pos[idx[k]], 8);
      memcpy(v + 5 * k + 2, dir[idx[k]], 12);
   }
   char fs[320];
   if (computed) /* dEQP's specification cases: the direction made in the fragment shader */
      snprintf(fs, sizeof(fs), "precision mediump float;\nvarying %s vec3 v_dir;\n"
               "uniform samplerCube u_s;\nvoid main() { float x = v_dir.x * 0.5 + 0.5;\n"
               " float y = v_dir.y * 0.5 + 0.5;\n"
               " gl_FragColor = textureCube(u_s, vec3(x * 2.0 - 1.0, y * 2.0 - 1.0, 1.0)); }\n",
               highp ? "highp" : "mediump");
   else
      snprintf(fs, sizeof(fs), "precision mediump float;\nvarying %s vec3 v_dir;\n"
               "uniform samplerCube u_s;\nvoid main() { gl_FragColor = textureCube(u_s, v_dir); }\n",
               highp ? "highp" : "mediump");
   char vs[256];
   snprintf(vs, sizeof(vs), "attribute vec2 a_pos;\nattribute vec3 a_dir;\nvarying %s vec3 v_dir;\n"
            "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); v_dir = a_dir; }\n",
            highp ? "highp" : "mediump");
   GLuint p = glCreateProgram();
   glAttachShader(p, shader(GL_VERTEX_SHADER, vs));
   glAttachShader(p, shader(GL_FRAGMENT_SHADER, fs));
   glBindAttribLocation(p, 0, "a_pos");
   glBindAttribLocation(p, 1, "a_dir");
   glLinkProgram(p);
   glUseProgram(p);

   GLuint t;
   glGenTextures(1, &t);
   glBindTexture(GL_TEXTURE_CUBE_MAP, t);
   static unsigned char texels[64 * 64 * 4];
   for (int l = 0; (64 >> l) >= 1; ++l)
      for (int f = 0; f < 6; ++f) {
         const int sz = 64 >> l;
         for (int k = 0; k < sz * sz; ++k) {
            texels[4 * k] = (unsigned char)(40 * f + 20);
            texels[4 * k + 1] = (unsigned char)(36 * l);
            texels[4 * k + 2] = (unsigned char)(0x80 + 16 * l);
            texels[4 * k + 3] = 0xff;
         }
         glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, l, GL_RGBA, sz, sz, 0, GL_RGBA,
                      GL_UNSIGNED_BYTE, texels);
      }
   const int m = !strcmp(mode, "trilinear") ? 2 : !strcmp(mode, "linear") ? 1 : 0;
   glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER,
                   m == 2 ? GL_LINEAR_MIPMAP_LINEAR : m ? GL_LINEAR_MIPMAP_NEAREST
                          : GL_NEAREST_MIPMAP_NEAREST);
   glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
   glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
   glUniform1i(glGetUniformLocation(p, "u_s"), 0);

   GLuint b;
   glGenBuffers(1, &b);
   glBindBuffer(GL_ARRAY_BUFFER, b);
   glBufferData(GL_ARRAY_BUFFER, sizeof(v), v, GL_STATIC_DRAW);
   glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 20, (void *)0);
   glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 20, (void *)8);
   glEnableVertexAttribArray(0);
   glEnableVertexAttribArray(1);
   glViewport(0, 0, size, size);
   glClearColor(0, 0, 0, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   glDrawArrays(GL_TRIANGLES, 0, 6);
   static unsigned char px[W * H * 4];
   glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, px);

   /* census: (face, level) as R = 40 f + 20, G = 36 l */
   struct { int r, g, n; } c[64];
   int nc = 0;
   for (int i = 0; i < size * size; ++i) {
      int k;
      for (k = 0; k < nc && (c[k].r != px[4 * i] || c[k].g != px[4 * i + 1]); ++k)
         ;
      if (k == nc && nc < 64)
         c[nc++] = (typeof(c[0])){ px[4 * i], px[4 * i + 1], 0 };
      if (k < 64)
         c[k].n++;
   }
   /* nearest at 64 >> k: every pixel face 4 (+Z), level k */
   int want = -1, bad = 0;
   for (int k = 0; k < 7; ++k)
      if (size == 64 >> k)
         want = k;
   if (!m && want >= 0)
      bad = nc != 1 || c[0].r != 180 || c[0].g != 36 * want;
   printf("cube %d %s %s%s:", size, mode, highp ? "highp" : "mediump", computed ? " computed" : "");
   for (int k = 0; k < nc && k < 8; ++k)
      printf(" (face %.2f, level %.2f) x%d", (c[k].r - 20) / 40.0, c[k].g / 36.0, c[k].n);
   printf("\n");
   if (map)
      for (int y = size - 1; y >= 0; --y) {   /* top row first, as Apple's dump */
         for (int x = 0; x < size; ++x) {
            const unsigned char *q = px + 4 * (y * size + x);
            printf("%c", q[1] % 36 || (q[0] - 20) % 40 ? '*' : '0' + q[1] / 36);
         }
         printf("\n");
      }
   glDeleteTextures(1, &t);
   glDeleteBuffers(1, &b);
   glDeleteProgram(p);
   glDisableVertexAttribArray(1);
   return bad;
}

static int limits_check(EGLDisplay dpy)
{
   static const struct { GLenum e; const char *name; int min; } lim[] = {
      { GL_MAX_VERTEX_ATTRIBS, "GL_MAX_VERTEX_ATTRIBS", 8 },
      { GL_MAX_VERTEX_UNIFORM_VECTORS, "GL_MAX_VERTEX_UNIFORM_VECTORS", 128 },
      { GL_MAX_VARYING_VECTORS, "GL_MAX_VARYING_VECTORS", 8 },
      { GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, "GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS", 8 },
      { GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS, "GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS", 0 },
      { GL_MAX_TEXTURE_IMAGE_UNITS, "GL_MAX_TEXTURE_IMAGE_UNITS", 8 },
      { GL_MAX_FRAGMENT_UNIFORM_VECTORS, "GL_MAX_FRAGMENT_UNIFORM_VECTORS", 16 },
      { GL_MAX_CUBE_MAP_TEXTURE_SIZE, "GL_MAX_CUBE_MAP_TEXTURE_SIZE", 16 },
      { GL_MAX_RENDERBUFFER_SIZE, "GL_MAX_RENDERBUFFER_SIZE", 1 },
      { GL_MAX_TEXTURE_SIZE, "GL_MAX_TEXTURE_SIZE", 64 },
      { GL_SUBPIXEL_BITS, "GL_SUBPIXEL_BITS", 4 },
      { GL_NUM_COMPRESSED_TEXTURE_FORMATS, "GL_NUM_COMPRESSED_TEXTURE_FORMATS", 0 },
      { GL_NUM_SHADER_BINARY_FORMATS, "GL_NUM_SHADER_BINARY_FORMATS", 0 },
   };
   int bad = 0;
   for (unsigned i = 0; i < sizeof(lim) / sizeof(lim[0]); ++i) {
      GLint v = -1;
      glGetIntegerv(lim[i].e, &v);
      printf("limits: %-38s %6d  (GLES 2.0 minimum %d)%s\n", lim[i].name, v, lim[i].min,
             v < lim[i].min ? "  BELOW" : "");
      bad += v < lim[i].min;
   }
   GLint vp[2], pr[2], lr[2];
   GLboolean sc = GL_FALSE;
   glGetIntegerv(GL_MAX_VIEWPORT_DIMS, vp);
   glGetIntegerv(GL_ALIASED_POINT_SIZE_RANGE, pr);
   glGetIntegerv(GL_ALIASED_LINE_WIDTH_RANGE, lr);
   glGetBooleanv(GL_SHADER_COMPILER, &sc);
   printf("limits: GL_MAX_VIEWPORT_DIMS %dx%d, points %d..%d, lines %d..%d, shader compiler %d\n",
          vp[0], vp[1], pr[0], pr[1], lr[0], lr[1], sc);
   bad += pr[0] > 1 || pr[1] < 1 || lr[0] > 1 || lr[1] < 1 || !sc;
   static const GLenum sh[2] = { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER };
   static const GLenum pt[6] = { GL_LOW_FLOAT, GL_MEDIUM_FLOAT, GL_HIGH_FLOAT,
                                 GL_LOW_INT, GL_MEDIUM_INT, GL_HIGH_INT };
   static const char *ptn[6] = { "lowp float", "mediump float", "highp float",
                                 "lowp int", "mediump int", "highp int" };
   for (int i = 0; i < 2; ++i)
      for (int j = 0; j < 6; ++j) {
         GLint range[2] = { 0, 0 }, prec = 0;
         glGetShaderPrecisionFormat(sh[i], pt[j], range, &prec);
         printf("limits: %s %-13s range 2^%d..2^%d, precision 2^-%d\n", i ? "fragment" : "vertex  ",
                ptn[j], range[0], range[1], prec);
      }
   printf("limits: GL_EXTENSIONS %s\n", glGetString(GL_EXTENSIONS));
   printf("limits: EGL_EXTENSIONS %s\n", eglQueryString(dpy, EGL_EXTENSIONS));

   /* varying packing: 12 floats fit GLES 2's 8 vec4 slots and must link
    * and draw */
   {
      GLuint p = uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\n"
                          "varying float v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11;\n"
                          "void main() { gl_Position = vec4(a_pos, 0.0, 1.0);\n"
                          "v0 = a_col.r * 0.01; v1 = v0 * 2.0; v2 = v0 * 3.0; v3 = v0 * 4.0;\n"
                          "v4 = v0 * 5.0; v5 = v0 * 6.0; v6 = v0 * 7.0; v7 = v0 * 8.0;\n"
                          "v8 = v0 * 9.0; v9 = v0 * 10.0; v10 = v0 * 11.0; v11 = v0 * 12.0; }\n",
                          "precision highp float;\n"
                          "varying float v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11;\n"
                          "void main() { gl_FragColor = vec4(v0 + v1 + v2 + v3 + v4 + v5,\n"
                          "v6 + v7 + v8, v9 + v10 + v11, 1.0); }\n");
      (void)p;
      glGenBuffers(1, &prim_vbo);
      glViewport(0, 0, W, H);
      const float q[6][6] = { { 0, 0, 1, 1, 1, 1 }, { W, 0, 1, 1, 1, 1 }, { 0, H, 1, 1, 1, 1 },
                              { W, 0, 1, 1, 1, 1 }, { W, H, 1, 1, 1, 1 }, { 0, H, 1, 1, 1, 1 } };
      glClearColor(0, 0, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      prim_draw(GL_TRIANGLES, &q[0][0], 6);
      const float e[3] = { 0.21f, 0.24f, 0.33f };
      uni_check("12 float varyings (packed into 8 vec4)", e, 0, 0, W, H);
   }
   /* render targets at the sizes Android uses: a 2048 atlas, landscape */
   {
      static const int sz[6][2] = { { 1125, 2436 }, { 2436, 1125 }, { 2048, 2048 },
                                    { 4096, 1024 }, { 1024, 4096 }, { 4096, 4096 } };
      GLuint pc = uni_prog("attribute vec2 a_pos;\nattribute vec4 a_col;\n"
                           "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n",
                           "precision mediump float;\nuniform vec4 u_c;\n"
                           "void main() { gl_FragColor = u_c; }\n");
      GLint u_c = glGetUniformLocation(pc, "u_c");
      /* LIM_ONLY=WxH: that size alone; LIM_Z=0: without the depth buffer */
      int only_w = 0, only_h = 0, use_z = !getenv("LIM_Z") || atoi(getenv("LIM_Z"));
      if (getenv("LIM_ONLY"))
         sscanf(getenv("LIM_ONLY"), "%dx%d", &only_w, &only_h);
      for (int k = 0; k < 6; ++k) {
         GLuint fb, tex, zb = 0;
         if (only_w && (sz[k][0] != only_w || sz[k][1] != only_h))
            continue;
         glGenTextures(1, &tex);
         glBindTexture(GL_TEXTURE_2D, tex);
         glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, sz[k][0], sz[k][1], 0, GL_RGBA,
                      GL_UNSIGNED_BYTE, NULL);
         glGenFramebuffers(1, &fb);
         glBindFramebuffer(GL_FRAMEBUFFER, fb);
         glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
         /* with a depth buffer of the same size, the draw depth-tested
          * (GL_LESS against the clear's 1.0) */
         if (use_z) {
            glGenRenderbuffers(1, &zb);
            glBindRenderbuffer(GL_RENDERBUFFER, zb);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, sz[k][0], sz[k][1]);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, zb);
         }
         glViewport(0, 0, sz[k][0], sz[k][1]);
         glClearColor(1, 0, 0, 1);
         glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
         glEnable(GL_DEPTH_TEST);
         glDepthFunc(GL_LESS);
         const float tri[3][6] = { { -1, -1, 0, 1, 0, 1 }, { 3, -1, 0, 1, 0, 1 },
                                   { -1, 3, 0, 1, 0, 1 } };
         glBindBuffer(GL_ARRAY_BUFFER, prim_vbo);
         glBufferData(GL_ARRAY_BUFFER, sizeof(tri), tri, GL_STREAM_DRAW);
         glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 24, (void *)0);
         glEnableVertexAttribArray(0);
         glDisableVertexAttribArray(1);
         glUniform4f(u_c, 0, 1, 0, 1);
         glDrawArrays(GL_TRIANGLES, 0, 3);
         /* the depth across a pass: a readback ends the pass (the depth
          * stored), then red at the same depth, which GL_LESS keeps out
          * only if the depth came back */
         if (use_z) {
            unsigned char dummy[4];
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, dummy);
            glUniform4f(u_c, 1, 0, 0, 1);
            glDrawArrays(GL_TRIANGLES, 0, 3);
         }
         glDisable(GL_DEPTH_TEST);
         unsigned char px[4] = { 0 }, corner[4] = { 0 };
         glReadPixels(sz[k][0] / 2, sz[k][1] / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
         glReadPixels(sz[k][0] - 1, sz[k][1] - 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, corner);
         int ok = px[1] == 255 && !px[0] && corner[1] == 255 && !corner[0];
         printf("limits: render target %dx%d: centre %02x%02x%02x, far corner %02x%02x%02x %s\n",
                sz[k][0], sz[k][1], px[0], px[1], px[2], corner[0], corner[1], corner[2],
                ok ? "drawn" : "NOT DRAWN");
         bad += !ok;
         glBindFramebuffer(GL_FRAMEBUFFER, 0);
         glDeleteFramebuffers(1, &fb);
         glDeleteTextures(1, &tex);
         if (zb)
            glDeleteRenderbuffers(1, &zb);
      }
   }
   bad += prim_bad;
   printf("limits: %s (GL error %#x)\n", bad ? "FAILED" : "all as GLES 2.0 requires", glGetError());
   return bad != 0;
}

/* ---- showcase: every feature on one screen, ten animated panels ---- */

struct sc_vbuf { GLuint vbo; int n; };

static GLuint sc_prog(const char *vs, const char *fs)
{
   GLuint p = glCreateProgram();
   GLint ok;
   glAttachShader(p, shader(GL_VERTEX_SHADER, vs));
   glAttachShader(p, shader(GL_FRAGMENT_SHADER, fs));
   static const char *names[] = { "a_pos", "a_nrm", "a_uv", "a_col", "a_idx" };
   for (int i = 0; i < 5; ++i)
      glBindAttribLocation(p, i, names[i]);
   glLinkProgram(p);
   glGetProgramiv(p, GL_LINK_STATUS, &ok);
   if (!ok) {
      char log[2048];
      glGetProgramInfoLog(p, sizeof(log), NULL, log);
      fprintf(stderr, "showcase: link: %s\n", log);
      die("showcase: link");
   }
   return p;
}

static void m_ident(float *m)
{
   memset(m, 0, 64);
   m[0] = m[5] = m[10] = m[15] = 1;
}

static void m_persp(float *m, float fovy, float aspect, float n, float f)
{
   float t = 1.0f / tanf(fovy / 2);
   memset(m, 0, 64);
   m[0] = t / aspect; m[5] = t; m[10] = (f + n) / (n - f); m[11] = -1; m[14] = 2 * f * n / (n - f);
}

/* r = a * b (column-major) */
static void m_mul(float *r, const float *a, const float *b)
{
   float t[16];
   for (int c = 0; c < 4; ++c)
      for (int i = 0; i < 4; ++i)
         t[c * 4 + i] = a[i] * b[c * 4] + a[4 + i] * b[c * 4 + 1] + a[8 + i] * b[c * 4 + 2] +
                        a[12 + i] * b[c * 4 + 3];
   memcpy(r, t, 64);
}

static void m_rot(float *m, float ang, float x, float y, float z)
{
   float l = sqrtf(x * x + y * y + z * z), c = cosf(ang), s = sinf(ang), k = 1 - c;
   x /= l; y /= l; z /= l;
   float r[16] = { x * x * k + c, y * x * k + z * s, z * x * k - y * s, 0,
                   x * y * k - z * s, y * y * k + c, z * y * k + x * s, 0,
                   x * z * k + y * s, y * z * k - x * s, z * z * k + c, 0, 0, 0, 0, 1 };
   m_mul(m, m, r);
}

static void m_trans(float *m, float x, float y, float z)
{
   float t[16];
   m_ident(t);
   t[12] = x; t[13] = y; t[14] = z;
   m_mul(m, m, t);
}

/* the display's y runs down the screen (GL's y 0 is the buffer's first
 * row, which the panel shows at the top): every panel flips clip y */
static void m_flip(float *m)
{
   float f[16];
   m_ident(f);
   f[5] = -1;
   m_mul(m, f, m);
}

static GLuint sc_buf(const float *data, size_t bytes)
{
   GLuint b;
   glGenBuffers(1, &b);
   glBindBuffer(GL_ARRAY_BUFFER, b);
   glBufferData(GL_ARRAY_BUFFER, bytes, data, GL_STATIC_DRAW);
   return b;
}

static void sc_attr(int loc, int n, int stride, int off)
{
   glVertexAttribPointer(loc, n, GL_FLOAT, GL_FALSE, stride * 4, (void *)(intptr_t)(off * 4));
   glEnableVertexAttribArray(loc);
}

static void sc_attrs_off(void)
{
   for (int i = 0; i < 5; ++i)
      glDisableVertexAttribArray(i);
}

#define SC_PARTICLES 1500
#define SC_QUADS 60

struct showcase {
   unsigned w, h;
   GLuint p_cube, p_rtt_star, p_tex, p_part, p_flat, p_face, p_inst, p_julia, p_depth, p_disc;
   GLuint b_cube, b_star, b_quad, b_part, b_wire, b_wire_idx, b_curve, b_cyl, b_inst, b_planes,
      b_disc;
   int n_cyl, n_curve, n_disc;
   GLuint tex_check, tex_rtt, fbo_rtt;
};

/* the panels: 2 columns, 5 rows, below the notch */
static void sc_panel(const struct showcase *s, int i, int *x, int *y, int *pw, int *ph)
{
   const int gap = 15, top = 130, bottom = 60;
   *pw = (s->w - 3 * gap) / 2;
   *ph = (s->h - top - bottom - 4 * gap) / 5;
   *x = gap + (i & 1) * (*pw + gap);
   *y = top + (i / 2) * (*ph + gap);
}

/* a panel: scissored background clear, its viewport, the scissor kept on
 * so nothing leaves it */
static float sc_begin(const struct showcase *s, int i, float r, float g, float b)
{
   int x, y, pw, ph;
   sc_panel(s, i, &x, &y, &pw, &ph);
   glEnable(GL_SCISSOR_TEST);
   glScissor(x, y, pw, ph);
   glClearColor(r, g, b, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   glViewport(x, y, pw, ph);
   return (float)pw / ph;
}

static void showcase_setup(struct showcase *s, unsigned w, unsigned h)
{
   s->w = w;
   s->h = h;

   /* 1: a lit, textured cube (mipmapped, trilinear) */
   s->p_cube = sc_prog(
      "uniform mat4 u_mvp, u_model;\nattribute vec3 a_pos, a_nrm;\nattribute vec2 a_uv;\n"
      "varying vec2 v_uv;\nvarying float v_light;\n"
      "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0);\n"
      "  vec3 n = normalize((u_model * vec4(a_nrm, 0.0)).xyz);\n"
      "  v_light = 0.25 + 0.75 * max(dot(n, normalize(vec3(0.4, 0.7, 0.6))), 0.0);\n"
      "  v_uv = a_uv * 2.0; }\n",
      "precision mediump float;\nuniform sampler2D u_tex;\nvarying vec2 v_uv;\n"
      "varying float v_light;\n"
      "void main() { gl_FragColor = vec4(texture2D(u_tex, v_uv).rgb * v_light, 1.0); }\n");
   {
      static const float f[6][3] = { { 0, 0, 1 }, { 0, 0, -1 }, { 1, 0, 0 },
                                     { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 } };
      static float v[36 * 8];
      int n = 0;
      for (int k = 0; k < 6; ++k) {
         float N[3] = { f[k][0], f[k][1], f[k][2] }, U[3], V[3];
         /* two axes in the face, U x V = N (counter-clockwise outside) */
         if (fabsf(N[1]) > 0.5f) { U[0] = 1; U[1] = 0; U[2] = 0; }
         else { U[0] = -N[2]; U[1] = 0; U[2] = N[0]; }
         V[0] = N[1] * U[2] - N[2] * U[1]; V[1] = N[2] * U[0] - N[0] * U[2];
         V[2] = N[0] * U[1] - N[1] * U[0];
         static const float c[6][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, -1 }, { 1, 1 }, { -1, 1 } };
         for (int j = 0; j < 6; ++j) {
            float *o = v + 8 * n++;
            for (int a = 0; a < 3; ++a)
               o[a] = N[a] + c[j][0] * U[a] + c[j][1] * V[a];
            memcpy(o + 3, N, 12);
            o[6] = (c[j][0] + 1) / 2;
            o[7] = (c[j][1] + 1) / 2;
         }
      }
      s->b_cube = sc_buf(v, sizeof(v));
      /* a checker with rings, mipmaps generated */
      static unsigned char t[128 * 128 * 4];
      for (int y = 0; y < 128; ++y)
         for (int x = 0; x < 128; ++x) {
            unsigned char *p = t + 4 * (y * 128 + x);
            int ch = ((x >> 4) ^ (y >> 4)) & 1;
            float d = hypotf(x - 64, y - 64);
            int ring = ((int)(d / 6)) & 1;
            p[0] = ch ? 230 : 40;
            p[1] = ch ? (ring ? 120 : 200) : 90;
            p[2] = ch ? 40 : (ring ? 220 : 160);
            p[3] = 255;
         }
      glGenTextures(1, &s->tex_check);
      glBindTexture(GL_TEXTURE_2D, s->tex_check);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 128, 128, 0, GL_RGBA, GL_UNSIGNED_BYTE, t);
      glGenerateMipmap(GL_TEXTURE_2D);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
   }

   /* 2: render to a 565 texture: a star fan, shown on a spinning quad */
   s->p_rtt_star = sc_prog(
      "uniform float u_t;\nattribute vec2 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
      "void main() { float c = cos(u_t), s = sin(u_t);\n"
      "  gl_Position = vec4(mat2(c, s, -s, c) * a_pos, 0.0, 1.0); v_col = a_col; }\n",
      "precision mediump float;\nvarying vec4 v_col;\nvoid main() { gl_FragColor = v_col; }\n");
   {
      static float v[(2 + 10) * 6];
      int n = 0;
      float *o = v;
      o[0] = 0; o[1] = 0; o[2] = 1; o[3] = 1; o[4] = 1; o[5] = 1;
      n = 1;
      for (int k = 0; k <= 10; ++k) {
         float a = k * (float)M_PI / 5, r = k & 1 ? 0.38f : 0.9f;
         o = v + 6 * n++;
         o[0] = r * sinf(a); o[1] = r * cosf(a);
         o[2] = 0.5f + 0.5f * sinf(a); o[3] = 0.5f + 0.5f * sinf(a + 2.1f);
         o[4] = 0.5f + 0.5f * sinf(a + 4.2f); o[5] = 1;
      }
      s->b_star = sc_buf(v, sizeof(v));
   }
   s->p_tex = sc_prog(
      "uniform mat4 u_mvp;\nattribute vec3 a_pos;\nattribute vec2 a_uv;\nvarying vec2 v_uv;\n"
      "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0); v_uv = a_uv; }\n",
      "precision mediump float;\nuniform sampler2D u_tex;\nvarying vec2 v_uv;\n"
      "void main() { gl_FragColor = texture2D(u_tex, v_uv); }\n");
   {
      static const float q[4 * 5] = { -1, -1, 0, 0, 0, 1, -1, 0, 1, 0, -1, 1, 0, 0, 1, 1, 1, 0, 1, 1 };
      s->b_quad = sc_buf(q, sizeof(q));
      glGenTextures(1, &s->tex_rtt);
      glBindTexture(GL_TEXTURE_2D, s->tex_rtt);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 256, 256, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, NULL);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glGenFramebuffers(1, &s->fbo_rtt);
      glBindFramebuffer(GL_FRAMEBUFFER, s->fbo_rtt);
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->tex_rtt, 0);
      if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
         die("showcase: 565 framebuffer incomplete");
   }

   /* 3: particles: sizes per point, round sprites (gl_PointCoord,
    * discard), additive blending */
   s->p_part = sc_prog(
      "uniform float u_t, u_scale;\nattribute vec4 a_col;\nvarying vec3 v_col;\n"
      "void main() { float life = fract(u_t * 0.35 + a_col.w);\n"
      "  float ang = a_col.x * 6.2831853;\n"
      "  vec2 vel = vec2(cos(ang) * 0.55 * a_col.y, 1.4 + 0.9 * a_col.z);\n"
      "  vec2 p = vec2(0.0, -0.9) + vel * life + vec2(0.0, -1.6) * life * life;\n"
      "  gl_Position = vec4(p, 0.0, 1.0);\n"
      "  gl_PointSize = u_scale * (6.0 + 34.0 * (1.0 - life) * a_col.z);\n"
      "  v_col = mix(vec3(1.0, 0.85, 0.3), vec3(0.9, 0.15, 0.4), life) * (1.0 - life * 0.7); }\n",
      "precision mediump float;\nvarying vec3 v_col;\n"
      "void main() { vec2 d = gl_PointCoord - vec2(0.5);\n"
      "  float r2 = dot(d, d); if (r2 > 0.25) discard;\n"
      "  gl_FragColor = vec4(v_col * (1.0 - r2 * 3.2), 1.0); }\n");
   {
      static float v[SC_PARTICLES * 4];
      unsigned seed = 12345;
      for (int i = 0; i < SC_PARTICLES * 4; ++i) {
         seed = seed * 1103515245u + 12345u;
         v[i] = (seed >> 8 & 0xffff) / 65536.0f;
      }
      s->b_part = sc_buf(v, sizeof(v));
   }

   /* 4 and 5: flat colour (stencil shapes, the solid cube, lines) */
   s->p_flat = sc_prog(
      "uniform mat4 u_mvp;\nattribute vec3 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
      "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0); v_col = a_col; }\n",
      "precision mediump float;\nuniform vec4 u_tint;\nvarying vec4 v_col;\n"
      "void main() { gl_FragColor = v_col * u_tint; }\n");
   {
      /* the cube's 8 corners and 12 edges, indexed lines */
      static float v[8 * 7];
      for (int i = 0; i < 8; ++i) {
         float *o = v + 7 * i;
         o[0] = i & 1 ? 1 : -1; o[1] = i & 2 ? 1 : -1; o[2] = i & 4 ? 1 : -1;
         o[3] = 1; o[4] = 1; o[5] = 1; o[6] = 1;
      }
      s->b_wire = sc_buf(v, sizeof(v));
      static const unsigned short e[24] = { 0, 1, 2, 3, 4, 5, 6, 7, 0, 2, 1, 3,
                                            4, 6, 5, 7, 0, 4, 1, 5, 2, 6, 3, 7 };
      glGenBuffers(1, &s->b_wire_idx);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->b_wire_idx);
      glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(e), e, GL_STATIC_DRAW);
      /* a Lissajous curve, one line strip */
      static float c[400 * 7];
      s->n_curve = 400;
      for (int i = 0; i < 400; ++i) {
         float a = i * 2 * (float)M_PI / 399;
         float *o = c + 7 * i;
         o[0] = 0.9f * sinf(3 * a); o[1] = 0.85f * sinf(4 * a + 0.5f); o[2] = 0;
         o[3] = 0.5f + 0.5f * sinf(a); o[4] = 0.5f + 0.5f * cosf(2 * a); o[5] = 1; o[6] = 1;
      }
      s->b_curve = sc_buf(c, sizeof(c));
   }

   /* 6: gl_FrontFacing on an open cylinder (a triangle strip) */
   s->p_face = sc_prog(
      "uniform mat4 u_mvp;\nattribute vec3 a_pos;\nattribute vec2 a_uv;\nvarying vec2 v_uv;\n"
      "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0); v_uv = a_uv; }\n",
      "precision mediump float;\nvarying vec2 v_uv;\n"
      "void main() { float k = step(0.5, fract(v_uv.x * 8.0)) * 0.25 + 0.75;\n"
      "  gl_FragColor = gl_FrontFacing ? vec4(1.0, 0.55, 0.1, 1.0) * k\n"
      "                                : vec4(0.15, 0.45, 1.0, 1.0) * k; }\n");
   {
      static float v[(48 + 1) * 2 * 5];
      int n = 0;
      for (int i = 0; i <= 48; ++i) {
         float a = i * 2 * (float)M_PI / 48;
         for (int k = 0; k < 2; ++k) {
            float *o = v + 5 * n++;
            /* top then bottom: counter-clockwise seen from outside */
            o[0] = cosf(a); o[1] = k ? -0.8f : 0.8f; o[2] = -sinf(a);
            o[3] = i / 48.0f; o[4] = (float)k;
         }
      }
      s->n_cyl = n;
      s->b_cyl = sc_buf(v, sizeof(v));
   }

   /* 7: 60 quads placed by a 120-vec4 uniform array (1920 bytes, past
    * the 512 bytes of uniform registers), indexed per vertex */
   s->p_inst = sc_prog(
      "uniform vec4 u_inst[120];\nuniform float u_aspect;\n"
      "attribute vec2 a_pos;\nattribute float a_idx;\nvarying vec4 v_col;\n"
      "void main() { int i = int(a_idx);\n"
      "  vec4 p = u_inst[2 * i];\n"
      "  float c = cos(p.w), s = sin(p.w);\n"
      "  vec2 q = mat2(c, s, -s, c) * a_pos * p.z;\n"
      "  gl_Position = vec4(p.x + q.x / u_aspect, p.y + q.y, 0.0, 1.0);\n"
      "  v_col = u_inst[2 * i + 1]; }\n",
      "precision mediump float;\nvarying vec4 v_col;\nvoid main() { gl_FragColor = v_col; }\n");
   {
      static float v[SC_QUADS * 6 * 3];
      static const float c[6][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, -1 }, { 1, 1 }, { -1, 1 } };
      for (int i = 0; i < SC_QUADS; ++i)
         for (int j = 0; j < 6; ++j) {
            float *o = v + 3 * (6 * i + j);
            o[0] = c[j][0]; o[1] = c[j][1]; o[2] = (float)i;
         }
      s->b_inst = sc_buf(v, sizeof(v));
   }

   /* 8: a Julia set: a loop with break and continue, integer division */
   s->p_julia = sc_prog(
      "attribute vec3 a_pos;\nattribute vec2 a_uv;\nvarying vec2 v_uv;\n"
      "void main() { gl_Position = vec4(a_pos.x, -a_pos.y, 0.0, 1.0); v_uv = a_uv; }\n",
      "precision highp float;\nuniform vec2 u_c;\nuniform float u_aspect;\nvarying vec2 v_uv;\n"
      "void main() { vec2 z = (v_uv - 0.5) * vec2(3.0 * u_aspect, 3.0);\n"
      "  int n = 0;\n"
      "  for (int k = 0; k < 96; k++) {\n"
      "    if (dot(z, z) > 4.0) break;\n"
      "    z = vec2(z.x * z.x - z.y * z.y, 2.0 * z.x * z.y) + u_c;\n"
      "    n++;\n"
      "    if (k < 2) continue;\n"
      "  }\n"
      "  int band = n - 6 * (n / 6);\n"
      "  float f = float(n) / 96.0;\n"
      "  vec3 col = n >= 96 ? vec3(0.02, 0.0, 0.08)\n"
      "      : vec3(0.5 + 0.5 * cos(6.0 * f + 0.0), 0.5 + 0.5 * cos(6.0 * f + 2.0),\n"
      "             0.5 + 0.5 * cos(6.0 * f + 4.0)) * (0.7 + 0.06 * float(band));\n"
      "  gl_FragColor = vec4(col, 1.0); }\n");

   /* 9: intersecting planes, coloured by gl_FragCoord.z */
   s->p_depth = sc_prog(
      "uniform mat4 u_mvp;\nattribute vec3 a_pos;\nattribute vec4 a_col;\nvarying vec4 v_col;\n"
      "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0); v_col = a_col; }\n",
      "precision highp float;\nvarying vec4 v_col;\n"
      "void main() { float d = 1.0 - (gl_FragCoord.z - 0.9) * 8.0;\n"
      "  gl_FragColor = vec4(v_col.rgb * clamp(d, 0.15, 1.0), 1.0); }\n");
   {
      static float v[3 * 6 * 7];
      static const float cols[3][3] = { { 1, 0.3f, 0.3f }, { 0.3f, 1, 0.4f }, { 0.35f, 0.5f, 1 } };
      static const float c[6][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, -1 }, { 1, 1 }, { -1, 1 } };
      for (int k = 0; k < 3; ++k)
         for (int j = 0; j < 6; ++j) {
            float *o = v + 7 * (6 * k + j);
            float a = c[j][0], b = c[j][1];
            if (k == 0) { o[0] = a; o[1] = b; o[2] = 0; }
            else if (k == 1) { o[0] = a; o[1] = 0; o[2] = b; }
            else { o[0] = 0; o[1] = a; o[2] = b; }
            memcpy(o + 3, cols[k], 12);
            o[6] = 1;
         }
      s->b_planes = sc_buf(v, sizeof(v));
   }

   /* 10: blended discs (triangle fans) */
   s->p_disc = sc_prog(
      "uniform vec2 u_at;\nuniform float u_r, u_aspect;\nattribute vec2 a_pos;\n"
      "varying vec2 v_p;\n"
      "void main() { v_p = a_pos; gl_Position = vec4(u_at + a_pos * u_r * vec2(1.0 / u_aspect, 1.0),"
      " 0.0, 1.0); }\n",
      "precision mediump float;\nuniform vec4 u_col;\nvarying vec2 v_p;\n"
      "void main() { gl_FragColor = vec4(u_col.rgb, u_col.a * (1.0 - 0.5 * dot(v_p, v_p))); }\n");
   {
      static float v[(2 + 64) * 2];
      v[0] = v[1] = 0;
      for (int k = 0; k <= 64; ++k) {
         float a = k * 2 * (float)M_PI / 64;
         v[2 + 2 * k] = cosf(a);
         v[3 + 2 * k] = sinf(a);
      }
      s->n_disc = 66;
      s->b_disc = sc_buf(v, sizeof(v));
   }
}

static void showcase_draw(struct showcase *s, double t, GLuint target)
{
   float m[16], p[16], mv[16];
   const float ft = (float)t;

   /* the 565 texture first: its own pass (stripes from scissored clears,
    * the rotating star on top) */
   glBindFramebuffer(GL_FRAMEBUFFER, s->fbo_rtt);
   glViewport(0, 0, 256, 256);
   glDisable(GL_DEPTH_TEST);
   glDisable(GL_STENCIL_TEST);
   glDisable(GL_BLEND);
   glDisable(GL_CULL_FACE);
   glEnable(GL_SCISSOR_TEST);
   for (int k = 0; k < 8; ++k) {
      glScissor(0, k * 32, 256, 32);
      glClearColor(k & 1 ? 0.1f : 0.25f, 0.12f + 0.08f * (k & 3), k & 1 ? 0.35f : 0.2f, 1);
      glClear(GL_COLOR_BUFFER_BIT);
   }
   glDisable(GL_SCISSOR_TEST);
   glUseProgram(s->p_rtt_star);
   glUniform1f(glGetUniformLocation(s->p_rtt_star, "u_t"), ft * 1.3f);
   sc_attrs_off();
   glBindBuffer(GL_ARRAY_BUFFER, s->b_star);
   sc_attr(0, 2, 6, 0);
   sc_attr(3, 4, 6, 2);
   glDrawArrays(GL_TRIANGLE_FAN, 0, 12);

   /* the screen */
   glBindFramebuffer(GL_FRAMEBUFFER, target);
   glDisable(GL_SCISSOR_TEST);
   glViewport(0, 0, s->w, s->h);
   glClearColor(0.03f, 0.03f, 0.05f, 1);
   glClearDepthf(1);
   glClearStencil(0);
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
   glFrontFace(GL_CW);   /* the clip-y flip mirrors the winding */

   /* 1: the textured cube */
   {
      float aspect = sc_begin(s, 0, 0.10f, 0.12f, 0.20f), model[16];
      glEnable(GL_DEPTH_TEST);
      glDepthFunc(GL_LESS);
      glEnable(GL_CULL_FACE);
      glCullFace(GL_BACK);
      m_ident(model);
      m_rot(model, ft * 0.7f, 0.3f, 1, 0.1f);
      m_rot(model, ft * 0.4f, 1, 0, 0.2f);
      m_persp(p, 0.9f, aspect, 1, 20);
      m_ident(mv);
      m_trans(mv, 0, 0, -4.2f);
      m_mul(mv, mv, model);
      m_mul(m, p, mv);
      m_flip(m);
      glUseProgram(s->p_cube);
      glUniformMatrix4fv(glGetUniformLocation(s->p_cube, "u_mvp"), 1, GL_FALSE, m);
      glUniformMatrix4fv(glGetUniformLocation(s->p_cube, "u_model"), 1, GL_FALSE, model);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, s->tex_check);
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_cube);
      sc_attr(0, 3, 8, 0);
      sc_attr(1, 3, 8, 3);
      sc_attr(2, 2, 8, 6);
      glDrawArrays(GL_TRIANGLES, 0, 36);
      glDisable(GL_CULL_FACE);
      glDisable(GL_DEPTH_TEST);
   }
   /* 2: the 565 texture on a spinning quad */
   {
      float aspect = sc_begin(s, 1, 0.16f, 0.10f, 0.14f);
      m_persp(p, 0.9f, aspect, 1, 20);
      m_ident(mv);
      m_trans(mv, 0, 0, -3.0f);
      m_rot(mv, ft * 0.9f, 0, 1, 0);
      m_rot(mv, 0.3f * sinf(ft * 0.6f), 1, 0, 0);
      m_mul(m, p, mv);
      m_flip(m);
      glUseProgram(s->p_tex);
      glUniformMatrix4fv(glGetUniformLocation(s->p_tex, "u_mvp"), 1, GL_FALSE, m);
      glBindTexture(GL_TEXTURE_2D, s->tex_rtt);
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_quad);
      sc_attr(0, 3, 5, 0);
      sc_attr(2, 2, 5, 3);
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
   }
   /* 3: particles */
   {
      sc_begin(s, 2, 0.02f, 0.02f, 0.06f);
      glEnable(GL_BLEND);
      glBlendFunc(GL_ONE, GL_ONE);
      glUseProgram(s->p_part);
      glUniform1f(glGetUniformLocation(s->p_part, "u_t"), ft);
      glUniform1f(glGetUniformLocation(s->p_part, "u_scale"), s->w / 1125.0f);
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_part);
      sc_attr(3, 4, 4, 0);
      glDrawArrays(GL_POINTS, 0, SC_PARTICLES);
      glDisable(GL_BLEND);
   }
   /* 4: a stencil mask: a rotating star into stencil only, then two
    * patterns split by it */
   {
      float aspect = sc_begin(s, 3, 0.05f, 0.05f, 0.05f);
      glEnable(GL_STENCIL_TEST);
      glStencilFunc(GL_ALWAYS, 1, 0xff);
      glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
      glColorMask(0, 0, 0, 0);
      glUseProgram(s->p_flat);
      m_ident(m);
      float sc = 1.0f + 0.15f * sinf(ft * 1.7f);
      m[0] = sc / aspect * 1.1f; m[5] = sc * 1.1f;
      m_rot(m, -ft * 0.8f, 0, 0, 1);
      m_flip(m);
      glUniformMatrix4fv(glGetUniformLocation(s->p_flat, "u_mvp"), 1, GL_FALSE, m);
      static const float white[4] = { 1, 1, 1, 1 };
      glUniform4fv(glGetUniformLocation(s->p_flat, "u_tint"), 1, white);
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_star);
      sc_attr(0, 2, 6, 0);
      sc_attr(3, 4, 6, 2);
      glDrawArrays(GL_TRIANGLE_FAN, 0, 12);
      glColorMask(1, 1, 1, 1);
      glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
      /* stripes: the Julia program's colours would do, but a flat
       * gradient fan per side keeps it simple */
      glUseProgram(s->p_julia);
      glUniform1f(glGetUniformLocation(s->p_julia, "u_aspect"), aspect);
      glBindBuffer(GL_ARRAY_BUFFER, s->b_quad);
      sc_attrs_off();
      sc_attr(0, 3, 5, 0);
      sc_attr(2, 2, 5, 3);
      glStencilFunc(GL_EQUAL, 1, 0xff);
      glUniform2f(glGetUniformLocation(s->p_julia, "u_c"), -0.8f + 0.1f * sinf(ft * 0.5f), 0.156f);
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
      glStencilFunc(GL_NOTEQUAL, 1, 0xff);
      glUseProgram(s->p_flat);
      m_ident(m);
      glUniformMatrix4fv(glGetUniformLocation(s->p_flat, "u_mvp"), 1, GL_FALSE, m);
      static const float dim[4] = { 0.25f, 0.3f, 0.4f, 1 };
      glUniform4fv(glGetUniformLocation(s->p_flat, "u_tint"), 1, dim);
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_curve);
      sc_attr(0, 3, 7, 0);
      sc_attr(3, 4, 7, 3);
      for (int k = 0; k < 6; ++k) {
         float mm[16];
         m_ident(mm);
         mm[0] = 1.2f; mm[5] = 1.2f;
         m_rot(mm, ft * 0.2f + k * 0.5f, 0, 0, 1);
         m_flip(mm);
         glUniformMatrix4fv(glGetUniformLocation(s->p_flat, "u_mvp"), 1, GL_FALSE, mm);
         glDrawArrays(GL_LINE_LOOP, 0, s->n_curve);
      }
      glDisable(GL_STENCIL_TEST);
   }
   /* 5: a solid cube pushed back by polygon offset, its edges as indexed
    * lines at the same depth, and a line strip around it */
   {
      float aspect = sc_begin(s, 4, 0.08f, 0.08f, 0.10f), model[16];
      glEnable(GL_DEPTH_TEST);
      glDepthFunc(GL_LEQUAL);
      m_persp(p, 0.9f, aspect, 1, 20);
      m_ident(model);
      m_rot(model, ft * 0.5f, 1, 1, 0.3f);
      m_ident(mv);
      m_trans(mv, 0, 0, -4.5f);
      m_mul(mv, mv, model);
      m_mul(m, p, mv);
      m_flip(m);
      glUseProgram(s->p_cube);
      glUniformMatrix4fv(glGetUniformLocation(s->p_cube, "u_mvp"), 1, GL_FALSE, m);
      glUniformMatrix4fv(glGetUniformLocation(s->p_cube, "u_model"), 1, GL_FALSE, model);
      glBindTexture(GL_TEXTURE_2D, s->tex_check);
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_cube);
      sc_attr(0, 3, 8, 0);
      sc_attr(1, 3, 8, 3);
      sc_attr(2, 2, 8, 6);
      glEnable(GL_POLYGON_OFFSET_FILL);
      glPolygonOffset(1.0f, 2.0f);
      glDrawArrays(GL_TRIANGLES, 0, 36);
      glDisable(GL_POLYGON_OFFSET_FILL);
      glUseProgram(s->p_flat);
      glUniformMatrix4fv(glGetUniformLocation(s->p_flat, "u_mvp"), 1, GL_FALSE, m);
      static const float yellow[4] = { 1, 0.95f, 0.3f, 1 };
      glUniform4fv(glGetUniformLocation(s->p_flat, "u_tint"), 1, yellow);
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_wire);
      sc_attr(0, 3, 7, 0);
      sc_attr(3, 4, 7, 3);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->b_wire_idx);
      glDrawElements(GL_LINES, 24, GL_UNSIGNED_SHORT, 0);
      glDisable(GL_DEPTH_TEST);
      m_ident(m);
      m[0] = 1 / aspect * 1.3f; m[5] = 1.0f;
      m_rot(m, ft * 0.3f, 0, 0, 1);
      m_flip(m);
      glUniformMatrix4fv(glGetUniformLocation(s->p_flat, "u_mvp"), 1, GL_FALSE, m);
      static const float white[4] = { 1, 1, 1, 1 };
      glUniform4fv(glGetUniformLocation(s->p_flat, "u_tint"), 1, white);
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_curve);
      sc_attr(0, 3, 7, 0);
      sc_attr(3, 4, 7, 3);
      glDrawArrays(GL_LINE_STRIP, 0, s->n_curve);
   }
   /* 6: gl_FrontFacing: outside orange, inside blue */
   {
      float aspect = sc_begin(s, 5, 0.12f, 0.12f, 0.12f);
      glEnable(GL_DEPTH_TEST);
      glDepthFunc(GL_LESS);
      m_persp(p, 0.9f, aspect, 1, 20);
      m_ident(mv);
      m_trans(mv, 0, 0, -3.6f);
      m_rot(mv, 0.9f + 0.5f * sinf(ft * 0.5f), 1, 0, 0);
      m_rot(mv, ft * 0.8f, 0, 1, 0);
      m_mul(m, p, mv);
      m_flip(m);
      glUseProgram(s->p_face);
      glUniformMatrix4fv(glGetUniformLocation(s->p_face, "u_mvp"), 1, GL_FALSE, m);
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_cyl);
      sc_attr(0, 3, 5, 0);
      sc_attr(2, 2, 5, 3);
      glDrawArrays(GL_TRIANGLE_STRIP, 0, s->n_cyl);
      glDisable(GL_DEPTH_TEST);
   }
   /* 7: 60 quads from a 1920-byte uniform array */
   {
      float aspect = sc_begin(s, 6, 0.06f, 0.09f, 0.08f);
      static float inst[120 * 4];
      for (int i = 0; i < SC_QUADS; ++i) {
         float a = i * 2.39996f + ft * 0.4f, r = 0.12f + 0.8f * sqrtf((i + 0.5f) / SC_QUADS);
         float *o = inst + 8 * i;
         o[0] = r * cosf(a) * 0.95f;
         o[1] = r * sinf(a) * 0.95f;
         o[2] = 0.035f + 0.05f * (0.5f + 0.5f * sinf(ft * 2 + i));
         o[3] = ft * (1 + (i % 5)) * 0.4f;
         o[4] = 0.5f + 0.5f * sinf(i * 0.3f);
         o[5] = 0.5f + 0.5f * sinf(i * 0.3f + 2.1f);
         o[6] = 0.5f + 0.5f * sinf(i * 0.3f + 4.2f);
         o[7] = 1;
      }
      glUseProgram(s->p_inst);
      glUniform4fv(glGetUniformLocation(s->p_inst, "u_inst"), 120, inst);
      glUniform1f(glGetUniformLocation(s->p_inst, "u_aspect"), aspect);
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_inst);
      sc_attr(0, 2, 3, 0);
      sc_attr(4, 1, 3, 2);
      glDrawArrays(GL_TRIANGLES, 0, SC_QUADS * 6);
   }
   /* 8: the Julia set, its constant walking a circle */
   {
      float aspect = sc_begin(s, 7, 0, 0, 0);
      glUseProgram(s->p_julia);
      glUniform1f(glGetUniformLocation(s->p_julia, "u_aspect"), aspect);
      glUniform2f(glGetUniformLocation(s->p_julia, "u_c"), 0.7885f * cosf(ft * 0.25f),
                  0.7885f * sinf(ft * 0.25f));
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_quad);
      sc_attr(0, 3, 5, 0);
      sc_attr(2, 2, 5, 3);
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
   }
   /* 9: intersecting planes shaded by gl_FragCoord.z */
   {
      float aspect = sc_begin(s, 8, 0.1f, 0.1f, 0.1f);
      glEnable(GL_DEPTH_TEST);
      glDepthFunc(GL_LESS);
      m_persp(p, 0.9f, aspect, 1, 20);
      m_ident(mv);
      m_trans(mv, 0, 0, -3.4f);
      m_rot(mv, ft * 0.45f, 0.4f, 1, 0.2f);
      m_rot(mv, ft * 0.3f, 1, 0, 0);
      m_mul(m, p, mv);
      m_flip(m);
      glUseProgram(s->p_depth);
      glUniformMatrix4fv(glGetUniformLocation(s->p_depth, "u_mvp"), 1, GL_FALSE, m);
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_planes);
      sc_attr(0, 3, 7, 0);
      sc_attr(3, 4, 7, 3);
      glDrawArrays(GL_TRIANGLES, 0, 18);
      glDisable(GL_DEPTH_TEST);
   }
   /* 10: blend modes over scissored-clear bars */
   {
      float aspect = sc_begin(s, 9, 0.2f, 0.2f, 0.2f);
      int x, y, pw, ph;
      sc_panel(s, 9, &x, &y, &pw, &ph);
      for (int k = 0; k < 6; ++k) {
         int bx = x + (int)((k + 0.5f + 0.4f * sinf(ft + k)) * pw / 6) - pw / 24;
         glScissor(bx, y, pw / 12, ph);
         glClearColor(k & 1 ? 0.9f : 0.1f, k % 3 == 0 ? 0.9f : 0.2f, k & 2 ? 0.9f : 0.15f, 1);
         glClear(GL_COLOR_BUFFER_BIT);
      }
      glScissor(x, y, pw, ph);
      glUseProgram(s->p_disc);
      glUniform1f(glGetUniformLocation(s->p_disc, "u_aspect"), aspect);
      glUniform1f(glGetUniformLocation(s->p_disc, "u_r"), 0.55f);
      sc_attrs_off();
      glBindBuffer(GL_ARRAY_BUFFER, s->b_disc);
      sc_attr(0, 2, 2, 0);
      glEnable(GL_BLEND);
      static const struct { GLenum s, d; float c[4]; } modes[3] = {
         { GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, { 1, 0.2f, 0.2f, 0.75f } },
         { GL_SRC_ALPHA, GL_ONE, { 0.2f, 0.9f, 0.3f, 0.8f } },
         { GL_DST_COLOR, GL_ZERO, { 0.4f, 0.6f, 1, 1 } } };
      for (int k = 0; k < 3; ++k) {
         float a = ft * 0.7f + k * 2.0944f;
         glBlendFunc(modes[k].s, modes[k].d);
         glUniform2f(glGetUniformLocation(s->p_disc, "u_at"), 0.35f * cosf(a) / aspect * 1.6f,
                     -0.3f * sinf(a));
         glUniform4fv(glGetUniformLocation(s->p_disc, "u_col"), 1, modes[k].c);
         glDrawArrays(GL_TRIANGLE_FAN, 0, s->n_disc);
      }
      glDisable(GL_BLEND);
   }
   glDisable(GL_SCISSOR_TEST);
}

/* ---- perf: frame times of typical workloads (docs/MESA-G10.md "Performance") ---- */

/*
 * Each workload draws into a PW x PH RGBA8 texture (the panel's 1125x2436
 * by default) with a depth-stencil renderbuffer, one frame after another.
 * After three warm-up frames and glFinish, frames run until at least
 * PERF_SECONDS have passed (at least 5 frames), then glFinish: the wall
 * time per frame (CPU and GPU overlapping as an application's would) and
 * the thread's CPU time per frame. A hash of the target's pixels after the
 * last frame shows whether a change altered the image. The draw-call
 * workloads draw the same 4096 quads several ways (draws, instanced,
 * restart), so their hashes must agree.
 */
typedef void (GL_APIENTRY *perf_divisor_fn)(GLuint, GLuint);
typedef void (GL_APIENTRY *perf_draw_inst_fn)(GLenum, GLint, GLsizei, GLsizei);
typedef void (GL_APIENTRY *perf_blit_fn)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint,
                                         GLbitfield, GLenum);
typedef void (GL_APIENTRY *perf_rb_ms_fn)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);

static struct {
   int w, h;
   double seconds;
   GLuint fb, tex, zs;
   GLuint prog_tex, prog_col, prog_inst;
   GLint tex_rect, tex_col, col_rect, col_col;
   GLuint quad_vbo;   /* a unit quad as two triangles: pos.xy, uv */
   GLuint img;        /* a 256x256 RGBA8 texture, mipmapped */
   perf_divisor_fn divisor;
   perf_draw_inst_fn draw_inst;
   perf_blit_fn blit;
   perf_rb_ms_fn rb_ms;
} P;

static double perf_cpu_s(void)
{
   struct timespec ts;
   clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
   return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static GLuint perf_prog(const char *vs, const char *fs)
{
   GLuint p = glCreateProgram();
   GLint ok;
   glAttachShader(p, shader(GL_VERTEX_SHADER, vs));
   glAttachShader(p, shader(GL_FRAGMENT_SHADER, fs));
   glBindAttribLocation(p, 0, "a_pos");
   glBindAttribLocation(p, 1, "a_uv");
   glBindAttribLocation(p, 2, "a_inst");
   glBindAttribLocation(p, 3, "a_icol");
   glLinkProgram(p);
   glGetProgramiv(p, GL_LINK_STATUS, &ok);
   if (!ok)
      die("link (perf)");
   return p;
}

/* a texture of w x h RGBA8 with a pattern (mipmapped if asked) */
static GLuint perf_texture(int w, int h, int mip)
{
   unsigned char *px = malloc((size_t)w * h * 4);
   GLuint t;
   for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
         unsigned char *p = px + 4 * ((size_t)y * w + x);
         p[0] = x * 255 / (w - 1);
         p[1] = y * 255 / (h - 1);
         p[2] = ((x >> 4) ^ (y >> 4)) & 1 ? 255 : 40;
         p[3] = 255;
      }
   glGenTextures(1, &t);
   glBindTexture(GL_TEXTURE_2D, t);
   glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mip ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
   if (mip)
      glGenerateMipmap(GL_TEXTURE_2D);
   free(px);
   return t;
}

/* an RGBA8 texture of w x h as a framebuffer's colour buffer (zs: with a
 * depth-stencil renderbuffer) */
static GLuint perf_target(int w, int h, GLuint *tex, GLuint *zs)
{
   GLuint fb;
   glGenTextures(1, tex);
   glBindTexture(GL_TEXTURE_2D, *tex);
   glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
   glGenFramebuffers(1, &fb);
   glBindFramebuffer(GL_FRAMEBUFFER, fb);
   glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
   if (zs) {
      glGenRenderbuffers(1, zs);
      glBindRenderbuffer(GL_RENDERBUFFER, *zs);
      glRenderbufferStorage(GL_RENDERBUFFER, 0x88F0 /* DEPTH24_STENCIL8 */, w, h);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, *zs);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, *zs);
   }
   if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
      die("perf: incomplete framebuffer");
   return fb;
}

static void perf_bind_main(void)
{
   glBindFramebuffer(GL_FRAMEBUFFER, P.fb);
   glViewport(0, 0, P.w, P.h);
}

/* the unit quad's attributes (0: pos, 1: uv) */
static void perf_quad_attribs(void)
{
   glBindBuffer(GL_ARRAY_BUFFER, P.quad_vbo);
   glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
   glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
   glEnableVertexAttribArray(0);
   glEnableVertexAttribArray(1);
}

/* a textured quad at pixel rectangle (x, y, w, h) of the bound target
 * (tw, th its size) */
static void perf_tex_quad(GLuint tex, float x, float y, float w, float h, int tw, int th,
                          float a)
{
   glUseProgram(P.prog_tex);
   glActiveTexture(GL_TEXTURE0);
   glBindTexture(GL_TEXTURE_2D, tex);
   glUniform4f(P.tex_rect, 2 * x / tw - 1, 2 * y / th - 1, 2 * w / tw, 2 * h / th);
   glUniform4f(P.tex_col, 1, 1, 1, a);
   glDrawArrays(GL_TRIANGLES, 0, 6);
}

/* the 4096 quads (a 64 x 64 grid of 12-pixel squares, 16 apart, each its
 * own colour) the draw-call workloads draw */
#define PERF_NQ 4096
static void perf_quad_rect(int i, float r[4], float c[4])
{
   const int gx = i % 64, gy = i / 64;
   r[0] = 2 * (8.0f + gx * 16) / P.w - 1;
   r[1] = 2 * (8.0f + gy * 16 + (i & 7)) / P.h - 1;
   r[2] = 2 * 12.0f / P.w;
   r[3] = 2 * 12.0f / P.h;
   c[0] = (i * 37 % 256) / 255.0f;
   c[1] = (i * 101 % 256) / 255.0f;
   c[2] = (i * 211 % 256) / 255.0f;
   c[3] = 1;
}

struct perf_case {
   const char *name;
   const char *what;
   void (*setup)(void);
   void (*frame)(int i);
   void (*fini)(void);
};

/* clear: a pass per frame that only clears (the per-pass cost) */
static void perf_clear_frame(int i)
{
   perf_bind_main();
   glClearColor((i & 1) * 0.5f, 0.2f, 0.3f, 1);
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
   glFlush();
}

/* quads: 200 textured, blended 128x128 quads, a draw each (2D UI) */
static void perf_quads_frame(int i)
{
   perf_bind_main();
   glClearColor(0.1f, 0.1f, 0.1f, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   glEnable(GL_BLEND);
   glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
   perf_quad_attribs();
   for (int k = 0; k < 200; ++k)
      perf_tex_quad(P.img, (k * 97 + i * 3) % (P.w - 128), (k * 211) % (P.h - 128), 128, 128, P.w,
                    P.h, 0.75f);
   glDisable(GL_BLEND);
   glFlush();
}

/* draws: the 4096 quads, a draw and two uniforms each (per-draw CPU cost) */
static void perf_draws_frame(int i)
{
   (void)i;
   perf_bind_main();
   glClearColor(0, 0, 0, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   glUseProgram(P.prog_col);
   perf_quad_attribs();
   for (int k = 0; k < PERF_NQ; ++k) {
      float r[4], c[4];
      perf_quad_rect(k, r, c);
      glUniform4fv(P.col_rect, 1, r);
      glUniform4fv(P.col_col, 1, c);
      glDrawArrays(GL_TRIANGLES, 0, 6);
   }
   glFlush();
}

/* instanced: the same quads in one glDrawArraysInstanced (rectangle and
 * colour per instance) */
static GLuint perf_inst_vbo;
static void perf_inst_setup(void)
{
   float *d = malloc(PERF_NQ * 8 * sizeof(float));
   for (int k = 0; k < PERF_NQ; ++k)
      perf_quad_rect(k, d + 8 * k, d + 8 * k + 4);
   glGenBuffers(1, &perf_inst_vbo);
   glBindBuffer(GL_ARRAY_BUFFER, perf_inst_vbo);
   glBufferData(GL_ARRAY_BUFFER, PERF_NQ * 8 * sizeof(float), d, GL_STATIC_DRAW);
   free(d);
}
static void perf_inst_frame(int i)
{
   (void)i;
   perf_bind_main();
   glClearColor(0, 0, 0, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   glUseProgram(P.prog_inst);
   perf_quad_attribs();
   glBindBuffer(GL_ARRAY_BUFFER, perf_inst_vbo);
   glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 32, (void *)0);
   glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 32, (void *)16);
   glEnableVertexAttribArray(2);
   glEnableVertexAttribArray(3);
   P.divisor(2, 1);
   P.divisor(3, 1);
   P.draw_inst(GL_TRIANGLES, 0, 6, PERF_NQ);
   P.divisor(2, 0);
   P.divisor(3, 0);
   glDisableVertexAttribArray(2);
   glDisableVertexAttribArray(3);
   glFlush();
}
static void perf_inst_fini(void)
{
   glDeleteBuffers(1, &perf_inst_vbo);
}

/* restart: the same quads as triangle strips in one glDrawElements with
 * the fixed restart index (16-bit), position and colour per vertex */
static GLuint perf_rs_vbo, perf_rs_ibo;
static void perf_restart_setup(void)
{
   float *v = malloc(PERF_NQ * 4 * 8 * sizeof(float));
   unsigned short *ix = malloc(PERF_NQ * 5 * sizeof(unsigned short));
   static const float corner[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
   for (int k = 0; k < PERF_NQ; ++k) {
      float r[4], c[4];
      perf_quad_rect(k, r, c);
      for (int j = 0; j < 4; ++j) {
         float *p = v + 8 * (4 * k + j);
         p[0] = r[0] + corner[j][0] * r[2];
         p[1] = r[1] + corner[j][1] * r[3];
         p[2] = p[3] = 0;
         memcpy(p + 4, c, 16);
         ix[5 * k + j] = 4 * k + j;
      }
      ix[5 * k + 4] = 0xffff;
   }
   glGenBuffers(1, &perf_rs_vbo);
   glBindBuffer(GL_ARRAY_BUFFER, perf_rs_vbo);
   glBufferData(GL_ARRAY_BUFFER, PERF_NQ * 4 * 8 * sizeof(float), v, GL_STATIC_DRAW);
   glGenBuffers(1, &perf_rs_ibo);
   glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, perf_rs_ibo);
   glBufferData(GL_ELEMENT_ARRAY_BUFFER, PERF_NQ * 5 * sizeof(unsigned short), ix, GL_STATIC_DRAW);
   free(v);
   free(ix);
}
static void perf_restart_frame(int i)
{
   (void)i;
   perf_bind_main();
   glClearColor(0, 0, 0, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   glUseProgram(P.prog_inst);
   glBindBuffer(GL_ARRAY_BUFFER, perf_rs_vbo);
   glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 32, (void *)0);
   glEnableVertexAttribArray(0);
   glDisableVertexAttribArray(1);
   glVertexAttrib2f(1, 0, 0);
   glDisableVertexAttribArray(2);
   glVertexAttrib4f(2, 0, 0, 1, 1); /* rectangle: identity */
   glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 32, (void *)16);
   glEnableVertexAttribArray(3);
   glEnable(0x8D69 /* PRIMITIVE_RESTART_FIXED_INDEX */);
   glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, perf_rs_ibo);
   glDrawElements(GL_TRIANGLE_STRIP, PERF_NQ * 5 - 1, GL_UNSIGNED_SHORT, 0);
   glDisable(0x8D69);
   glDisableVertexAttribArray(3);
   glFlush();
}
static void perf_restart_fini(void)
{
   glDeleteBuffers(1, &perf_rs_vbo);
   glDeleteBuffers(1, &perf_rs_ibo);
}

/* verts: 600K small triangles (1.8M vertices) in one draw, depth tested
 * (vertex throughput, past the 256K-vertex pass budget) */
#define PERF_VT 600000
static GLuint perf_vt_vbo;
static void perf_verts_setup(void)
{
   float *v = malloc((size_t)PERF_VT * 3 * 2 * sizeof(float));
   const int cols = 500;
   for (int t = 0; t < PERF_VT; ++t) {
      const float x = -1 + 2.0f * (t % cols) / cols, y = -1 + 2.0f * (t / cols % 1200) / 1200;
      const float dx = 2.0f / cols, dy = 2.0f / 1200;
      float *p = v + 6 * t;
      p[0] = x; p[1] = y;
      p[2] = x + dx; p[3] = y;
      p[4] = x; p[5] = y + dy;
   }
   glGenBuffers(1, &perf_vt_vbo);
   glBindBuffer(GL_ARRAY_BUFFER, perf_vt_vbo);
   glBufferData(GL_ARRAY_BUFFER, (size_t)PERF_VT * 6 * sizeof(float), v, GL_STATIC_DRAW);
   free(v);
}
static void perf_verts_frame(int i)
{
   (void)i;
   perf_bind_main();
   glClearColor(0, 0, 0, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   glUseProgram(P.prog_col);
   glBindBuffer(GL_ARRAY_BUFFER, perf_vt_vbo);
   glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
   glEnableVertexAttribArray(0);
   glDisableVertexAttribArray(1);
   glUniform4f(P.col_rect, 0, 0, 1, 1);
   glUniform4f(P.col_col, 0.3f, 0.8f, 0.4f, 1);
   glDrawArrays(GL_TRIANGLES, 0, PERF_VT * 3);
   glFlush();
}
static void perf_verts_fini(void)
{
   glDeleteBuffers(1, &perf_vt_vbo);
}

/* fill: 8 full-screen textured, blended quads (fragment rate) */
static void perf_fill_frame(int i)
{
   (void)i;
   perf_bind_main();
   glClearColor(0, 0, 0, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   glEnable(GL_BLEND);
   glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
   perf_quad_attribs();
   for (int k = 0; k < 8; ++k)
      perf_tex_quad(P.img, 0, 0, P.w, P.h, P.w, P.h, 0.5f);
   glDisable(GL_BLEND);
   glFlush();
}

/* upload: a 1024x1024 RGBA8 glTexSubImage2D per frame, then drawn */
static GLuint perf_up_tex;
static unsigned char *perf_up_px;
static void perf_upload_setup(void)
{
   perf_up_tex = perf_texture(1024, 1024, 0);
   perf_up_px = malloc(1024 * 1024 * 4);
   for (int k = 0; k < 1024 * 1024 * 4; ++k)
      perf_up_px[k] = (k * 7) >> 3;
}
static void perf_upload_frame(int i)
{
   perf_up_px[i % (1024 * 1024 * 4)] ^= 0xff;
   glBindTexture(GL_TEXTURE_2D, perf_up_tex);
   glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1024, 1024, GL_RGBA, GL_UNSIGNED_BYTE, perf_up_px);
   perf_bind_main();
   glClearColor(0, 0, 0, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   perf_quad_attribs();
   perf_tex_quad(perf_up_tex, 0, 0, 1024, 1024, P.w, P.h, 1);
   glFlush();
}
static void perf_upload_fini(void)
{
   glDeleteTextures(1, &perf_up_tex);
   free(perf_up_px);
}

/* a 1024x1024 render target drawn into each frame (the source of the copy
 * workloads): 16 textured quads */
static GLuint perf_src_fb, perf_src_tex, perf_dst_fb, perf_dst_tex;
static void perf_src_draw(int i)
{
   glBindFramebuffer(GL_FRAMEBUFFER, perf_src_fb);
   glViewport(0, 0, 1024, 1024);
   glClearColor(0.2f, 0.1f, (i & 3) * 0.25f, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   perf_quad_attribs();
   for (int k = 0; k < 16; ++k)
      perf_tex_quad(P.img, (k % 4) * 256, (k / 4) * 256, 200, 200, 1024, 1024, 1);
}
static void perf_copy_setup(void)
{
   perf_src_fb = perf_target(1024, 1024, &perf_src_tex, NULL);
   perf_dst_fb = perf_target(1024, 1024, &perf_dst_tex, NULL);
}
static void perf_copy_fini(void)
{
   glDeleteFramebuffers(1, &perf_src_fb);
   glDeleteFramebuffers(1, &perf_dst_fb);
   glDeleteTextures(1, &perf_src_tex);
   glDeleteTextures(1, &perf_dst_tex);
}
/* the copy's result drawn onto the main target */
static void perf_show(GLuint tex)
{
   perf_bind_main();
   glClearColor(0, 0, 0, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   perf_quad_attribs();
   perf_tex_quad(tex, 0, 0, 1024, 1024, P.w, P.h, 1);
   glFlush();
}

/* blit: glBlitFramebuffer of the 1024x1024 source, scaled by 0.75 with
 * GL_LINEAR, into the destination */
static void perf_blit_frame(int i)
{
   perf_src_draw(i);
   glBindFramebuffer(0x8CA8 /* READ */, perf_src_fb);
   glBindFramebuffer(0x8CA9 /* DRAW */, perf_dst_fb);
   P.blit(0, 0, 1024, 1024, 0, 0, 768, 768, GL_COLOR_BUFFER_BIT, GL_LINEAR);
   perf_show(perf_dst_tex);
}

/* copytex: glCopyTexSubImage2D of the whole source into a texture */
static void perf_copytex_frame(int i)
{
   perf_src_draw(i);
   glBindTexture(GL_TEXTURE_2D, perf_dst_tex);
   glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, 1024, 1024);
   perf_show(perf_dst_tex);
}

/* mipmap: glGenerateMipmap of the rendered source, drawn minified */
static void perf_mipmap_frame(int i)
{
   perf_src_draw(i);
   glBindTexture(GL_TEXTURE_2D, perf_src_tex);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
   glGenerateMipmap(GL_TEXTURE_2D);
   perf_bind_main();
   glClearColor(0, 0, 0, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   perf_quad_attribs();
   perf_tex_quad(perf_src_tex, 0, 0, 100, 100, P.w, P.h, 1);
   glFlush();
   glBindTexture(GL_TEXTURE_2D, perf_src_tex);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
}

/* msaa: a 4-sample colour and depth-stencil target of the main size, two
 * passes per frame (100 quads, glFlush, 100 quads), then resolved into the
 * main target by glBlitFramebuffer */
static GLuint perf_ms_fb, perf_ms_rb[2];
static void perf_msaa_setup(void)
{
   glGenFramebuffers(1, &perf_ms_fb);
   glGenRenderbuffers(2, perf_ms_rb);
   glBindRenderbuffer(GL_RENDERBUFFER, perf_ms_rb[0]);
   P.rb_ms(GL_RENDERBUFFER, 4, 0x8058 /* RGBA8 */, P.w, P.h);
   glBindRenderbuffer(GL_RENDERBUFFER, perf_ms_rb[1]);
   P.rb_ms(GL_RENDERBUFFER, 4, 0x88F0 /* DEPTH24_STENCIL8 */, P.w, P.h);
   glBindFramebuffer(GL_FRAMEBUFFER, perf_ms_fb);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, perf_ms_rb[0]);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, perf_ms_rb[1]);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, perf_ms_rb[1]);
   if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
      die("perf: incomplete multisampled framebuffer");
}
static void perf_msaa_frame(int i)
{
   glBindFramebuffer(GL_FRAMEBUFFER, perf_ms_fb);
   glViewport(0, 0, P.w, P.h);
   glClearColor(0.1f, 0.1f, 0.1f, 1);
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
   glEnable(GL_BLEND);
   glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
   perf_quad_attribs();
   for (int pass = 0; pass < 2; ++pass) {
      for (int k = 0; k < 100; ++k)
         perf_tex_quad(P.img, (k * 97 + pass * 50 + i) % (P.w - 128) + 0.37f,
                       (k * 211 + pass * 30) % (P.h - 128) + 0.61f, 127.3f, 101.7f, P.w, P.h,
                       0.75f);
      glFlush();
   }
   glDisable(GL_BLEND);
   glBindFramebuffer(0x8CA8, perf_ms_fb);
   glBindFramebuffer(0x8CA9, P.fb);
   P.blit(0, 0, P.w, P.h, 0, 0, P.w, P.h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
   glFlush();
}
static void perf_msaa_fini(void)
{
   glDeleteFramebuffers(1, &perf_ms_fb);
   glDeleteRenderbuffers(2, perf_ms_rb);
}

/* passes: 20 passes per frame (a few quads, glFlush), each loading the
 * last one's pixels and depth (applications that read back or switch
 * targets often) */
static void perf_passes_frame(int i)
{
   perf_bind_main();
   glClearColor(0, 0, 0, 1);
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
   perf_quad_attribs();
   for (int p = 0; p < 20; ++p) {
      for (int k = 0; k < 4; ++k)
         perf_tex_quad(P.img, (p * 50 + k * 13 + i) % (P.w - 128), (p * 113 + k * 7) % (P.h - 128),
                       128, 128, P.w, P.h, 1);
      glFlush();
   }
}

/* zsdiscard: quads, then glInvalidateFramebuffer of depth and stencil (as
 * applications, and EGL's swap for a window's ancillary buffers, do): the
 * pass need not store them, nor the next load them */
typedef void (GL_APIENTRY *perf_invalidate_fn)(GLenum, GLsizei, const GLenum *);
static void perf_zsdiscard_frame(int i)
{
   static perf_invalidate_fn inv;
   const GLenum att[] = { 0x821A /* DEPTH_STENCIL_ATTACHMENT */ };
   if (!inv)
      inv = (perf_invalidate_fn)eglGetProcAddress("glInvalidateFramebuffer");
   perf_bind_main();
   glClearColor(0.1f, 0.1f, 0.1f, 1);
   glClear(GL_COLOR_BUFFER_BIT);
   glEnable(GL_DEPTH_TEST);
   perf_quad_attribs();
   for (int k = 0; k < 50; ++k)
      perf_tex_quad(P.img, (k * 97 + i * 3) % (P.w - 128), (k * 211) % (P.h - 128), 128, 128, P.w,
                    P.h, 1);
   glDisable(GL_DEPTH_TEST);
   inv(GL_FRAMEBUFFER, 1, att);
   glFlush();
}

static const struct perf_case perf_cases[] = {
   { "clear", "a pass that only clears", NULL, perf_clear_frame, NULL },
   { "passes", "20 passes of 4 quads, each loading the last", NULL, perf_passes_frame, NULL },
   { "quads", "200 textured blended 128x128 quads, a draw each", NULL, perf_quads_frame, NULL },
   { "zsdiscard", "50 depth-tested quads, depth-stencil invalidated", NULL, perf_zsdiscard_frame,
     NULL },
   { "draws", "4096 small quads, a draw each", NULL, perf_draws_frame, NULL },
   { "instanced", "the 4096 quads, one instanced draw", perf_inst_setup, perf_inst_frame,
     perf_inst_fini },
   { "restart", "the 4096 quads, one strip draw with restart", perf_restart_setup,
     perf_restart_frame, perf_restart_fini },
   { "verts", "600K triangles in one draw", perf_verts_setup, perf_verts_frame, perf_verts_fini },
   { "fill", "8 full-screen textured blended quads", NULL, perf_fill_frame, NULL },
   { "upload", "1024x1024 RGBA8 glTexSubImage2D, drawn", perf_upload_setup, perf_upload_frame,
     perf_upload_fini },
   { "blit", "1024x1024 render, linear blit to 768x768", perf_copy_setup, perf_blit_frame,
     perf_copy_fini },
   { "copytex", "1024x1024 render, glCopyTexSubImage2D", perf_copy_setup, perf_copytex_frame,
     perf_copy_fini },
   { "mipmap", "1024x1024 render, glGenerateMipmap", perf_copy_setup, perf_mipmap_frame,
     perf_copy_fini },
   { "msaa", "4x MSAA, 2 passes of 100 quads, resolve blit", perf_msaa_setup, perf_msaa_frame,
     perf_msaa_fini },
};

static uint32_t perf_hash(void)
{
   unsigned char *px = malloc((size_t)P.w * P.h * 4);
   uint32_t h = 2166136261u;
   perf_bind_main();
   glReadPixels(0, 0, P.w, P.h, GL_RGBA, GL_UNSIGNED_BYTE, px);
   for (size_t k = 0; k < (size_t)P.w * P.h * 4; ++k)
      h = (h ^ px[k]) * 16777619u;
   free(px);
   return h;
}

/*
 * gles-test perf [NAME...]: every workload, or the named ones.
 * PERF_SIZE=WxH (default 1125x2436), PERF_SECONDS (default 2).
 */
static int perf_suite(int argc, char **argv)
{
   const char *size = getenv("PERF_SIZE");
   P.w = 1125;
   P.h = 2436;
   if (size && sscanf(size, "%dx%d", &P.w, &P.h) != 2)
      die("PERF_SIZE=WxH");
   P.seconds = getenv("PERF_SECONDS") ? atof(getenv("PERF_SECONDS")) : 2.0;
   P.divisor = (perf_divisor_fn)eglGetProcAddress("glVertexAttribDivisor");
   P.draw_inst = (perf_draw_inst_fn)eglGetProcAddress("glDrawArraysInstanced");
   P.blit = (perf_blit_fn)eglGetProcAddress("glBlitFramebuffer");
   P.rb_ms = (perf_rb_ms_fn)eglGetProcAddress("glRenderbufferStorageMultisample");
   if (!P.divisor || !P.draw_inst || !P.blit || !P.rb_ms)
      die("perf: OpenGL ES 3.0 entry points missing");

   P.fb = perf_target(P.w, P.h, &P.tex, &P.zs);
   P.prog_tex = perf_prog("attribute vec2 a_pos;\nattribute vec2 a_uv;\nuniform vec4 u_rect;\n"
                          "varying vec2 v_uv;\n"
                          "void main() { v_uv = a_uv; gl_Position = vec4(a_pos * u_rect.zw + "
                          "u_rect.xy, 0.0, 1.0); }\n",
                          "precision mediump float;\nuniform sampler2D u_tex;\nuniform vec4 u_col;\n"
                          "varying vec2 v_uv;\n"
                          "void main() { gl_FragColor = texture2D(u_tex, v_uv) * u_col; }\n");
   P.tex_rect = glGetUniformLocation(P.prog_tex, "u_rect");
   P.tex_col = glGetUniformLocation(P.prog_tex, "u_col");
   P.prog_col = perf_prog("attribute vec2 a_pos;\nuniform vec4 u_rect;\n"
                          "void main() { gl_Position = vec4(a_pos * u_rect.zw + u_rect.xy, 0.0, "
                          "1.0); }\n",
                          "precision mediump float;\nuniform vec4 u_col;\n"
                          "void main() { gl_FragColor = u_col; }\n");
   P.col_rect = glGetUniformLocation(P.prog_col, "u_rect");
   P.col_col = glGetUniformLocation(P.prog_col, "u_col");
   P.prog_inst = perf_prog("attribute vec2 a_pos;\nattribute vec2 a_uv;\nattribute vec4 a_inst;\n"
                           "attribute vec4 a_icol;\nvarying vec4 v_col;\n"
                           "void main() { v_col = a_icol + vec4(a_uv, 0.0, 0.0) * 0.0; gl_Position "
                           "= vec4(a_pos * a_inst.zw + a_inst.xy, 0.0, 1.0); }\n",
                           "precision mediump float;\nvarying vec4 v_col;\n"
                           "void main() { gl_FragColor = v_col; }\n");
   const float quad[] = { 0, 0, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 1, 1, 0, 1, 0, 1 };
   glGenBuffers(1, &P.quad_vbo);
   glBindBuffer(GL_ARRAY_BUFFER, P.quad_vbo);
   glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
   P.img = perf_texture(256, 256, 1);
   glUseProgram(P.prog_tex);
   glUniform1i(glGetUniformLocation(P.prog_tex, "u_tex"), 0);

   printf("perf: %dx%d target, at least %.1f s per workload\n", P.w, P.h, P.seconds);
   int status = 0;
   for (unsigned c = 0; c < sizeof(perf_cases) / sizeof(perf_cases[0]); ++c) {
      const struct perf_case *pc = &perf_cases[c];
      int want = argc == 0;
      for (int a = 0; a < argc; ++a)
         want |= !strcmp(argv[a], pc->name);
      if (!want)
         continue;
      if (pc->setup)
         pc->setup();
      for (int k = 0; k < 3; ++k)
         pc->frame(k);
      glFinish();
      int frames = 0;
      const double t0 = now_s(), c0 = perf_cpu_s();
      double t1;
      do {
         pc->frame(3 + frames++);
         t1 = now_s();
      } while (t1 - t0 < P.seconds || frames < 5);
      glFinish();
      t1 = now_s();
      const double c1 = perf_cpu_s();
      const GLenum err = glGetError();
      const uint32_t h = perf_hash();
      printf("perf %-9s %8.2f ms/frame  cpu %8.2f ms/frame  %4d frames  hash %08x%s  (%s)\n",
             pc->name, (t1 - t0) * 1e3 / frames, (c1 - c0) * 1e3 / frames, frames, h,
             err ? "  GL ERROR" : "", pc->what);
      status |= err != 0;
      if (pc->fini)
         pc->fini();
   }
   return status;
}

/* one showcase frame into an offscreen RGBA8 buffer, read back in screen
 * order (row 0 at the top) */
static int showcase_shot(const char *out, double t, unsigned w, unsigned h)
{
   GLuint fbo, rb[2];
   struct showcase s;

   glGenFramebuffers(1, &fbo);
   glGenRenderbuffers(2, rb);
   glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
   glRenderbufferStorage(GL_RENDERBUFFER, 0x8058 /* GL_RGBA8_OES */, w, h);
   glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
   glRenderbufferStorage(GL_RENDERBUFFER, 0x88F0 /* GL_DEPTH24_STENCIL8_OES */, w, h);
   glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
   if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
      die("showcase-shot: framebuffer incomplete");
   showcase_setup(&s, w, h);
   showcase_draw(&s, t, fbo);
   /* SC_FRAMES=n: n more frames, timed (the GPU's cost per frame) */
   if (getenv("SC_FRAMES")) {
      int n = atoi(getenv("SC_FRAMES"));
      glFinish();
      double t0 = now_s();
      for (int i = 0; i < n; ++i)
         showcase_draw(&s, t + i / 60.0, fbo);
      glFinish();
      double dt = now_s() - t0;
      printf("gles-test showcase-shot: %d frames in %.2f s: %.1f ms per frame (%.0f frames/s)\n",
             n, dt, 1000 * dt / n, n / dt);
   }
   unsigned char *px = malloc((size_t)w * h * 4);
   glBindFramebuffer(GL_FRAMEBUFFER, fbo);
   glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
   FILE *f = fopen(out, "wb");
   if (!f)
      die("showcase-shot: output");
   fwrite(px, 1, (size_t)w * h * 4, f);
   free(px);
   fclose(f);
   printf("gles-test showcase-shot: %ux%u at t = %.2f, GL error %#x\n", w, h, t, glGetError());
   return 0;
}

static int show(EGLDisplay dpy, double seconds, const char *card_path, int demo)
{
   int card = open(card_path, O_RDWR | O_CLOEXEC);
   uint32_t crtcs[4], conns[4];
   struct drm_mode_modeinfo modes[8];
   struct drm_mode_card_res res = {0};
   struct drm_mode_get_connector conn = {0};

   if (card < 0 || kms(card, DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_crtcs ||
       !res.count_connectors || res.count_crtcs > 4 || res.count_connectors > 4)
      die("no KMS display");
   res.count_fbs = res.count_encoders = 0;
   res.crtc_id_ptr = (uintptr_t)crtcs;
   res.connector_id_ptr = (uintptr_t)conns;
   kms(card, DRM_IOCTL_MODE_GETRESOURCES, &res);
   conn.connector_id = conns[0];
   kms(card, DRM_IOCTL_MODE_GETCONNECTOR, &conn);
   if (!conn.count_modes)
      die("no display mode");
   conn.count_modes = conn.count_modes > 8 ? 8 : conn.count_modes;
   conn.count_props = conn.count_encoders = 0;
   conn.modes_ptr = (uintptr_t)modes;
   kms(card, DRM_IOCTL_MODE_GETCONNECTOR, &conn);
   unsigned w = modes[0].hdisplay, h = modes[0].vdisplay;

   PFNEGLCREATEIMAGEKHRPROC create_image =
      (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
   PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC rb_storage =
      (PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC)eglGetProcAddress(
         "glEGLImageTargetRenderbufferStorageOES");
   if (!create_image || !rb_storage ||
       !strstr(eglQueryString(dpy, EGL_EXTENSIONS), "EGL_EXT_image_dma_buf_import"))
      die("no EGL_EXT_image_dma_buf_import / GL_OES_EGL_image");

   GLuint fbo[2], rbo[2];
   uint32_t fb[2];
   glGenFramebuffers(2, fbo);
   glGenRenderbuffers(2, rbo);
   for (int i = 0; i < 2; ++i) {
      struct drm_mode_create_dumb c = { .height = h, .width = w, .bpp = 32 };
      struct drm_mode_fb_cmd2 f = { .width = w, .height = h, .pixel_format = DRM_FORMAT_XRGB8888 };
      struct drm_prime_handle ex = { .flags = DRM_CLOEXEC | DRM_RDWR };
      if (kms(card, DRM_IOCTL_MODE_CREATE_DUMB, &c))
         die("CREATE_DUMB");
      f.handles[0] = ex.handle = c.handle;
      f.pitches[0] = c.pitch;
      if (kms(card, DRM_IOCTL_MODE_ADDFB2, &f) || kms(card, DRM_IOCTL_PRIME_HANDLE_TO_FD, &ex))
         die("ADDFB2 / PRIME export");
      fb[i] = f.fb_id;
      const EGLint ia[] = {
         EGL_WIDTH, (EGLint)w, EGL_HEIGHT, (EGLint)h,
         EGL_LINUX_DRM_FOURCC_EXT, DRM_FORMAT_XRGB8888,
         EGL_DMA_BUF_PLANE0_FD_EXT, ex.fd, EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0,
         EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)c.pitch, EGL_NONE,
      };
      EGLImageKHR img = create_image(dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, ia);
      close(ex.fd);
      if (img == EGL_NO_IMAGE_KHR)
         die("eglCreateImageKHR (dma-buf)");
      glBindRenderbuffer(GL_RENDERBUFFER, rbo[i]);
      rb_storage(GL_RENDERBUFFER, img);
      glBindFramebuffer(GL_FRAMEBUFFER, fbo[i]);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rbo[i]);
      if (demo) {
         GLuint drb;
         glGenRenderbuffers(1, &drb);
         glBindRenderbuffer(GL_RENDERBUFFER, drb);
         glRenderbufferStorage(GL_RENDERBUFFER,
                               demo == 2 ? 0x88F0 /* GL_DEPTH24_STENCIL8_OES */ : GL_DEPTH_COMPONENT16,
                               w, h);
         glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, drb);
         if (demo == 2)
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, drb);
      }
      if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
         die("the display buffer's framebuffer is incomplete");
   }

   struct demo dm;
   struct showcase sc;
   if (demo == 1)
      demo_setup(&dm);
   if (demo == 2)
      showcase_setup(&sc, w, h);
   GLuint prog = glCreateProgram();
   glAttachShader(prog, shader(GL_VERTEX_SHADER,
                               "uniform mat4 u_mvp;\n"
                               "attribute vec3 a_pos;\n"
                               "attribute vec4 a_col;\n"
                               "varying vec4 v_col;\n"
                               "void main() { gl_Position = u_mvp * vec4(a_pos, 1.0); v_col = a_col; }\n"));
   glAttachShader(prog, shader(GL_FRAGMENT_SHADER,
                               "precision mediump float;\n"
                               "varying vec4 v_col;\n"
                               "void main() { gl_FragColor = v_col; }\n"));
   glBindAttribLocation(prog, 0, "a_pos");
   glBindAttribLocation(prog, 1, "a_col");
   glLinkProgram(prog);
   GLint ok;
   glGetProgramiv(prog, GL_LINK_STATUS, &ok);
   if (!ok)
      die("link");
   glUseProgram(prog);
   GLint u_mvp = glGetUniformLocation(prog, "u_mvp");
   static float verts[36 * 7];
   cube_verts(verts);
   GLuint vbo;
   glGenBuffers(1, &vbo);
   glBindBuffer(GL_ARRAY_BUFFER, vbo);
   glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
   glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void *)0);
   glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 28, (void *)12);
   glEnableVertexAttribArray(0);
   glEnableVertexAttribArray(1);
   glEnable(GL_CULL_FACE);
   glCullFace(GL_BACK);
   glFrontFace(GL_CW);        /* the y flip mirrors the winding */
   glViewport(0, 0, w, h);
   printf("gles-test %s: %ux%u, %s into the display's buffers through EGL images\n",
          demo == 2 ? "showcase" : demo ? "demo" : "show", w, h,
          demo == 2 ? "ten feature panels" : demo ? "two depth-tested cubes and a blended band"
                                                  : "a GLSL cube");

   double t0 = now_s(), gl = 0;
   unsigned frames = 0;
   for (unsigned i = 0;; ++i) {
      int back = i & 1;
      float m[16];

      glBindFramebuffer(GL_FRAMEBUFFER, fbo[back]);
      double g0 = now_s();
      if (demo == 2) {
         showcase_draw(&sc, now_s() - t0, fbo[back]);
      } else if (demo) {
         demo_draw(&dm, i * M_PI / 180.0, w, h);
      } else {
         cube_mvp(i * M_PI / 180.0, w, h, m);
         glUniformMatrix4fv(u_mvp, 1, GL_FALSE, m);
         glClearColor(0.45f, 0.1f, 0.35f, 1.0f);   /* plum: unlike the gallium demos' blue */
         glClear(GL_COLOR_BUFFER_BIT);
         glDrawArrays(GL_TRIANGLES, 0, 36);
      }
      glFinish();
      gl += now_s() - g0;
      if (i == 0) {
         struct drm_mode_crtc c = {
            .set_connectors_ptr = (uintptr_t)&conns[0], .count_connectors = 1,
            .crtc_id = crtcs[0], .fb_id = fb[back], .mode_valid = 1, .mode = modes[0],
         };
         if (kms(card, DRM_IOCTL_MODE_SETCRTC, &c))
            die("SETCRTC");
         t0 = now_s();
         gl = 0;
         continue;
      }
      struct drm_mode_crtc_page_flip pf = {
         .crtc_id = crtcs[0], .fb_id = fb[back], .flags = DRM_MODE_PAGE_FLIP_EVENT,
      };
      if (kms(card, DRM_IOCTL_MODE_PAGE_FLIP, &pf))
         die("PAGE_FLIP");
      struct drm_event_vblank ev;
      while (read(card, &ev, sizeof(ev)) > 0 && ev.base.type != DRM_EVENT_FLIP_COMPLETE)
         ;
      frames++;
      if (now_s() - t0 >= seconds)
         break;
   }
   double secs = now_s() - t0;
   printf("gles-test show: %u frames in %.1f s: %.1f frames/s, %.2f ms per frame in GL\n", frames,
          secs, frames / secs, 1000 * gl / (frames + 1));
   return 0;
}

int main(int argc, char **argv)
{
   struct sigaction sa = { .sa_sigaction = crashed, .sa_flags = SA_SIGINFO };
   sigaction(SIGSEGV, &sa, NULL);
   sigaction(SIGBUS, &sa, NULL);
   setvbuf(stdout, NULL, _IONBF, 0);
   int tri = argc > 1 && !strcmp(argv[1], "tri");
   int demo = argc > 2 && !strcmp(argv[1], "demo") ? 1
              : argc > 2 && !strcmp(argv[1], "showcase") ? 2 : 0;
   int showing = argc > 2 && (!strcmp(argv[1], "show") || demo);
   int scshot = argc > 2 && !strcmp(argv[1], "showcase-shot");
   int suiting = !strcmp(argc > 1 ? argv[1] : "", "suite");
   int shot = argc > 2 && !strcmp(argv[1], "demo-shot");
   int lcheck = argc > 1 && !strcmp(argv[1], "load-check");
   int texing = argc > 1 && !strcmp(argv[1], "tex");
   int tiling = argc > 1 && !strcmp(argv[1], "tilecheck");
   int priming = argc > 1 && !strcmp(argv[1], "prim");
   int scissoring = argc > 1 && !strcmp(argv[1], "scissor");
   int offsetting = argc > 1 && !strcmp(argv[1], "offset");
   int uniforming = argc > 1 && !strcmp(argv[1], "uniforms");
   int builtining = argc > 1 && !strcmp(argv[1], "builtins");
   int pointing = argc > 1 && !strcmp(argv[1], "points");
   int limiting = argc > 1 && !strcmp(argv[1], "limits");
   int querying = argc > 1 && !strcmp(argv[1], "queries");
   int rtformatting = argc > 1 && !strcmp(argv[1], "rtformats");
   int msaazs = argc > 1 && !strcmp(argv[1], "msaazs");
   int msrtt = argc > 1 && !strcmp(argv[1], "msrtt");
   int msstencil = argc > 1 && !strcmp(argv[1], "msstencil");
   int mswedge = argc > 1 && !strcmp(argv[1], "mswedge");
   int msspos = argc > 1 && !strcmp(argv[1], "msspos");
   int cubing = argc > 3 && !strcmp(argv[1], "cube");
   int perfing = argc > 1 && !strcmp(argv[1], "perf");
   const char *out = !showing && argc > (tri ? 3 : 2) ? argv[tri ? 3 : 2] : NULL;

   if (argc < 2 || (!tri && !showing && !suiting && !shot && !lcheck && !texing && !tiling && !priming &&
                    !scissoring && !offsetting && !uniforming && !scshot &&
                    !builtining && !pointing && !limiting && !cubing && !querying && !rtformatting && !msaazs && !msrtt && !msstencil && !mswedge && !msspos && !perfing &&
                    strcmp(argv[1], "clear")) ||
       (tri && argc < 3)) {
      fprintf(stderr, "usage: gles-test clear [OUT] | tri VERTS.f32 [OUT] | show SECONDS [card] | "
                      "demo SECONDS [card] | demo-shot OUT [T] | suite [OUT] | tex | prim | scissor | offset | uniforms | builtins | points | limits | queries | rtformats | tilecheck | "
                      "msaazs | msrtt | msstencil | mswedge | msspos | load-check [FRAMES] | cube SIZE nearest|linear|trilinear [OPTS] [map] | showcase SECONDS [card] | showcase-shot OUT [T W H] | perf [NAME...]\n");
      return 1;
   }

   PFNEGLGETPLATFORMDISPLAYEXTPROC get_display =
      (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
   EGLDisplay dpy = get_display ? get_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL)
                                : EGL_NO_DISPLAY;
   EGLint major = 0, minor = 0, n;
   if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &major, &minor))
      die("no EGL display");
   printf("EGL %d.%d, vendor %s, %s\n", major, minor, eglQueryString(dpy, EGL_VENDOR),
          eglQueryString(dpy, EGL_VERSION));

   const EGLint cattr[] = {
      EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
      EGL_DEPTH_SIZE, 16, EGL_STENCIL_SIZE, 8,
      EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE,
   };
   EGLConfig cfg;
   if (!eglChooseConfig(dpy, cattr, &cfg, 1, &n) || !n)
      die("no pbuffer config for GLES2");
   if (!eglBindAPI(EGL_OPENGL_ES_API))
      die("eglBindAPI");
   const EGLint xattr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
   EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xattr);
   if (ctx == EGL_NO_CONTEXT)
      die("no GLES2 context");
   const EGLint sattr[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
   EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, sattr);
   if (surf == EGL_NO_SURFACE)
      die("no pbuffer");
   if (!eglMakeCurrent(dpy, surf, surf, ctx))
      die("eglMakeCurrent");
   printf("GL_VENDOR %s\nGL_RENDERER %s\nGL_VERSION %s\nGL_SHADING_LANGUAGE_VERSION %s\n",
          glGetString(GL_VENDOR), glGetString(GL_RENDERER), glGetString(GL_VERSION),
          glGetString(GL_SHADING_LANGUAGE_VERSION));

   if (showing)
      return show(dpy, atof(argv[2]), argc > 3 ? argv[3] : "/dev/dri/card1", demo);
   if (scshot)
      return showcase_shot(argv[2], argc > 3 ? atof(argv[3]) : 2.0, argc > 4 ? atoi(argv[4]) : 1125,
                           argc > 5 ? atoi(argv[5]) : 2436);
   if (shot)
      return demo_shot(argv[2], argc > 3 ? atof(argv[3]) : 0.8, argc > 4 ? atoi(argv[4]) : 360,
                       argc > 5 ? atoi(argv[5]) : 780);
   if (lcheck)
      return load_check(argc > 2 ? atoi(argv[2]) : 8, argc > 3 ? atoi(argv[3]) : 64,
                        argc > 4 ? atoi(argv[4]) : 64);
   if (texing)
      return tex_suite();
   if (tiling)
      return tile_check();
   if (priming)
      return prim_suite();
   if (scissoring)
      return scissor_suite();
   if (offsetting)
      return offset_suite();
   if (uniforming)
      return uniform_suite();
   if (builtining)
      return builtin_suite();
   if (pointing)
      return point_suite();
   if (limiting)
      return limits_check(dpy);
   if (querying)
      return query_suite();
   if (rtformatting)
      return rtformat_suite();
   if (msaazs)
      return msaa_zs_layout();
   if (msrtt)
      return msrtt_check();
   if (msstencil)
      return msstencil_check();
   if (mswedge)
      return mswedge_check();
   if (msspos)
      return msspos_check();
   if (perfing)
      return perf_suite(argc - 2, argv + 2);
   if (cubing)
      return cube_check(atoi(argv[2]), argv[3], argc > 4 && strstr(argv[4], "highp") != NULL,
                        argc > 4 && strstr(argv[4], "computed") != NULL,
                        argc > 4 && strstr(argv[argc - 1], "map") != NULL);
   if (suiting) {
      glViewport(0, 0, W, H);
      return suite(argc > 2 ? argv[2] : NULL);
   }
   glViewport(0, 0, W, H);
   if (!tri) {
      glClearColor(0.2f, 0.4f, 0.8f, 1.0f);
      glClear(GL_COLOR_BUFFER_BIT);
   } else {
      FILE *f = fopen(argv[2], "rb");
      static float v[4096];
      size_t nv = f ? fread(v, sizeof(float), 4096, f) : 0;
      if (f)
         fclose(f);
      if (!nv)
         die("no vertices");
      GLuint prog = glCreateProgram();
      glAttachShader(prog, shader(GL_VERTEX_SHADER,
                                  "attribute vec2 a_pos;\n"
                                  "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n"));
      glAttachShader(prog, shader(GL_FRAGMENT_SHADER,
                                  "precision mediump float;\n"
                                  "void main() { gl_FragColor = vec4(1.0, 0.06, 0.94, 1.0); }\n"));
      glBindAttribLocation(prog, 0, "a_pos");
      glLinkProgram(prog);
      GLint ok;
      glGetProgramiv(prog, GL_LINK_STATUS, &ok);
      if (!ok)
         die("link");
      glUseProgram(prog);
      GLuint vbo;
      glGenBuffers(1, &vbo);
      glBindBuffer(GL_ARRAY_BUFFER, vbo);
      glBufferData(GL_ARRAY_BUFFER, nv * sizeof(float), v, GL_STATIC_DRAW);
      glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
      glEnableVertexAttribArray(0);
      glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
      glClear(GL_COLOR_BUFFER_BIT);
      fprintf(stderr, "gles-test: glDrawArrays(%zu vertices), GL error %#x before\n", nv / 2,
              glGetError());
      glDrawArrays(GL_TRIANGLES, 0, nv / 2);
      fprintf(stderr, "gles-test: drawn, GL error %#x\n", glGetError());
   }
   static unsigned char px[W * H * 4];
   glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
   GLenum err = glGetError();
   unsigned drawn = 0;
   for (int i = 0; i < W * H; ++i)
      drawn += memcmp(px + 4 * i, px, 4) != 0;
   printf("glReadPixels: GL error %#x, pixel (0,0) = %02x %02x %02x %02x, (32,32) = %02x %02x %02x %02x,"
          " %u pixels differ from (0,0)\n", err, px[0], px[1], px[2], px[3],
          px[4 * (32 * W + 32)], px[4 * (32 * W + 32) + 1], px[4 * (32 * W + 32) + 2],
          px[4 * (32 * W + 32) + 3], drawn);
   if (out) {
      FILE *f = fopen(out, "wb");
      fwrite(px, 1, sizeof(px), f);
      fclose(f);
   }
   eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
   eglTerminate(dpy);
   return 0;
}
