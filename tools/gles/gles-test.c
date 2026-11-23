// SPDX-License-Identifier: MIT
/*
 * gles-test: OpenGL ES 2.0 through Mesa on the phone's phase-1 Linux, with
 * x-droid's gallium driver for the A11 (docs/MESA-G10.md, stage 3).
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
 *   gles-test load-check [FRAMES] loading passes into two alternating
 *                                framebuffers, each frame checked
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
 * Built by scripts/host/build-gles-test.sh against Mesa's libEGL and
 * libGLESv2 (musl, dynamic).
 */

#include <signal.h>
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
      glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA4, w, h);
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
   glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA4, w, h);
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
         glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, w, h);
         glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, drb);
      }
      if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
         die("the display buffer's framebuffer is incomplete");
   }

   struct demo dm;
   if (demo)
      demo_setup(&dm);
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
          demo ? "demo" : "show", w, h,
          demo ? "two depth-tested cubes and a blended band" : "a GLSL cube");

   double t0 = now_s(), gl = 0;
   unsigned frames = 0;
   for (unsigned i = 0;; ++i) {
      int back = i & 1;
      float m[16];

      glBindFramebuffer(GL_FRAMEBUFFER, fbo[back]);
      double g0 = now_s();
      if (demo) {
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
   int tri = argc > 1 && !strcmp(argv[1], "tri");
   int demo = argc > 2 && !strcmp(argv[1], "demo");
   int showing = argc > 2 && (!strcmp(argv[1], "show") || demo);
   int suiting = !strcmp(argc > 1 ? argv[1] : "", "suite");
   int shot = argc > 2 && !strcmp(argv[1], "demo-shot");
   int lcheck = argc > 1 && !strcmp(argv[1], "load-check");
   const char *out = !showing && argc > (tri ? 3 : 2) ? argv[tri ? 3 : 2] : NULL;

   if (argc < 2 || (!tri && !showing && !suiting && !shot && !lcheck && strcmp(argv[1], "clear")) ||
       (tri && argc < 3)) {
      fprintf(stderr, "usage: gles-test clear [OUT] | tri VERTS.f32 [OUT] | show SECONDS [card] | "
                      "demo SECONDS [card] | demo-shot OUT [T] | suite [OUT]\n");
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
   if (shot)
      return demo_shot(argv[2], argc > 3 ? atof(argv[3]) : 0.8, argc > 4 ? atoi(argv[4]) : 360,
                       argc > 5 ? atoi(argv[5]) : 780);
   if (lcheck)
      return load_check(argc > 2 ? atoi(argv[2]) : 8, argc > 3 ? atoi(argv[3]) : 64,
                        argc > 4 ? atoi(argv[4]) : 64);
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
