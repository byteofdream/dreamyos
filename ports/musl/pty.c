/* libc entry points for XNU's cloned ptmx devices. Built as src/misc/pty.c. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <pty.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

hidden int __dreamy_tty_path(int, char *, size_t, int);

int posix_openpt(int flags)
{
    int fd=open("/dev/ptmx",flags);
    if (fd<0 && errno==ENOSPC) errno=EAGAIN;
    return fd;
}

int grantpt(int fd)
{
    return ioctl(fd,0x20007454,0); /* TIOCPTYGRANT sets owner and permissions */
}

int unlockpt(int fd)
{
    int unlock=0;
    return ioctl(fd,TIOCSPTLCK,&unlock);
}

int __ptsname_r(int fd, char *buf, size_t len)
{
    return __dreamy_tty_path(fd,buf,len,1);
}
weak_alias(__ptsname_r,ptsname_r);

int ttyname_r(int fd, char *buf, size_t len)
{
    if (!isatty(fd)) return errno;
    return __dreamy_tty_path(fd,buf,len,0);
}

int openpty(int *master, int *slave, char *name, const struct termios *tio,
            const struct winsize *ws)
{
    int m=posix_openpt(O_RDWR|O_NOCTTY);
    if (m<0) return -1;
    int state, s=-1;
    char path[128];
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE,&state);
    if (grantpt(m)<0 || unlockpt(m)<0) goto fail;
    int e=__ptsname_r(m,path,sizeof path);
    if (e) { errno=e; goto fail; }
    s=open(path,O_RDWR|O_NOCTTY);
    if (s<0 || (tio && tcsetattr(s,TCSANOW,tio)<0) ||
        (ws && ioctl(s,TIOCSWINSZ,ws)<0)) goto fail;
    if (name) strcpy(name,path);
    *master=m;
    *slave=s;
    pthread_setcancelstate(state,0);
    return 0;
fail:
    e=errno;
    if (s>=0) close(s);
    close(m);
    pthread_setcancelstate(state,0);
    errno=e;
    return -1;
}
