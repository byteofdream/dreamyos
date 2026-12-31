/* musl uses Linux x86-64 termios and ioctl numbers even for Mach-O programs.
 * Translate at the libc boundary, leaving all line editing, job control and
 * packet delivery to XNU's tty and ptmx drivers. Included by syscall.c. */
#include <termios.h>
#include <stddef.h>

struct xnu_termios {
    unsigned long in, out, control, local;
    unsigned char cc[20];
    unsigned long ispeed, ospeed;
};
_Static_assert(sizeof(struct xnu_termios)==72, "XNU user_termios");
_Static_assert(sizeof(struct winsize)==8, "XNU winsize");

/* bsd/sys/termios.h. A bit at the same offset is not necessarily the
 * same option. Preserve Darwin-only bits and control characters on writes. */
struct tty_flag { unsigned musl, xnu; };
static const struct tty_flag tty_input[] = {
    {IGNBRK,1}, {BRKINT,2}, {IGNPAR,4}, {PARMRK,8}, {INPCK,0x10}, {ISTRIP,0x20},
    {INLCR,0x40}, {IGNCR,0x80}, {ICRNL,0x100}, {IXON,0x200}, {IXOFF,0x400},
    {IXANY,0x800}, {IMAXBEL,0x2000}, {IUTF8,0x4000}, {0}
};
static const struct tty_flag tty_output[] = {
    {OPOST,1}, {ONLCR,2}, {OCRNL,0x10}, {ONOCR,0x20}, {ONLRET,0x40},
    {OFILL,0x80}, {NL1,0x100}, {CR1,0x1000}, {CR2,0x2000}, {FF1,0x4000},
    {BS1,0x8000}, {VT1,0x10000}, {OFDEL,0x20000}, {0}
};
static const struct tty_flag tty_control[] = {
    {CS6,0x100}, {CS7,0x200}, {CSTOPB,0x400}, {CREAD,0x800}, {PARENB,0x1000},
    {PARODD,0x2000}, {HUPCL,0x4000}, {CLOCAL,0x8000}, {CRTSCTS,0x30000}, {0}
};
static const struct tty_flag tty_local[] = {
    {ECHOKE,1}, {ECHOE,2}, {ECHOK,4}, {ECHO,8}, {ECHONL,0x10}, {ECHOPRT,0x20},
    {ECHOCTL,0x40}, {ISIG,0x80}, {ICANON,0x100}, {IEXTEN,0x400}, {EXTPROC,0x800},
    {TOSTOP,0x400000}, {FLUSHO,0x800000}, {PENDIN,0x20000000}, {NOFLSH,0x80000000}, {0}
};
static const struct { unsigned char musl, xnu; } tty_chars[] = {
    {VEOF,0}, {VEOL,1}, {VEOL2,2}, {VERASE,3}, {VWERASE,4}, {VKILL,5}, {VREPRINT,6},
    {VINTR,8}, {VQUIT,9}, {VSUSP,10}, {VSTART,12}, {VSTOP,13}, {VLNEXT,14},
    {VDISCARD,15}, {VMIN,16}, {VTIME,17}
};
static const unsigned tty_rates[] = {
    0,50,75,110,134,150,200,300,600,1200,1800,2400,4800,9600,19200,38400,
    57600,115200,230400,460800,500000,576000,921600,1000000,1152000,1500000,
    2000000,2500000,3000000,3500000,4000000
};
static unsigned from_xnu_flags(unsigned long value, const struct tty_flag *map)
{
    unsigned flags=0;
    for (; map->musl; map++) if ((value & map->xnu)==map->xnu) flags |= map->musl;
    return flags;
}
static unsigned long to_xnu_flags(unsigned long original, unsigned value, const struct tty_flag *map)
{
    for (; map->musl; map++) {
        original &= ~(unsigned long)map->xnu;
        if (value & map->musl) original |= map->xnu;
    }
    return original;
}

static long tty_attributes(int fd, unsigned request, struct termios *t)
{
    struct xnu_termios x;
    if (!t) return -EFAULT;
    long result=BSD(54,fd,0x40487413,&x,0,0,0); /* TIOCGETA_64 */
    if (result<0) return result;
    if (request==TCGETS) {
        /* TCGETS can also be issued with the smaller kernel struct termios.
         * On x86-64 it ends after the first 19 control character slots. */
        memset(t,0,offsetof(struct termios,c_cc)+19);
        t->c_iflag=from_xnu_flags(x.in,tty_input);
        t->c_oflag=from_xnu_flags(x.out,tty_output);
        t->c_oflag|=x.out & 4 ? TAB3 : ((x.out>>10)&3)*TAB1;
        t->c_lflag=from_xnu_flags(x.local,tty_local);
        speed_t rate=B9600;
        for (unsigned i=0;i<sizeof tty_rates/sizeof *tty_rates;i++)
            if (tty_rates[i]==x.ospeed) rate=i<16 ? i : B57600+i-16;
        t->c_cflag=from_xnu_flags(x.control,tty_control) | rate;
    } else {
        unsigned rate=t->c_cflag & CBAUD;
        if (rate==CBAUDEX) return -EINVAL;
        x.ospeed=x.ispeed=tty_rates[rate<16 ? rate : 16+rate-B57600];
        x.in=to_xnu_flags(x.in,t->c_iflag,tty_input);
        x.out=to_xnu_flags(x.out,t->c_oflag,tty_output) & ~0xc04UL;
        unsigned tabs=t->c_oflag & TABDLY;
        x.out|=tabs==TAB3 ? 4 : (tabs/TAB1)<<10;
        x.control=to_xnu_flags(x.control,t->c_cflag,tty_control);
        x.local=to_xnu_flags(x.local,t->c_lflag,tty_local);
    }
    for (unsigned i=0;i<sizeof tty_chars/sizeof *tty_chars;i++) {
        unsigned l=tty_chars[i].musl, d=tty_chars[i].xnu;
        /* _POSIX_VDISABLE is NUL in musl and 0xff on XNU. VMIN/VTIME
         * are counts, including zero, rather than key bindings. */
        int binding=l!=VMIN && l!=VTIME;
        if (request==TCGETS) t->c_cc[l]=binding && x.cc[d]==255 ? 0 : x.cc[d];
        else x.cc[d]=binding && !t->c_cc[l] ? 255 : t->c_cc[l];
    }
    if (request==TCGETS) return 0;
    return BSD(54,fd,0x80487414u+(request-TCSETS),&x,0,0,0); /* TIOCSETA[_W,F] */
}

