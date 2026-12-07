/*
 * LD_PRELOAD=crashtrace.so: on SIGABRT, SIGSEGV, SIGBUS, SIGILL or SIGFPE,
 * print the stack (pc, lr, then the frame-pointer chain) to stderr as "crashtrace: #N library+0xoffset" lines
 * (symbolize them on the Mac with llvm-symbolizer against the unstripped
 * libraries), then die of the signal as before.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <ucontext.h>

static void
print_pc(int n, uintptr_t pc)
{
   Dl_info di;

   if (dladdr((void *)pc, &di) && di.dli_fname) {
      const char *base = strrchr(di.dli_fname, '/');
      fprintf(stderr, "crashtrace: #%d %s+%#lx\n", n, base ? base + 1 : di.dli_fname,
              (unsigned long)(pc - (uintptr_t)di.dli_fbase));
   } else {
      fprintf(stderr, "crashtrace: #%d %#lx\n", n, (unsigned long)pc);
   }
}

/* the frame-pointer chain (x29) from the interrupted context: the signal
 * frame has no unwind information under musl */
static void
handler(int sig, siginfo_t *si, void *uc_)
{
   ucontext_t *uc = uc_;
   uintptr_t fp = uc->uc_mcontext.regs[29];
   int n = 0;

   (void)si;
   fprintf(stderr, "crashtrace: signal %d\n", sig);
   print_pc(n++, uc->uc_mcontext.pc);
   print_pc(n++, uc->uc_mcontext.regs[30] - 4);
   while (fp && !(fp & 7) && n < 64) {
      uintptr_t *f = (uintptr_t *)fp;
      if (!f[1])
         break;
      print_pc(n++, f[1] - 4);
      if (f[0] <= fp)
         break;
      fp = f[0];
   }
   fflush(stderr);
   signal(sig, SIG_DFL);
   raise(sig);
}

__attribute__((constructor)) static void
init(void)
{
   static const int sigs[] = { SIGABRT, SIGSEGV, SIGBUS, SIGILL, SIGFPE };
   for (unsigned i = 0; i < sizeof(sigs) / sizeof(sigs[0]); ++i)
      sigaction(sigs[i], &(struct sigaction){ .sa_sigaction = handler, .sa_flags = SA_SIGINFO },
                NULL);
}
