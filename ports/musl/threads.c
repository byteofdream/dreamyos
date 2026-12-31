/* XNU ulock opcodes 1 and 3 provide address-based and VM-object-based waits.
 * The thread list lock is internal and also released in __unmapself.s. */
#include <sched.h>
#include <sys/prctl.h>
extern __attribute__((visibility("hidden"))) volatile int __thread_list_lock;
#include "futex.h"

_Noreturn __attribute__((visibility("hidden"))) void __dreamy_end_thread(void);

/* Darwin pselect and __ulock_wait2 take relative timeouts, whereas
 * clock_nanosleep and FUTEX_WAIT_BITSET also take absolute deadlines. */
static long thread_delay(long deadline, int realtime)
{
    long now;
    if (realtime) {
        struct timespec t={0};
        long r=BSD(116,&t,0,0,0,0,0); /* timeval, 32-bit usec */
        if (r<0) return r;
        t.tv_nsec*=1000;
        now=event_nanoseconds(t);
    } else now=monotonic_ns();
    if (now<0) return now;
    return deadline>now ? deadline-now : 0;
}

static long thread_sleep(int clock, int flags, const struct timespec *req, struct timespec *rem)
{
    if (flags & ~TIMER_ABSTIME) return -EINVAL;
    if (clock!=CLOCK_REALTIME && clock!=CLOCK_MONOTONIC && clock!=CLOCK_BOOTTIME)
        return -EINVAL;
    if (!req) return -EFAULT;
    long duration=event_nanoseconds(*req), start=0;
    if (duration<0) return duration;
    if (flags & TIMER_ABSTIME) {
        duration=thread_delay(duration,clock==CLOCK_REALTIME);
        if (duration<=0) return duration;
        rem=0;
    } else if (rem) start=monotonic_ns();
    struct timespec delay=event_timespec(duration);
    long r=BSD(394,0,0,0,0,&delay,0);
    if (r==-EINTR && rem) {
        long elapsed=monotonic_ns()-start;
        *rem=event_timespec(duration>elapsed ? duration-elapsed : 0);
    }
    return r;
}

static long thread_wake(int kind, long addr, int count)
{
    if (count<=0) return 0;
    long r=BSD(516, kind | (count == 1 ? 0 : 0x100), addr, 0, 0, 0, 0);
    return r == -ENOENT ? 0 : r < 0 ? r : 1;
}

/* QSemaphore uses FUTEX_WAKE_OP to release one waiter on the low word
 * and conditionally signal the high word. Publish the atomic update before
 * either wake so a racing ulock_wait2 observes the new value. */
static long thread_wake_op(int kind, long addr, int count, int count2, long addr2, unsigned code)
{
    if (!addr || !addr2) return -EFAULT;
    if ((addr|addr2)&3) return -EINVAL;
    unsigned cmp=(code>>24)&15;
    int val=(int)(code<<8)>>20, target=(int)(code<<20)>>20;
    if (cmp>5) return -ENOSYS;
    if (code>>31) {
        if ((unsigned)val>=32) return -EINVAL;
        val=(int)(1U<<val);
    }
    int *word=(int *)addr2, old;
    switch ((code>>28)&7) {
    case 0: old=__atomic_exchange_n(word,val,__ATOMIC_SEQ_CST); break;
    case 1: old=__atomic_fetch_add(word,val,__ATOMIC_SEQ_CST); break;
    case 2: old=__atomic_fetch_or(word,val,__ATOMIC_SEQ_CST); break;
    case 3: old=__atomic_fetch_and(word,~val,__ATOMIC_SEQ_CST); break;
    case 4: old=__atomic_fetch_xor(word,val,__ATOMIC_SEQ_CST); break;
    default: return -ENOSYS;
    }
    long r=thread_wake(kind,addr,count);
    int match=cmp==0 ? old==target : cmp==1 ? old!=target : cmp==2 ? old<target :
              cmp==3 ? old<=target : cmp==4 ? old>target : old>=target;
    if (r<0 || !match) return r;
    long second=thread_wake(kind,addr2,count2);
    return second<0 ? second : r+second;
}