/* Return a libc error number to ttyname_r / ptsname_r. XNU's F_GETPATH
 * and TIOCPTYGNAME avoid /proc/self/fd and the Linux /dev/pts namespace. */
hidden int __dreamy_tty_path(int fd, char *buf, size_t len, int replica)
{
    char path[1024];
    long r=replica ? BSD(54,fd,0x40807453,path,0,0,0) : BSD(92,fd,50,path,0,0,0);
    if (r<0) return -r;
    size_t n=strnlen(path,replica ? 128 : sizeof path);
    if (n==(replica ? 128 : sizeof path)) return ENAMETOOLONG;
    if (!buf || n>=len) return ERANGE;
    memcpy(buf,path,n+1);
    return 0;
}

static int open_flags(int);
static long tty_ioctl(int fd, unsigned request, long arg)
{
    unsigned command;
    int value;
    switch (request) {
    case TCGETS: case TCSETS: case TCSETSW: case TCSETSF:
        return tty_attributes(fd,request,(void *)arg);
    case TIOCGWINSZ: command=0x40087468; break;
    case TIOCSWINSZ: command=0x80087467; break;
    case TIOCSCTTY: command=0x20007461; break;
    case TIOCNOTTY: command=0x20007471; break;
    case TIOCGPGRP: command=0x40047477; break;
    case TIOCSPGRP: command=0x80047476; break;
    case TIOCGSID: command=0x40047463; break;
    case TIOCEXCL: command=0x2000740d; break;
    case TIOCNXCL: command=0x2000740e; break;
    case TIOCPKT: command=0x80047470; break;
    case TIOCOUTQ: command=0x40047473; break;
    case TIOCSBRK: command=0x2000747b; break;
    case TIOCCBRK: command=0x2000747a; break;
    case TIOCMGET: command=0x4004746a; break;
    case TIOCMSET: command=0x8004746d; break;
    case TIOCMBIS: command=0x8004746c; break;
    case TIOCMBIC: command=0x8004746b; break;
    case TIOCGETD: command=0x4004741a; break;
    case TIOCSETD: command=0x8004741b; break;
    case FIOCLEX: command=0x20006601; break;
    case FIONCLEX: command=0x20006602; break;
    case FIONBIO: command=0x8004667e; break;
    case FIOASYNC: command=0x8004667d; break;
    case FIOSETOWN: command=0x8004667c; break;
    case FIOGETOWN: command=0x4004667b; break;
    case 0x20007454: command=request; break; /* TIOCPTYGRANT from grantpt() */
    case TIOCSPTLCK:
        if (!arg) return -EFAULT;
        if (*(int *)arg) return -ENOTSUP; /* XNU only supports unlocking */
        return BSD(54,fd,0x20007452,0,0,0,0);
    case TIOCGPTPEER: case TIOCGPTN: {
        char name[128];
        int err=__dreamy_tty_path(fd,name,sizeof name,1);
        if (err) return -err;
        if (request==TIOCGPTPEER) {
            if (arg & ~(O_ACCMODE|O_NOCTTY|O_CLOEXEC|O_NONBLOCK)) return -EINVAL;
            return BSD(5,name,open_flags(arg),0,0,0,0);
        }
        if (!arg) return -EFAULT;
        if (strncmp(name,"/dev/ttys",9) || strlen(name)!=12) return -ENOTTY;
        value=0;
        for (int i=9;i<12;i++) {
            if (name[i]<'0' || name[i]>'9') return -ENOTTY;
            value=value*10+name[i]-'0';
        }
        *(int *)arg=value;
        return 0;
    }
    case TCFLSH:
        if ((unsigned)arg>TCIOFLUSH) return -EINVAL;
        value=(int)arg+1;
        return BSD(54,fd,0x80047410,&value,0,0,0);
    case TCXONC: {
        static const unsigned flow[]={0x2000746f,0x2000746e,0x20007480,0x20007481};
        if ((unsigned)arg>TCION) return -EINVAL;
        return BSD(54,fd,flow[(unsigned)arg],0,0,0,0);
    }
    case TCSBRK: {
        long result=BSD(54,fd,0x2000745e,0,0,0,0); /* tcdrain */
        if (result<0 || (int)arg) return result;
        result=BSD(54,fd,0x2000747b,0,0,0,0);
        if (result<0) return result;
        BSD(230,0,0,250,0,0,0);
        return BSD(54,fd,0x2000747a,0,0,0,0);
    }
    default: return -ENOTTY;
    }
    return BSD(54,fd,command,arg,0,0,0);
}
