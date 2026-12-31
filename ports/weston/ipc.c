/* Included by the musl syscall adapter. Local sockets serve Wayland, X11,
 * D-Bus and other guest IPC. Darwin syscall numbers are from XNU 8020's
 * bsd/kern/syscalls.master. darwin() has already translated errno. */
#include <sys/socket.h>
#include <sys/syscall.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>

/* The MFD and F_*_SEALS constants are hidden without _GNU_SOURCE. */
#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 1
#define MFD_ALLOW_SEALING 2
#endif
#ifndef F_ADD_SEALS
#define F_ADD_SEALS 1033
#define F_GET_SEALS 1034
#endif

enum {
    XNU_SOL_SOCKET = 0xffff,
    XNU_SOL_LOCAL = 0, XNU_LOCAL_PEERCRED = 1, XNU_LOCAL_PEERPID = 2,
    XNU_NONBLOCK = 4, XNU_APPEND = 8, XNU_ASYNC = 0x40,
    XNU_CREAT = 0x200, XNU_EXCL = 0x800, XNU_DUPFD_CLOEXEC = 67,
    XNU_EOR = 8, XNU_TRUNC = 0x10, XNU_CTRUNC = 0x20,
    XNU_WAITALL = 0x40, XNU_DONTWAIT = 0x80, XNU_NOSIGNAL = 0x80000,
};

static long ipc_fcntl(int fd, int cmd, long arg)
{
    switch (cmd) {
    case F_DUPFD:
    case F_GETFD:
    case F_SETFD:
        break; /* Same command numbers and FD_CLOEXEC bit. */
    case F_DUPFD_CLOEXEC:
        cmd = XNU_DUPFD_CLOEXEC;
        break;
    case F_GETFL: {
        long flags = darwin(92, fd, F_GETFL, 0, 0, 0, 0);
        if (flags < 0) return flags;
        return (flags & 3) | (flags & XNU_NONBLOCK ? O_NONBLOCK : 0) |
               (flags & XNU_APPEND ? O_APPEND : 0) |
               (flags & XNU_ASYNC ? O_ASYNC : 0);
    }
    case F_SETFL:
        arg = (arg & 3) | (arg & O_NONBLOCK ? XNU_NONBLOCK : 0) |
              (arg & O_APPEND ? XNU_APPEND : 0) |
              (arg & O_ASYNC ? XNU_ASYNC : 0);
        break;
    case F_GETLK: case F_SETLK: case F_SETLKW: {
        struct flock *lock=(void *)arg;
        if (!lock) return -EFAULT;
        struct { long start, len; int pid; short type, whence; } l={
            lock->l_start,lock->l_len,0,lock->l_type==F_RDLCK ? 1 : lock->l_type==F_WRLCK ? 3 : 2,lock->l_whence};
        long r=BSD(92,fd,cmd==F_GETLK ? 7 : cmd==F_SETLK ? 8 : 9,&l,0,0,0);
        if (!r && cmd==F_GETLK) {
            lock->l_start=l.start; lock->l_len=l.len; lock->l_pid=l.pid;
            lock->l_type=l.type==1 ? F_RDLCK : l.type==3 ? F_WRLCK : F_UNLCK;
            lock->l_whence=l.whence;
        }
        return r;
    }
    case F_ADD_SEALS:
    case F_GET_SEALS:
        return -ENOTSUP;
    default:
        return -EINVAL;
    }
    return darwin(92, fd, cmd, arg, 0, 0, 0);
}

static void ipc_close(int fd)
{
    darwin(6, fd, 0, 0, 0, 0, 0);
}

