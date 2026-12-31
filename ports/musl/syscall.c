/* dreamyOS / musl 1.2.5, x86_64. The public ABI remains musl's ELF ABI.
 * Translate structures as well as numbers before entering Darwin BSD. This
 * runs inside libc, including during relocation before errno is available. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stddef.h>
#include <string.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <time.h>
#include "xnu.h"
#include "display.h"

static long translate(long r)
{
    /* XNU errno 1..34 (except EDEADLK) match the musl numbers. */
    static const unsigned char errors[] = {
        EAGAIN,EINPROGRESS,EALREADY,ENOTSOCK,EDESTADDRREQ,EMSGSIZE,EPROTOTYPE,
        ENOPROTOOPT,EPROTONOSUPPORT,ESOCKTNOSUPPORT,ENOTSUP,EPFNOSUPPORT,
        EAFNOSUPPORT,EADDRINUSE,EADDRNOTAVAIL,ENETDOWN,ENETUNREACH,ENETRESET,
        ECONNABORTED,ECONNRESET,ENOBUFS,EISCONN,ENOTCONN,ESHUTDOWN,ETOOMANYREFS,
        ETIMEDOUT,ECONNREFUSED,ELOOP,ENAMETOOLONG,EHOSTDOWN,EHOSTUNREACH,
        ENOTEMPTY,EAGAIN,EUSERS,EDQUOT,ESTALE,EREMOTE,EIO,EIO,EIO,EIO,EIO,
        ENOLCK,ENOSYS,EINVAL,EACCES,EACCES,EIO,EIO,EOVERFLOW,ENOEXEC,ENOEXEC,
        ENOEXEC,ENOEXEC,ECANCELED,EIDRM,ENOMSG,EILSEQ,ENODATA,EBADMSG,EMULTIHOP,
        ENODATA,ENOLINK,ENOSR,ENOSTR,EPROTO,ETIME,EOPNOTSUPP,EINVAL,
        ENOTRECOVERABLE,EOWNERDEAD,EAGAIN
    };
    if (r == -11) return -EDEADLK;
    if (r > -35) return r;
    return -r-35 < sizeof errors ? -errors[-r-35] : -EIO;
}
static long darwin(long n,long a,long b,long c,long d,long e,long f)
{
    return translate(xnu_raw(n,a,b,c,d,e,f,0));
}
#define BSD(n,a,b,c,d,e,f) darwin(n,(long)(a),(long)(b),(long)(c),(long)(d),(long)(e),(long)(f))

static long monotonic_ns(void)
{
    /* On x86 XNU mach_absolute_time() is in nanoseconds. */
    long absolute=0;
    long r=BSD(116,0,0,&absolute,0,0,0);
    return r<0 ? r : absolute;
}
/* musl's public struct sysinfo has extra reserved space. Linux x86_64 writes
 * exactly 112 bytes, including the padding before totalhigh and after mem_unit. */
struct linux_sysinfo {
    long uptime;
    unsigned long loads[3];
    unsigned long totalram,freeram,sharedram,bufferram,totalswap,freeswap;
    unsigned short procs,pad;
    unsigned long totalhigh,freehigh;
    unsigned mem_unit;
};
_Static_assert(sizeof(struct linux_sysinfo)==112,"Linux x86_64 sysinfo");
_Static_assert(offsetof(struct linux_sysinfo,totalhigh)==88,"Linux sysinfo totalhigh");
_Static_assert(offsetof(struct linux_sysinfo,mem_unit)==104,"Linux sysinfo mem_unit");
static long system_info(void *out)
{
    if (!out) return -EFAULT;
    int mib[]={6,24}; /* CTL_HW, HW_MEMSIZE returns bytes as uint64_t. */
    uint64_t total=0;
    size_t len=sizeof total;
    long r=BSD(202,mib,2,&total,&len,0,0);
    if (r<0) return r;
    if (len!=sizeof total || !total) return -EIO;
    static const char free_name[]="vm.page_free_count";
    unsigned free_pages=0;
    len=sizeof free_pages;
    r=BSD(274,free_name,sizeof free_name-1,&free_pages,&len,0,0);
    if (r<0) return r;
    if (len!=sizeof free_pages) return -EIO;
    /* XNU x86_64 uses 4096-byte pages, as does the ELF auxiliary vector. */
    unsigned long free_bytes=(unsigned long)free_pages*4096;
    if (free_bytes>total) return -EIO;
    long ns=monotonic_ns();
    if (ns<0) return ns;
    struct linux_sysinfo info;
    memset(&info,0,sizeof info);
    info.uptime=ns/1000000000L+(ns%1000000000L!=0);
    info.totalram=total;
    info.freeram=free_bytes;
    info.mem_unit=1;
    /* Leave unsupported load, swap and shared-memory accounting at zero. */
    memcpy(out,&info,sizeof info);
    return 0;
}
/* Use the two Darwin-only signals SIGEMT and SIGINFO for musl's
 * internal SIGCANCEL and SIGSYNCCALL. */
