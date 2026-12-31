/* Process accounting and wait status translation. Included by syscall.c. */
#include <stddef.h>
#include <sys/resource.h>
#include <sys/wait.h>

/* XNU user64_rusage and Linux x86-64 share the first 144 bytes, except
 * for the padded 32-bit microseconds and the units of peak RSS. Let XNU
 * validate the destination and leave musl's extra reserved slots alone. */
enum { RUSAGE_BYTES = offsetof(struct rusage, ru_nivcsw) + sizeof(long) };
_Static_assert(offsetof(struct rusage, ru_maxrss) == 32 && RUSAGE_BYTES == 144, "LP64 rusage");
static void convert_rusage(struct rusage *ru)
{
    ru->ru_utime.tv_usec = (int)ru->ru_utime.tv_usec;
    ru->ru_stime.tv_usec = (int)ru->ru_stime.tv_usec;
    ru->ru_maxrss /= 1024;
}

static long resource_usage(int who, struct rusage *ru)
{
    if (!ru) return -EFAULT;
    if (who == RUSAGE_THREAD) {
        /* PROC_PIDTHREADID64INFO provides CPU times but no event counts. */
        struct thread_info info;
        long r = thread_info(0, &info);
        if (r < 0) return r;
        memset(ru, 0, RUSAGE_BYTES);
        ru->ru_utime = (struct timeval){info.user / 1000000000, info.user % 1000000000 / 1000};
        ru->ru_stime = (struct timeval){info.system / 1000000000, info.system % 1000000000 / 1000};
        return 0;
    }
    long r = BSD(117, who, ru, 0, 0, 0, 0);
    if (!r) convert_rusage(ru);
    return r;
}

static long process_cpuclock(struct timespec *out)
{
    struct rusage ru;
    struct timeval total;
    if (!out) return -EFAULT;
    long r = resource_usage(RUSAGE_SELF, &ru);
    if (r < 0) return r;
    timeradd(&ru.ru_utime, &ru.ru_stime, &total);
    *out = (struct timespec){total.tv_sec, total.tv_usec * 1000};
    return 0;
}

static int child_signal(int sig)
{
    for (unsigned i = 1; i < sizeof xsignal; i++)
        if (xsignal[i] == sig) return i;
    return sig;
}

static long wait_child(int pid, int *status, int options, struct rusage *ru)
{
    if (options & ~(WNOHANG | WUNTRACED | WCONTINUED)) return -EINVAL;
    int flags = (options & (WNOHANG | WUNTRACED)) | (options & WCONTINUED ? 0x10 : 0);
    int local;
    if (!status) status = &local;
    long r = BSD(7, pid, status, flags, ru, 0, 0);
    if (r <= 0) return r;

    /* Darwin reports continuation as W_STOPCODE(SIGCONT) and only
     * supplies resource usage for a child that has actually terminated. */
    int stopped = WTERMSIG(*status) == 0x7f;
    if (!stopped && ru) convert_rusage(ru);
    int sig = stopped ? WSTOPSIG(*status) : WTERMSIG(*status);
    if (stopped && sig == xsignal[SIGCONT]) *status = 0xffff;
    else if (stopped) *status = (child_signal(sig) << 8) | 0x7f;
    else if (sig) *status = child_signal(sig) | WCOREDUMP(*status);
    return r;
}

static long wait_child_id(int type, int id, siginfo_t *info, int options)
{
    /* Darwin and musl agree on P_ALL/P_PID/P_PGID and the CLD_* codes.
     * Darwin leaves the entire output untouched on WNOHANG with no event. */
    if (type != P_ALL && type != P_PID && type != P_PGID) return -EINVAL;
    if (type == P_PID && id <= 0) return -EINVAL;
    if (!(options & (WEXITED | WSTOPPED | WCONTINUED)) ||
        (options & ~(WEXITED | WSTOPPED | WCONTINUED | WNOHANG | WNOWAIT))) return -EINVAL;
    if (type == P_PGID && !id) id = BSD(81, 0, 0, 0, 0, 0, 0);
    int flags = (options & (WNOHANG | WEXITED)) | (options & WSTOPPED ? 8 : 0) |
        (options & WCONTINUED ? 0x10 : 0) | (options & WNOWAIT ? 0x20 : 0);
    struct {
        int signo, error, code, pid;
        unsigned uid;
        int status;
        unsigned long address, value, band, pad[7];
    } si = {0};
    _Static_assert(sizeof si == 104, "XNU user64_siginfo_t");
    long r = BSD(173, type, id, &si, flags, 0, 0);
    if (r < 0 || !info) return r;
    *info = (siginfo_t){0};
    if (si.pid) {
        info->si_signo = SIGCHLD;
        info->si_code = si.code;
        info->si_pid = si.pid;
        info->si_uid = si.uid;
        info->si_status = si.code == CLD_EXITED ? si.status & 255 :
            si.code == CLD_CONTINUED ? SIGCONT : child_signal(si.status);
    }
    return 0;
}
