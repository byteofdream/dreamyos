/* Signal translation for the x86-64 port. Included by syscall.c.
 * The Linux kernel action used by musl differs from both XNU action layouts. */
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/syscall.h>

struct linux_action {
    uintptr_t handler;
    unsigned long flags, restorer, mask;
};
struct xnu_new_action {
    uintptr_t handler, trampoline;
    unsigned mask, flags;
};
struct xnu_old_action {
    uintptr_t handler;
    unsigned mask, flags;
};
_Static_assert(sizeof(struct linux_action) == 32, "musl kernel sigaction");
_Static_assert(sizeof(struct xnu_new_action) == 24, "XNU __user64_sigaction");
_Static_assert(sizeof(struct xnu_old_action) == 16, "XNU user64_sigaction");

enum {
    XSA_ONSTACK = 1, XSA_RESTART = 2, XSA_RESETHAND = 4, XSA_NOCLDSTOP = 8,
    XSA_NODEFER = 16, XSA_NOCLDWAIT = 32, XSA_SIGINFO = 64,
    XSA_VALIDATE_SIGRETURN = 0x400, XUC_TRAD = 1, XUC_FLAVOR = 30
};

static unsigned signal_mask_xnu(unsigned long set)
{
    unsigned mask = 0;
    for (int i = 1; i < 35; i++)
        if (xsignal[i] && (set & (1UL << (i-1)))) mask |= 1u << (xsignal[i]-1);
    return mask;
}

static unsigned long signal_mask_linux(unsigned mask)
{
    unsigned long set = 0;
    for (int i = 1; i < 35; i++)
        if (xsignal[i] && (mask & (1u << (xsignal[i]-1)))) set |= 1UL << (i-1);
    return set;
}

/* The SHM fault handler in libwayland needs the fault address in Linux
 * siginfo_t. Translate the accompanying register context as well. XNU uses
 * the same exception and GPR prefixes for FP and AVX on 64-bit tasks. */
struct xnu_fault_info {
    int signo, error, code, pid, uid, status;
    void *address;
};
struct xnu_machine_context {
    unsigned short trap, cpu;
    unsigned error;
    unsigned long cr2, regs[18], cs, fs, gs;
    unsigned reserved[2];
    unsigned char fxsave[512];
};
struct xnu_user_context {
    unsigned onstack, mask;
    unsigned long sp, stack_size, stack_flags, link, size;
    struct xnu_machine_context *machine;
};
_Static_assert(sizeof(struct xnu_user_context) == 56, "XNU user_ucontext64");

static void signal_fault(uintptr_t handler, int sig, const struct xnu_fault_info *fault,
                         struct xnu_user_context *x)
{
    static const unsigned char order[] = {
        REG_RAX, REG_RBX, REG_RCX, REG_RDX, REG_RDI, REG_RSI, REG_RBP, REG_RSP,
        REG_R8, REG_R9, REG_R10, REG_R11, REG_R12, REG_R13, REG_R14, REG_R15,
        REG_RIP, REG_EFL
    };
    siginfo_t info = { .si_signo = sig, .si_code = fault->code };
    if (sig == SIGBUS || sig == SIGSEGV || sig == SIGILL || sig == SIGFPE)
        info.si_addr = fault->address;
    else {
        info.si_pid = fault->pid;
        info.si_uid = fault->uid;
    }
    struct xnu_machine_context *m = x->machine;
    ucontext_t uc = {0};
    unsigned long set = signal_mask_linux(x->mask);
    memcpy(&uc.uc_sigmask, &set, sizeof set);
    uc.uc_stack.ss_flags = SS_DISABLE; /* no sigaltstack in this port */
    greg_t *g = uc.uc_mcontext.gregs;
    for (unsigned i = 0; i < sizeof order; i++) g[order[i]] = m->regs[i];
    g[REG_CSGSFS] = m->cs | (m->gs << 16) | (m->fs << 32);
    g[REG_ERR] = m->error;
    g[REG_TRAPNO] = m->trap;
    g[REG_OLDMASK] = set;
    g[REG_CR2] = m->cr2;
    memcpy(uc.__fpregs_mem, m->fxsave, sizeof uc.__fpregs_mem);
    uc.uc_mcontext.fpregs = (fpregset_t)uc.__fpregs_mem;
    ((void (*)(int, siginfo_t *, void *))handler)(sig, &info, &uc);
    for (unsigned i = 0; i < sizeof order; i++) m->regs[i] = g[order[i]];
    memcpy(m->fxsave, uc.__fpregs_mem, sizeof uc.__fpregs_mem);
    memcpy(&set, &uc.uc_sigmask, sizeof set);
    x->mask = (x->mask & ~signal_mask_xnu(~0UL)) | signal_mask_xnu(set);
}