static const unsigned char xsignal[35]={0,1,2,3,4,5,6,10,8,9,30,11,31,13,14,15,0,20,19,17,18,21,22,16,24,25,26,27,28,23,0,12,0,7,29};
static long mask_signals(long how,const unsigned long *set,unsigned long *old)
{
    unsigned x=0,prev=0;
    if (set) for (int i=1;i<35;i++) if (xsignal[i] && (*set & (1UL<<(i-1)))) x|=1u<<(xsignal[i]-1);
    long r=BSD(329,how+1,set ? &x : 0,old ? &prev : 0,0,0,0);
    if (!r && old) {
        *old=0;
        for (int i=1;i<35;i++) if (xsignal[i] && (prev & (1u<<(xsignal[i]-1)))) *old|=1UL<<(i-1);
    }
    return r;
}
#include "signals.c"
#include "ipc.c"
#include "sysvipc.c"
#include "events.c"
#include "dir.c"
#include "threads.c"
#include "resource.c"
#include "tty.c"

struct darwin_stat {
    int dev;
    unsigned short mode,nlink;
    unsigned long ino;
    unsigned uid,gid,rdev;
    struct timespec at,mt,ct,bt;
    long size,blocks;
    int blksize,flags,gen,spare;
    long reserved[2];
};
_Static_assert(sizeof(struct darwin_stat)==144,"Darwin LP64 stat64");
static long dirfd_xnu(long fd) { return (int)fd==AT_FDCWD ? -2 : fd; }
static long getstat(long n,long a,long b,long c,long d)
{
    struct darwin_stat st;
    /* statx falls back to fstatat. Qt combines AT_EMPTY_PATH with
     * AT_NO_AUTOMOUNT when sizing an open plugin before mmap. */
    if (n==SYS_newfstatat && (d&AT_EMPTY_PATH) && b && !*(const char *)b) {
        if ((int)a==AT_FDCWD) b=(long)".";
        else { n=SYS_fstat; b=c; }
    }
    long r=n==SYS_newfstatat ? BSD(470,dirfd_xnu(a),b,&st,d&AT_SYMLINK_NOFOLLOW ? 0x20 : 0,0,0)
        : BSD(n==SYS_stat ? 338 : n==SYS_fstat ? 339 : 340,a,&st,0,0,0,0);
    if (r<0) return r;
    struct stat *out=(void *)(n==SYS_newfstatat ? c : b);
    *out=(struct stat){.st_dev=makedev((unsigned)st.dev>>24, st.dev&0xffffff),.st_ino=st.ino,.st_mode=st.mode,.st_nlink=st.nlink,
        .st_uid=st.uid,.st_gid=st.gid,.st_rdev=makedev(st.rdev>>24,st.rdev&0xffffff),.st_atim=st.at,.st_mtim=st.mt,
        .st_ctim=st.ct,.st_size=st.size,.st_blocks=st.blocks,.st_blksize=st.blksize};
    return 0;
}
static int open_flags(int f)
{
    return (f&3) | (f&O_CREAT ? 0x200 : 0) | (f&O_TRUNC ? 0x400 : 0) |
        (f&O_EXCL ? 0x800 : 0) | (f&O_APPEND ? 8 : 0) | (f&O_NONBLOCK ? 4 : 0) |
        (f&O_CLOEXEC ? 0x1000000 : 0) | (f&O_DIRECTORY ? 0x100000 : 0) |
        (f&O_NOFOLLOW ? 0x100 : 0) | (f&O_NOCTTY ? 0x20000 : 0);
}
#include "coreutils.c"
static long dispatch(long n,long a,long b,long c,long d,long e,long f)
{
    long r;
    switch(n) {
    case SYS_exit: __dreamy_end_thread();
    case SYS_exit_group: return BSD(1,a,0,0,0,0,0);
    case SYS_getpid: return BSD(20,0,0,0,0,0,0);
    case SYS_getppid: return BSD(39,0,0,0,0,0,0);
    case SYS_gettid: case SYS_set_tid_address: return BSD(372,0,0,0,0,0,0);
    case SYS_getuid: return BSD(24,0,0,0,0,0,0);
    case SYS_geteuid: return BSD(25,0,0,0,0,0,0);
    case SYS_getgid: return BSD(47,0,0,0,0,0,0);
    case SYS_getegid: return BSD(43,0,0,0,0,0,0);
    case SYS_setpgid: return BSD(82,a,b,0,0,0,0);
    case SYS_getpgid: return BSD(151,a,0,0,0,0,0);
    case SYS_getpgrp: return BSD(81,0,0,0,0,0,0);
    case SYS_getsid: return BSD(310,a,0,0,0,0,0);
    case SYS_setuid: return BSD(23,a,0,0,0,0,0);
    case SYS_setgid: return BSD(181,a,0,0,0,0,0);
    case SYS_setreuid: return BSD(126,a,b,0,0,0,0);
    case SYS_setregid: return BSD(127,a,b,0,0,0,0);
    /* musl implements seteuid/setegid through setres*. XNU has direct
     * effective-ID calls. Arbitrary saved-ID changes have no matching ABI. */
    case SYS_setresuid:
        if ((int)a==-1 && (int)c==-1) return BSD(183,b,0,0,0,0,0);
        return -ENOTSUP;
    case SYS_setresgid:
        if ((int)a==-1 && (int)c==-1) return BSD(182,b,0,0,0,0,0);
        return -ENOTSUP;
    case SYS_setgroups: return BSD(80,a,b,0,0,0,0);
    case SYS_setsid: return BSD(147,0,0,0,0,0,0);
    case SYS_execve: return BSD(59,a,b,c,0,0,0);
    case SYS_pipe: {
        long writefd;
        r=translate(xnu_raw(42,0,0,0,0,0,0,&writefd));
        if (r<0) return r;
        ((int *)a)[0]=r;
        ((int *)a)[1]=writefd;
        return 0;
    }
    case SYS_fork: {
        long child;
        r=translate(xnu_raw(2,0,0,0,0,0,0,&child));
        return r<0 || !child ? r : 0;
    }
    case SYS_wait4: return wait_child(a,(void *)b,c,(void *)d);
    case SYS_waitid: return e ? -ENOTSUP : wait_child_id(a,b,(void *)c,d);
    case SYS_getrusage: return resource_usage(a,(void *)b);
    case SYS_sysinfo: return system_info((void *)a);
    case SYS_getrandom:
        if (b>256) b=256;
        r=BSD(500,a,b,0,0,0,0);
        return r<0 ? r : b;
    case SYS_brk: return 0; /* force musl's mmap allocator */
    case SYS_mmap: {
        int flags=(d & (MAP_SHARED|MAP_PRIVATE|MAP_FIXED)) | (d&MAP_ANONYMOUS ? 0x1000 : 0);
        if (d&MAP_FIXED_NOREPLACE) return -ENOTSUP;
        return BSD(197,a,b,c,flags,e,f);
    }
    case SYS_munmap: return BSD(73,a,b,0,0,0,0);
    case SYS_mprotect: return BSD(74,a,b,c,0,0,0);
    case SYS_madvise: return c<=4 ? BSD(75,a,b,c,0,0,0) : -EINVAL;
    case SYS_open: return BSD(5,a,open_flags(b),c,0,0,0);
    case SYS_openat: return BSD(463,dirfd_xnu(a),b,open_flags(c),d,0,0);
    case SYS_close: case SYS_read: case SYS_write:
        r=event_call(n,a,b,c,d,e,f);
        if (r!=-ENOSYS) return r;
        return BSD(n==SYS_close ? 6 : n==SYS_read ? 3 : 4,a,b,c,0,0,0);
    case SYS_readv: case SYS_writev: return BSD(n==SYS_readv ? 120 : 121,a,b,c,0,0,0);
    case SYS_pread64: case SYS_pwrite64: return BSD(n==SYS_pread64 ? 153 : 154,a,b,c,d,0,0);
    case SYS_lseek: return BSD(199,a,b,c,0,0,0);
    case SYS_ftruncate: return BSD(201,a,b,0,0,0,0);
    case SYS_stat: case SYS_fstat: case SYS_lstat: case SYS_newfstatat: return getstat(n,a,b,c,d);
    case SYS_access: return BSD(33,a,b,0,0,0,0);
    case SYS_faccessat2: case SYS_faccessat:
        return BSD(466,dirfd_xnu(a),b,c,n==SYS_faccessat2 && d&AT_EACCESS ? 0x10 : 0,0,0);
    case SYS_getcwd: return current_dir((char *)a,b);
    case SYS_getdents64: return read_dir(a,(void *)b,c);
    case SYS_chdir: return BSD(12,a,0,0,0,0,0);
    case SYS_fchdir: return BSD(13,a,0,0,0,0,0);
    case SYS_fsync: case SYS_fdatasync: return BSD(95,a,0,0,0,0,0);
    case SYS_readlinkat: return read_link(1,dirfd_xnu(a),(void *)b,(void *)c,d);
    case SYS_umask: return BSD(60,a,0,0,0,0,0);
    case SYS_mkdir: return BSD(136,a,b,0,0,0,0);
    case SYS_unlink: return BSD(10,a,0,0,0,0,0);
    case SYS_readlink: return read_link(0,0,(void *)a,(void *)b,c);
    case SYS_ioctl:
        if ((unsigned)b==FIONREAD) return BSD(54,a,0x4004667f,c,0,0,0);
        if ((unsigned)b==DREAMY_MOUSE || (unsigned)b==DREAMY_BLIT || (unsigned)b==DREAMY_SCREEN ||
            (unsigned)b==DREAMY_TEXT || (unsigned)b==DREAMY_RECT || (unsigned)b==DREAMY_POINTER)
            return BSD(54,a,(unsigned)b,c,0,0,0);
        return tty_ioctl(a,(unsigned)b,c);
    case SYS_getitimer: return BSD(86,a,b,0,0,0,0);
    case SYS_setitimer: return BSD(83,a,b,c,0,0,0);
    case SYS_select: return BSD(93,a,b,c,d,e,0);
    case SYS_pselect6: {
        unsigned long *mask=f ? *(unsigned long **)f : NULL;
        unsigned x=mask ? signal_mask_xnu(*mask) : 0;
        return BSD(394,a,b,c,d,e,mask ? &x : NULL);
    }
    case SYS_flock: return BSD(131,a,b,0,0,0,0);
    case SYS_rt_sigsuspend: return BSD(111,signal_mask_xnu(*(unsigned long *)a),0,0,0,0,0);
    case SYS_rt_sigpending: {
        unsigned pending=0;
        r=BSD(52,&pending,0,0,0,0,0);
        if (!r) *(unsigned long *)a=signal_mask_linux(pending);
        return r;
    }
    case SYS_getrlimit: case SYS_setrlimit: case SYS_prlimit64: {
        static const int limits[]={0,1,2,3,4,5,7,8,6,5};
        if (n==SYS_prlimit64 && (int)a && (int)a!=BSD(20,0,0,0,0,0,0)) return -ENOTSUP;
        unsigned resource=n==SYS_prlimit64 ? b : a;
        if (resource>=sizeof limits/sizeof *limits) return -EINVAL;
        const unsigned long *set=(void *)(n==SYS_prlimit64 ? c : n==SYS_setrlimit ? b : 0);
        unsigned long *get=(void *)(n==SYS_prlimit64 ? d : n==SYS_getrlimit ? b : 0);
        unsigned long old[2], next[2];
        if (!set && !get) return n==SYS_prlimit64 ? 0 : -EFAULT;
        if (get) {
            r=BSD(194,limits[resource],old,0,0,0,0);
            if (r<0) return r;
            /* XNU leaves the hard limit at infinity but caps file descriptors
             * at kern.maxfilesperproc. VTE uses that bound to walk open fds. */
            if (limits[resource]==8) {
                int mib[]={1,29}, cap;
                size_t len=sizeof cap;
                r=BSD(202,mib,2,&cap,&len,0,0);
                if (r<0) return r;
                for (int i=0;i<2;i++) if (old[i]>(unsigned)cap) old[i]=cap;
            }
        }
        if (set) {
            for (int i=0;i<2;i++) next[i]=set[i]>LONG_MAX ? LONG_MAX : set[i];
            r=BSD(195,limits[resource],next,0,0,0,0);
            if (r<0) return r;
        }
        if (get) for (int i=0;i<2;i++) get[i]=old[i]==LONG_MAX ? ULONG_MAX : old[i];
        return 0;
    }
    case SYS_poll: return BSD(230,a,b,c,0,0,0);
    case SYS_ppoll: {
        /* Qt waits for pipes and sockets with ppoll. XNU poll cannot
         * atomically swap the signal mask, and only takes milliseconds. */
        if (d) return -ENOSYS;
        if ((unsigned long)b>UINT_MAX) return -EINVAL;
        const struct timespec *t=(void *)c;
        int ms=-1;
        if (t) {
            if (t->tv_sec<0 || (unsigned long)t->tv_nsec>=1000000000UL) return -EINVAL;
            long fraction=(t->tv_nsec+999999)/1000000;
            ms=t->tv_sec>(INT_MAX-fraction)/1000 ? INT_MAX : t->tv_sec*1000+fraction;
        }
        return BSD(230,a,b,ms,0,0,0);
    }
    case SYS_rt_sigaction: case SYS_kill: case SYS_tkill: return signal_call(n,a,b,c,d);
    case SYS_rt_sigprocmask: return mask_signals(a,(void *)b,(void *)c);
    case SYS_gettimeofday:
        if (a) ((long *)a)[1]=0; /* XNU writes a 32-bit tv_usec */
        return BSD(116,a,0,0,0,0,0);
    case SYS_settimeofday: {
        if (!a) return b ? -ENOTSUP : 0;
        const long *tv=(const void *)a;
        if (tv[0]<0 || (unsigned long)tv[1]>=1000000) return -EINVAL;
        if (b) return -ENOTSUP;
        struct { long seconds; int microseconds, padding; } value={tv[0],tv[1],0};
        return BSD(122,&value,0,0,0,0,0);
    }
    case SYS_clock_settime: {
        if ((int)a!=CLOCK_REALTIME) return -EINVAL;
        if (!b) return -EFAULT;
        const struct timespec *ts=(const void *)b;
        if (ts->tv_sec<0 || (unsigned long)ts->tv_nsec>=1000000000) return -EINVAL;
        struct { long seconds; int microseconds, padding; } value={ts->tv_sec,ts->tv_nsec/1000,0};
        return BSD(122,&value,0,0,0,0,0);
    }
    case SYS_clock_getres:
    case SYS_clock_gettime: {
        struct timespec *t=(void *)b;
        int clock=(int)a;
        /* clock_getcpuclockid encodes the process id in a negative clock. */
        if (clock<0 && (clock&7)==2) {
            int pid=~(clock>>3);
            if (pid && pid!=BSD(20,0,0,0,0,0,0)) return -EINVAL;
            clock=CLOCK_PROCESS_CPUTIME_ID;
        }
        if (n==SYS_clock_getres) {
            if (t) *t=(struct timespec){0,clock==CLOCK_PROCESS_CPUTIME_ID ? 1000 : 1};
            return 0;
        }
        if (clock==CLOCK_PROCESS_CPUTIME_ID) return process_cpuclock(t);
        if (clock==CLOCK_THREAD_CPUTIME_ID || (clock<0 && (clock&7)==6))
            return thread_cpuclock(clock,t);
        if (clock==CLOCK_REALTIME || clock==CLOCK_REALTIME_COARSE) {
            t->tv_nsec=0;
            r=BSD(116,b,0,0,0,0,0);
            if (!r) t->tv_nsec*=1000;
            return r;
        }
        if (clock!=CLOCK_MONOTONIC && clock!=CLOCK_MONOTONIC_RAW && clock!=CLOCK_MONOTONIC_COARSE && clock!=CLOCK_BOOTTIME) return -EINVAL;
        r=monotonic_ns();
        if (r<0) return r;
        *t=(struct timespec){r/1000000000L,r%1000000000L};
        return 0;
    }
    case SYS_nanosleep: return thread_sleep(CLOCK_REALTIME,0,(void *)a,(void *)b);
    case SYS_clock_nanosleep: return thread_sleep(a,b,(void *)c,(void *)d);
    case SYS_prctl: return thread_prctl(a,b);
    case SYS_uname:
        *(struct utsname *)a=(struct utsname){"dreamyOS","dreamyos","21.4.0","XNU 8020.101.4","x86_64",""};
        return 0;
    case SYS_sched_yield: case SYS_sched_getparam: case SYS_sched_setparam:
    case SYS_sched_getscheduler: case SYS_sched_setscheduler:
    case SYS_sched_get_priority_min: case SYS_sched_get_priority_max:
        return thread_sched(n,a,b,c);
    case SYS_sched_getaffinity: {
        /* XNU numbers the available logical CPUs densely at boot. This
         * port does not restrict individual threads to smaller CPU sets. */
        if ((int)a<0 || b<=0 || b%sizeof(long)) return -EINVAL;
        if (!c) return -EFAULT;
        unsigned cpus=xnu_active_cpus();
        unsigned bytes=((cpus+63)/64)*sizeof(long);
        if (b<bytes) return -EINVAL;
        unsigned char *mask=(void *)c;
        memset(mask,0,bytes);
        memset(mask,0xff,cpus/8);
        if (cpus%8) mask[cpus/8]=(1u<<(cpus%8))-1;
        return bytes;
    }
    case SYS_msgget: case SYS_msgctl: case SYS_msgsnd: case SYS_msgrcv:
        return sysv_msg(n,a,b,c,d,e);
    case SYS_semget: return BSD(255,a,b,c,0,0,0);
    case SYS_semop: return (unsigned long)c>INT_MAX ? -E2BIG : BSD(256,a,b,c,0,0,0);
    case SYS_semctl: return sysv_semctl(a,b,c,d);
    case SYS_shmget: return c&~(IPC_CREAT|IPC_EXCL|0777) ? -ENOTSUP : BSD(265,a,b,c,0,0,0);
    case SYS_shmat: return c&~(SHM_RDONLY|SHM_RND) ? -ENOTSUP : BSD(262,a,b,c,0,0,0);
    case SYS_shmdt: return BSD(264,a,0,0,0,0,0);
    case SYS_shmctl: return sysv_shmctl(a,b,(void *)c);
    case SYS_futex: return thread_futex(a,b,c,d,e,f);
    default:
        r=event_call(n,a,b,c,d,e,f);
        if (r==-ENOSYS) r=ipc_call(n,a,b,c,d,e,f);
        return r==-ENOSYS ? coreutils_call(n,a,b,c,d,e) : r;
    }
}
__attribute__((visibility("hidden"))) long __dreamy_syscall(long n,long a,long b,long c,long d,long e,long f)
{
    long r=dispatch(n,a,b,c,d,e,f);
#ifdef DREAMY_TRACE
    if (r<0 && r!=-ENOENT && r!=-EAGAIN) {
        char msg[]="musl: syscall 000 failed 000\n";
        long num=n, error=-r;
        for (int j=0;j<3;j++,num/=10,error/=10) { msg[16-j]+=num%10; msg[27-j]+=error%10; }
        BSD(4,2,msg,sizeof msg-1,0,0,0);
    }
#endif
    return r;
}
