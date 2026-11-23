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

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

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

int main(int argc, char **argv)
{
   struct sigaction sa = { .sa_sigaction = crashed, .sa_flags = SA_SIGINFO };
   sigaction(SIGSEGV, &sa, NULL);
   sigaction(SIGBUS, &sa, NULL);
   int tri = argc > 1 && !strcmp(argv[1], "tri");
   const char *out = argc > (tri ? 3 : 2) ? argv[tri ? 3 : 2] : NULL;

   if (argc < 2 || (!tri && strcmp(argv[1], "clear")) || (tri && argc < 3)) {
      fprintf(stderr, "usage: gles-test clear [OUT] | tri VERTS.f32 [OUT]\n");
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