static long ipc_socketpair(int domain, int type, int protocol, int *sv)
{
    if (domain != AF_UNIX) return -EAFNOSUPPORT;
    int base = type & ~(SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (base != SOCK_STREAM && base != SOCK_DGRAM) return -EPROTONOSUPPORT;
    long r = darwin(135, domain, base, protocol, (long)sv, 0, 0);
    if (r < 0) return r;
    for (int i = 0; i < 2; i++) {
        if (type & SOCK_CLOEXEC) r = ipc_fcntl(sv[i], F_SETFD, FD_CLOEXEC);
        if (r >= 0 && (type & SOCK_NONBLOCK))
            r = ipc_fcntl(sv[i], F_SETFL, O_NONBLOCK);
        if (r < 0) {
            ipc_close(sv[0]);
            ipc_close(sv[1]);
            return r;
        }
    }
    return 0;
}

/* Darwin LP64 has a 48-byte message header. On Linux it is 56 bytes.
 * The iovecs themselves have identical layouts. */
struct ipc_xmsg {
    void *name;
    unsigned namelen;
    struct iovec *iov;
    int iovlen;
    void *control;
    unsigned controllen;
    int flags;
};
struct ipc_xcmsg {
    unsigned len;
    int level, type;
};
_Static_assert(sizeof(struct ipc_xmsg) == 48, "Darwin LP64 msghdr");
_Static_assert(sizeof(struct ipc_xcmsg) == 12, "Darwin cmsghdr");

static int ipc_msg_flags(int flags)
{
    return (flags & (MSG_PEEK | MSG_OOB | MSG_DONTROUTE)) |
           (flags & MSG_EOR ? XNU_EOR : 0) |
           (flags & MSG_WAITALL ? XNU_WAITALL : 0) |
           (flags & MSG_DONTWAIT ? XNU_DONTWAIT : 0) |
           (flags & MSG_NOSIGNAL ? XNU_NOSIGNAL : 0);
}

/* XNU's unp_internalize accepts a single SCM_RIGHTS record, with no
 * trailing padding. Merge Linux records in order. The largest valid
 * record on Linux contains 253 descriptors. */
static int ipc_pack_rights(const struct msghdr *m, unsigned char *buf)
{
    const unsigned char *in = m->msg_control;
    size_t left = m->msg_controllen, used = 0;
    struct ipc_xcmsg x = { sizeof x, XNU_SOL_SOCKET, SCM_RIGHTS };
    if (left && left < sizeof(struct cmsghdr)) return -EINVAL;
    while (left >= sizeof(struct cmsghdr)) {
        struct cmsghdr c;
        memcpy(&c, in, sizeof c);
        if (c.cmsg_len < CMSG_LEN(0) || c.cmsg_len > left) return -EINVAL;
        if (c.cmsg_level != SOL_SOCKET) return -EOPNOTSUPP;
        size_t data = c.cmsg_len - CMSG_LEN(0);
        if (c.cmsg_type == SCM_CREDENTIALS) {
            /* GDBus sends its own credentials with the initial NUL.
             * XNU supplies authenticated peer IDs via LOCAL_PEERCRED and
             * LOCAL_PEERPID. Never forward identities from user memory. */
            struct ucred u;
            if (data != sizeof u) return -EINVAL;
            memcpy(&u,in + CMSG_LEN(0),sizeof u);
            if (u.pid != BSD(20,0,0,0,0,0,0) || u.uid != BSD(24,0,0,0,0,0,0) ||
                u.gid != BSD(47,0,0,0,0,0,0)) return -EPERM;
        } else if (c.cmsg_type == SCM_RIGHTS) {
            if (data % sizeof(int) || data > 253 * sizeof(int) - used)
                return -EINVAL;
            memcpy(buf + sizeof x + used, in + CMSG_LEN(0), data);
            used += data;
        } else return -EOPNOTSUPP;
        size_t step = CMSG_ALIGN(c.cmsg_len);
        if (step >= left) break;
        in += step;
        left -= step;
    }
    if (!used) return 0;
    x.len += used;
    memcpy(buf, &x, sizeof x);
    return x.len;
}

/* Darwin aligns cmsghdr to 4 bytes, Linux to 8. The kernel has installed
 * the descriptors already, so close any the caller cannot receive. */
static void ipc_unpack_rights(struct msghdr *m, const unsigned char *in,
                              size_t left, int flags)
{
    unsigned char *out = m->msg_control;
    size_t space = m->msg_controllen, kept = 0;
    m->msg_controllen = 0;
    while (left >= sizeof(struct ipc_xcmsg)) {
        struct ipc_xcmsg x;
        memcpy(&x, in, sizeof x);
        if (x.len < sizeof x) {
            m->msg_flags |= MSG_CTRUNC;
            break;
        }
        size_t len = x.len < left ? x.len : left;
        if (x.level == XNU_SOL_SOCKET && x.type == SCM_RIGHTS) {
            for (size_t j = sizeof x; j + sizeof(int) <= len; j += sizeof(int)) {
                int fd;
                memcpy(&fd, in + j, sizeof fd);
                if (CMSG_LEN(kept + sizeof fd) > space ||
                    ((flags & MSG_CMSG_CLOEXEC) &&
                     ipc_fcntl(fd, F_SETFD, FD_CLOEXEC) < 0)) {
                    ipc_close(fd);
                    m->msg_flags |= MSG_CTRUNC;
                    continue;
                }
                memcpy(out + CMSG_LEN(0) + kept, &fd, sizeof fd);
                kept += sizeof fd;
            }
        } else {
            m->msg_flags |= MSG_CTRUNC;
        }
        size_t step = ((size_t)x.len + 3) & ~(size_t)3;
        if (step >= left) break;
        in += step;
        left -= step;
    }
    if (kept) {
        struct cmsghdr c = { .cmsg_len = CMSG_LEN(kept),
                             .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS };
        memcpy(out, &c, sizeof c);
        m->msg_controllen = CMSG_SPACE(kept) < space ? CMSG_SPACE(kept) : space;
        memset(out + c.cmsg_len, 0, m->msg_controllen - c.cmsg_len);
    }
}

static long ipc_message(int fd, struct msghdr *m, int flags, int recv)
{
    if (!m || (m->msg_controllen && !m->msg_control)) return -EFAULT;
    if (m->msg_name) return -EOPNOTSUPP;
    unsigned char control[2048]; /* XNU MCLBYTES, even on short Linux receives */
    struct ipc_xmsg x = { .iov = m->msg_iov, .iovlen = m->msg_iovlen };
    if (recv) {
        x.control = control;
        x.controllen = sizeof control;
    } else if (m->msg_controllen) {
        int len = ipc_pack_rights(m, control);
        if (len < 0) return len;
        if (len) x.control = control;
        x.controllen = len;
    }
    long r = darwin(recv ? 27 : 28, fd, (long)&x, ipc_msg_flags(flags), 0, 0, 0);
    if (recv && r >= 0) {
        m->msg_namelen = 0;
        m->msg_flags = (x.flags & MSG_OOB) | (x.flags & XNU_EOR ? MSG_EOR : 0) |
                       (x.flags & XNU_CTRUNC ? MSG_CTRUNC : 0) |
                       (x.flags & XNU_TRUNC ? MSG_TRUNC : 0);
        ipc_unpack_rights(m, control, x.controllen, flags);
    }
    return r;
}

static long ipc_peercred(int fd, void *out, socklen_t *len)
{
    /* bsd/sys/ucred.h: xucred v0, NGROUPS_MAX == 16. */
    struct { unsigned version, uid; short ngroups; unsigned groups[16]; } peer;
    struct { int pid; unsigned uid, gid; } cred;
    if (!out || !len) return -EFAULT;
    unsigned size = sizeof peer;
    long r = darwin(118, fd, XNU_SOL_LOCAL, XNU_LOCAL_PEERCRED,
                    (long)&peer, (long)&size, 0);
    if (r < 0) return r;
    if (size != sizeof peer || peer.version || peer.ngroups < 1) return -EPROTO;
    cred.uid = peer.uid;
    cred.gid = peer.groups[0];
    size = sizeof cred.pid;
    r = darwin(118, fd, XNU_SOL_LOCAL, XNU_LOCAL_PEERPID,
               (long)&cred.pid, (long)&size, 0);
    if (r < 0) return r;
    if (size != sizeof cred.pid) return -EPROTO;
    if (*len > sizeof cred) *len = sizeof cred;
    memcpy(out, &cred, *len);
    return 0;
}

static long ipc_sockopt(int get, int fd, int level, int opt, long val, long len)
{
    if (level != SOL_SOCKET) return -ENOPROTOOPT;
    int xopt;
    switch (opt) {
    case SO_PEERCRED:
        if (!get) return -ENOPROTOOPT;
        return ipc_peercred(fd, (void *)val, (socklen_t *)len);
    case SO_SNDBUF:    xopt = 0x1001; break;
    case SO_RCVBUF:    xopt = 0x1002; break;
    case SO_SNDLOWAT:  xopt = 0x1003; break;
    case SO_RCVLOWAT:  xopt = 0x1004; break;
    case SO_ERROR:     xopt = 0x1007; break;
    case SO_TYPE:      xopt = 0x1008; break;
    case SO_KEEPALIVE: xopt = 0x0008; break;
    case SO_REUSEADDR: xopt = 0x0004; break;
    default: return -ENOPROTOOPT;
    }
    return darwin(get ? 118 : 105, fd, XNU_SOL_SOCKET, xopt, val, len, 0);
}

static long ipc_memfd(unsigned flags)
{
    if (flags & ~(MFD_CLOEXEC | MFD_ALLOW_SEALING)) return -EINVAL;
    /* POSIX SHM names are limited to 31 bytes on XNU. O_EXCL handles
     * collisions and unlink leaves only the descriptor and its mappings. */
    static unsigned sequence;
    unsigned pid = darwin(20, 0, 0, 0, 0, 0, 0);
    char name[] = "/dreamy-0000000000000000";
    for (int retry = 0; retry < 64; retry++) {
        unsigned long id = ((unsigned long)pid << 32) |
                           __atomic_fetch_add(&sequence, 1, __ATOMIC_RELAXED);
        for (int i = 0; i < 16; i++, id >>= 4)
            name[sizeof name - 2 - i] = "0123456789abcdef"[id & 15];
        long fd = darwin(266, (long)name, XNU_CREAT | XNU_EXCL | O_RDWR, 0600, 0, 0, 0);
        if (fd == -EEXIST) continue;
        if (fd < 0) return fd;
        long r = darwin(267, (long)name, 0, 0, 0, 0, 0);
        /* Darwin already sets FD_CLOEXEC in shm_open. */
        if (r >= 0 && !(flags & MFD_CLOEXEC)) r = ipc_fcntl(fd, F_SETFD, 0);
        if (r >= 0) return fd;
        ipc_close(fd);
        return r;
    }
    return -EEXIST;
}

/* Linux sockaddr_un has a two-byte family. XNU stores length and family
 * in separate bytes, with only 104 bytes of sun_path. Linux abstract X11
 * names use an independent namespace in the private RAM filesystem. */
#include <sys/un.h>
struct ipc_un { unsigned char size, family; char path[104]; };
static long ipc_address(int bind, int fd, const struct sockaddr_un *addr, unsigned len)
{
    if (!addr || len<3 || len>sizeof *addr) return -EINVAL;
    if (addr->sun_family!=AF_UNIX) return -EAFNOSUPPORT;
    struct ipc_un x={.family=AF_UNIX};
    unsigned n=strnlen(addr->sun_path,len-2);
    if (!n) {
        static const char prefix[]="/tmp/.abstract-";
        unsigned pos=sizeof prefix-1;
        if (len-3>(sizeof x.path-pos-1)/2) return -ENAMETOOLONG;
        memcpy(x.path,prefix,pos);
        for (unsigned i=1;i<len-2;i++) {
            unsigned char c=addr->sun_path[i];
            x.path[pos++]="0123456789abcdef"[c>>4];
            x.path[pos++]="0123456789abcdef"[c&15];
        }
        n=pos;
    } else {
        if (n>=sizeof x.path) return -ENAMETOOLONG;
        memcpy(x.path,addr->sun_path,n);
    }
    x.size=n+3;
    return BSD(bind ? 104 : 98,fd,&x,x.size,0,0,0);
}
static long ipc_flags(int fd, int flags)
{
    if (fd<0) return fd;
    long r=0;
    if (flags & SOCK_CLOEXEC) r=ipc_fcntl(fd,F_SETFD,FD_CLOEXEC);
    if (!r && (flags & SOCK_NONBLOCK)) r=ipc_fcntl(fd,F_SETFL,O_NONBLOCK);
    if (r<0) { ipc_close(fd); return r; }
    return fd;
}
static long ipc_name(long n, int fd, struct sockaddr_un *name, socklen_t *len, int flags)
{
    int accept=n==SYS_accept || n==SYS_accept4;
    if (!accept && !name) return -EFAULT;
    if (name && !len) return -EFAULT;
    if (flags & ~(SOCK_CLOEXEC | SOCK_NONBLOCK)) return -EINVAL;
    struct ipc_un x={0};
    socklen_t size=sizeof x;
    long r=BSD(accept ? 30 : n==SYS_getpeername ? 31 : 32,fd,name ? &x : NULL,name ? &size : NULL,0,0,0);
    if (r<0) return r;
    if (name) {
        struct sockaddr_un out={.sun_family=AF_UNIX};
        size_t used=strnlen(x.path,sizeof x.path);
        memcpy(out.sun_path,x.path,used);
        size=2+used+(used!=0);
        memcpy(name,&out,*len<size ? *len : size);
        *len=size;
    }
    return accept ? ipc_flags(r,flags) : r;
}

static long ipc_call(long n, long a, long b, long c, long d, long e, long f)
{
    switch (n) {
    case SYS_fcntl: return ipc_fcntl(a, b, c);
    case SYS_dup: return darwin(41, a, 0, 0, 0, 0, 0);
    case SYS_dup2: return darwin(90, a, b, 0, 0, 0, 0);
    case SYS_dup3: {
        if (a == b || (c & ~O_CLOEXEC)) return -EINVAL;
        long fd = darwin(90, a, b, 0, 0, 0, 0);
        if (fd < 0 || !(c & O_CLOEXEC)) return fd;
        long r = ipc_fcntl(fd, F_SETFD, FD_CLOEXEC);
        if (r >= 0) return fd;
        ipc_close(fd);
        return r;
    }
    case SYS_socket:
        if (a!=AF_UNIX) return -EAFNOSUPPORT;
        return ipc_flags(BSD(97,a,b & ~(SOCK_CLOEXEC|SOCK_NONBLOCK),c,0,0,0),b);
    case SYS_bind: case SYS_connect: return ipc_address(n==SYS_bind,a,(void *)b,c);
    case SYS_listen: return BSD(106,a,b,0,0,0,0);
    case SYS_getsockname: case SYS_getpeername: case SYS_accept: case SYS_accept4:
        return ipc_name(n,a,(void *)b,(void *)c,n==SYS_accept4 ? d : 0);
    case SYS_socketpair: return ipc_socketpair(a, b, c, (int *)d);
    case SYS_sendmsg: case SYS_recvmsg:
        return ipc_message(a, (struct msghdr *)b, c, n == SYS_recvmsg);
    case SYS_sendto: case SYS_recvfrom:
        if (e || f) return -EOPNOTSUPP;
        return darwin(n == SYS_sendto ? 133 : 29, a, b, c, ipc_msg_flags(d), 0, 0);
    case SYS_shutdown: return darwin(134, a, b, 0, 0, 0, 0);
    case SYS_getsockopt: case SYS_setsockopt:
        return ipc_sockopt(n == SYS_getsockopt, a, b, c, d, e);
    case SYS_memfd_create: return a ? ipc_memfd(b) : -EFAULT;
    case SYS_fallocate: {
        /* Only emulate Weston's posix_fallocate on a new SHM object.
         * pshm_stat returns permissions without file type bits. Never
         * translate fallocate on an ordinary file to a truncation. */
        if (b || c) return -EOPNOTSUPP;
        if (d <= 0) return -EINVAL;
        struct { unsigned dev; unsigned short mode; char rest[138]; } stat64;
        long r = darwin(339, a, (long)&stat64, 0, 0, 0, 0);
        if (r < 0) return r;
        if (stat64.mode & 0170000) return -EOPNOTSUPP;
        return darwin(201, a, d, 0, 0, 0, 0);
    }
    default: return -ENOSYS;
    }
}