/* bsd/dev/i386/unix_signal.c enters this routine directly with the six
 * System V argument registers and no return address. Preserve the original
 * XNU context and validation token for sigreturn, even for nested handlers. */
static __attribute__((noreturn)) void signal_trampoline(
    uintptr_t handler, int style, int xsig, const struct xnu_fault_info *info,
    struct xnu_user_context *context, unsigned long token)
{
    int sig = 1;
    while (sig < 35 && xsignal[sig] != xsig) sig++;
    if (sig < 35 && handler > 1) {
        if (style == XUC_TRAD) ((void (*)(int))handler)(sig);
        else if (style == XUC_FLAVOR)
            signal_fault(handler, sig, info, context);
        else goto failed;
        BSD(184, context, style, token, 0, 0, 0);
    }
failed:
    /* A successful sigreturn resumes the interrupted code. There is no
     * valid return address if the kernel rejects the signal frame. */
    BSD(1, 128 + sig, 0, 0, 0, 0, 0);
    __builtin_trap();
}

static long signal_call(long n, long a, long b, long c, long d)
{
    if (n != SYS_rt_sigaction && n != SYS_kill && n != SYS_tkill) return -ENOSYS;
    int sig = n == SYS_rt_sigaction ? (int)a : (int)b;
    if ((unsigned)sig >= _NSIG) return -EINVAL;
    if (sig >= 35 || (sig && !xsignal[sig])) return -ENOTSUP;
    if (n != SYS_rt_sigaction) {
        int pid = (int)a;
        if (n == SYS_tkill) {
            if (pid <= 0 || pid > 0x3fffffff) return -EINVAL;
            return BSD(328, 0x80000000u | pid, xsignal[sig], 0, 0, 0, 0);
        }
        return BSD(37, pid, xsignal[sig], 1, 0, 0, 0);
    }
    if (!sig || sig == SIGKILL || sig == SIGSTOP || d != 8) return -EINVAL;
    struct xnu_new_action action;
    struct xnu_old_action old;
    if (b) {
        struct linux_action in;
        memcpy(&in, (void *)b, sizeof in);
        unsigned flags = (unsigned)in.flags;
        if (in.handler == (uintptr_t)SIG_ERR) return -EINVAL;
        /* musl supplies SA_RESTORER. Its Linux restorer cannot unwind an
         * XNU frame, so install our own trampoline for every action. */
        if (flags & ~(SA_RESTORER | SA_RESTART | SA_RESETHAND | SA_NOCLDSTOP |
                      SA_NODEFER | SA_NOCLDWAIT | SA_SIGINFO | SA_ONSTACK)) return -ENOTSUP;
        action.handler = in.handler;
        action.trampoline = (uintptr_t)signal_trampoline;
        action.mask = signal_mask_xnu(in.mask);
        action.flags = XSA_VALIDATE_SIGRETURN |
            (flags & SA_ONSTACK ? XSA_ONSTACK : 0) |
            (flags & SA_RESTART && sig != 33 ? XSA_RESTART : 0) |
            (flags & SA_RESETHAND ? XSA_RESETHAND : 0) |
            (flags & SA_NOCLDSTOP ? XSA_NOCLDSTOP : 0) |
            (flags & SA_NODEFER ? XSA_NODEFER : 0) |
            (flags & SA_NOCLDWAIT ? XSA_NOCLDWAIT : 0) |
            (flags & SA_SIGINFO ? XSA_SIGINFO : 0);
    }
    long r = BSD(46, xsignal[sig], b ? &action : 0, c ? &old : 0, 0, 0, 0);
    if (!r && c) {
        struct linux_action out = { .handler = old.handler, .mask = signal_mask_linux(old.mask) };
        out.flags = (old.flags & XSA_ONSTACK ? SA_ONSTACK : 0) |
            (old.flags & XSA_RESTART ? SA_RESTART : 0) |
            (old.flags & XSA_RESETHAND ? SA_RESETHAND : 0) |
            (old.flags & XSA_NOCLDSTOP ? SA_NOCLDSTOP : 0) |
            (old.flags & XSA_NODEFER ? SA_NODEFER : 0) |
            (old.flags & XSA_NOCLDWAIT ? SA_NOCLDWAIT : 0) |
            (old.flags & XSA_SIGINFO ? SA_SIGINFO : 0);
        memcpy((void *)c, &out, sizeof out);
    }
    return r;
}