static long thread_futex(long addr, long op, int value, long timeout, long addr2, unsigned code)
{
    long r;
    int kind=(op & FUTEX_PRIVATE) || addr==(long)&__thread_list_lock ? 1 : 3;
    int cmd=op & ~(FUTEX_PRIVATE|FUTEX_CLOCK_REALTIME);
    enum { WAKE_BITSET=10 };
    if ((op & FUTEX_CLOCK_REALTIME) && cmd!=FUTEX_WAIT_BITSET) return -ENOSYS;
    if (cmd==FUTEX_WAIT_BITSET || cmd==WAKE_BITSET) {
        if (!code) return -EINVAL;
        /* ulock has no waiter masks. MATCH_ANY needs no filtering. */
        if (code!=UINT_MAX) return -ENOTSUP;
    }
    if (addr&3) return -EINVAL;
    if (!addr) return -EFAULT;
    switch (cmd) {
    case FUTEX_WAIT_BITSET:
    case FUTEX_WAIT: {
        long ns = 0;
        if (timeout) {
            ns = event_nanoseconds(*(const struct timespec *)timeout);
            if (ns < 0) return ns;
            if (cmd==FUTEX_WAIT_BITSET) ns=thread_delay(ns,op & FUTEX_CLOCK_REALTIME);
            if (ns<0) return ns;
        }
        /* XNU returns success when its compare fails. Report an already
         * changed word as EAGAIN even when the deadline has expired. The
         * kernel still performs its atomic compare before blocking. */
        if (__atomic_load_n((int *)addr,__ATOMIC_RELAXED)!=value) return -EAGAIN;
        if (timeout && !ns) return -ETIMEDOUT;
        r = BSD(544, kind, addr, (unsigned)value, ns, 0, 0); /* __ulock_wait2 */
        return r < 0 ? r : 0;
    }
    case FUTEX_REQUEUE:
        /* For the private condvar handoff in pthread_cond_timedwait,
         * let the signalled waiter acquire the target mutex itself. */
        if (value || timeout != 1) return -ENOSYS;
        value = 1;
        /* fall through */
    case WAKE_BITSET:
    case FUTEX_WAKE:
        return thread_wake(kind,addr,value);
    case FUTEX_WAKE_OP:
        return thread_wake_op(kind,addr,value,timeout,addr2,code);
    default:
        return -ENOSYS;
    }
}

/* XNU PROC_PIDTHREADID64INFO returns the thread's accumulated CPU times
 * in nanoseconds and the kernel's thread name. */
struct thread_info {
    uint64_t user, system;
    int usage, policy, state, flags, sleep, current, priority, max;
    char name[64];
};
static long thread_info(int tid, struct thread_info *out)
{
    long pid=BSD(20,0,0,0,0,0,0);
    if (!tid) tid=BSD(372,0,0,0,0,0,0);
    long r=BSD(336,2,pid,15,tid,out,sizeof *out);
    return r<0 ? r : r==sizeof *out ? 0 : -EIO;
}

/* Linux exposes 15 bytes plus a NUL via prctl and /proc/.../comm. */
__attribute__((visibility("hidden"))) long __dreamy_getname(int tid, char *name)
{
    struct thread_info info;
    long r=thread_info(tid,&info);
    if (r<0) return r;
    memcpy(name,info.name,15);
    name[15]=0;
    return 0;
}

static long thread_prctl(int op, long arg)
{
    if (op!=PR_GET_NAME && op!=PR_SET_NAME) return -ENOSYS;
    if (!arg) return -EFAULT;
    if (op==PR_GET_NAME) return __dreamy_getname(0,(char *)arg);
    /* PROC_INFO_CALL_SETCONTROL / PROC_SELFSET_THREADNAME */
    long pid=BSD(20,0,0,0,0,0,0);
    return BSD(336,5,pid,2,0,arg,strnlen((char *)arg,15));
}

static long thread_cpuclock(int clock, struct timespec *out)
{
    int tid=clock==CLOCK_THREAD_CPUTIME_ID ? 0 : ~(clock>>3);
    struct thread_info info;
    long r=thread_info(tid,&info);
    if (!r) *out=event_timespec(info.user+info.system);
    return r;
}

/* On this kernel POSIX threads run under the default XNU timesharing
 * policy. Keep realtime priorities unavailable until those can be mapped. */
static long thread_sched(long n, int tid, long arg, long arg2)
{
    if (n==SYS_sched_yield) {
        long result;
        __asm__ volatile("syscall" : "=a"(result) : "a"(0x100003c) : "rcx","r11","cc","memory");
        return 0;
    }
    if (n==SYS_sched_get_priority_min || n==SYS_sched_get_priority_max)
        return tid==SCHED_OTHER ? 0 : -ENOTSUP;
    if (tid<0) return -EINVAL;
    if (tid) {
        long r=BSD(328,0x80000000u|tid,0,0,0,0,0);
        if (r<0) return r;
    }
    if (n==SYS_sched_getscheduler) return SCHED_OTHER;
    if (n==SYS_sched_setscheduler && arg!=SCHED_OTHER) return -ENOTSUP;
    int *priority=(int *)(n==SYS_sched_setscheduler ? arg2 : arg);
    if (!priority) return -EFAULT;
    if (n==SYS_sched_getparam) *priority=0;
    return *priority==0 ? 0 : -EINVAL;
}
