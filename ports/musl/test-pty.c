/* Exercise the same PTY lifecycle as a terminal emulator. This test can
 * also be built on the host with cc test-pty.c -lutil. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pty.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { \
    dprintf(2,"pty-test: line %d failed: %s (errno %d)\n",__LINE__,#expr,errno); \
    _exit(1); \
} } while (0)

static void expect(int fd, const char *data, size_t n)
{
    while (n) {
        char buf[128];
        struct pollfd p={fd,POLLIN,0};
        CHECK(poll(&p,1,5000)>0 && (p.revents & POLLIN));
        ssize_t count=read(fd,buf,n<sizeof buf ? n : sizeof buf);
        CHECK(count>0 && !memcmp(buf,data,count));
        n-=count;
        data+=count;
    }
}

int main(void)
{
    struct rlimit files, check;
    CHECK(prlimit(0,RLIMIT_NOFILE,NULL,&files)==0);
    CHECK(files.rlim_cur>2 && files.rlim_cur<=files.rlim_max && files.rlim_max<=INT_MAX);
    CHECK(getrlimit(RLIMIT_NOFILE,&check)==0 && check.rlim_max==files.rlim_max);
    int master=posix_openpt(O_RDWR|O_NOCTTY|O_CLOEXEC);
    CHECK(master>=0 && (fcntl(master,F_GETFD)&FD_CLOEXEC));
    CHECK(grantpt(master)==0 && unlockpt(master)==0);
    char name[128], actual[128];
    CHECK(ptsname_r(master,name,2)==ERANGE);
    CHECK(ptsname_r(master,name,sizeof name)==0 && !strncmp(name,"/dev/",5));
    CHECK(ptsname(master) && !strcmp(ptsname(master),name));
    /* VTE configures the terminal on the master before the child opens
     * the replica. ttyopen must retain those settings across the fork. */
    struct termios saved, raw, got;
    struct winsize size={.ws_row=31,.ws_col=94,.ws_xpixel=846,.ws_ypixel=620}, result;
    CHECK(ioctl(master,TIOCSWINSZ,&size)==0 && tcgetattr(master,&saved)==0);
    saved.c_iflag|=IUTF8;
    CHECK(tcsetattr(master,TCSANOW,&saved)==0);
    int slave=open(name,O_RDWR|O_NOCTTY);
    CHECK(slave>=0 && isatty(slave) && isatty(master));
    CHECK(ttyname_r(slave,actual,sizeof actual)==0 && !strcmp(name,actual));
    CHECK(ttyname_r(slave,actual,2)==ERANGE);
    CHECK(ioctl(slave,TIOCGWINSZ,&result)==0 && !memcmp(&size,&result,sizeof size));
    CHECK(tcgetattr(slave,&saved)==0 && (saved.c_iflag&IUTF8));
    raw=saved;
    cfmakeraw(&raw);
    raw.c_iflag|=IUTF8;
    raw.c_cc[VINTR]=0;
    raw.c_cc[VERASE]=8;
    raw.c_cc[VMIN]=1;
    raw.c_cc[VTIME]=0;
    CHECK(cfsetospeed(&raw,B115200)==0 && tcsetattr(slave,TCSANOW,&raw)==0);
    CHECK(tcgetattr(master,&got)==0 && cfgetospeed(&got)==B115200);
    CHECK(!(got.c_lflag&(ECHO|ICANON|ISIG|IEXTEN)) && !(got.c_oflag&OPOST));
    CHECK((got.c_iflag&IUTF8) && got.c_cc[VINTR]==0 && got.c_cc[VERASE]==8);
    CHECK(got.c_cc[VMIN]==1 && got.c_cc[VTIME]==0);
    const char bytes[]={0,'\n','\r',3,127};
    CHECK(write(master,bytes,sizeof bytes)==sizeof bytes);
    expect(slave,bytes,sizeof bytes);
    CHECK(write(slave,bytes,sizeof bytes)==sizeof bytes);
    expect(master,bytes,sizeof bytes);
    CHECK(tcdrain(slave)==0 && tcflush(slave,TCIOFLUSH)==0);
    CHECK(tcsetattr(slave,TCSADRAIN,&saved)==0);
    CHECK(close(slave)==0 && close(master)==0);

    saved.c_iflag|=ICRNL;
    saved.c_oflag|=ONLCR|OPOST;
    saved.c_lflag=(saved.c_lflag|ISIG|ICANON)&~(ECHO|ECHONL);
    CHECK(openpty(&master,&slave,name,&saved,&size)==0);
    CHECK(ioctl(master,TIOCGWINSZ,&result)==0 && !memcmp(&size,&result,sizeof size));
    size.ws_col=136;
    CHECK(ioctl(master,TIOCSWINSZ,&size)==0);
    CHECK(ioctl(slave,TIOCGWINSZ,&result)==0 && result.ws_col==136);
    CHECK(tcsetattr(slave,TCSAFLUSH,&saved)==0);
    CHECK(write(master,"ok\r",3)==3);
    expect(slave,"ok\n",3);
    CHECK(write(slave,"ok\n",3)==3);
    expect(master,"ok\r\n",4);
    CHECK(close(slave)==0 && close(master)==0);
    puts("pty-test: ptmx, ttyname, raw and canonical I/O, window size OK");

    pid_t pid=forkpty(&master,NULL,&saved,&size);
    CHECK(pid>=0);
    if (!pid) {
        CHECK(isatty(0) && isatty(1) && isatty(2));
        CHECK(tcgetsid(0)==getpid() && tcgetpgrp(0)==getpgrp());
        CHECK(tcsetpgrp(0,getpgrp())==0);
        CHECK(ioctl(1,TIOCGWINSZ,&result)==0 && result.ws_col==136);
        execl("/bin/sh","sh","-c","read value; printf 'got %s\\n' \"$value\"",(char *)NULL);
        _exit(126);
    }
    CHECK(write(master,"dreamyOS\n",9)==9);
    expect(master,"got dreamyOS\r\n",14);
    int status;
    CHECK(waitpid(pid,&status,0)==pid && !status);
    CHECK(close(master)==0);
    puts("pty-test: forkpty, controlling terminal and shell OK");
    return 0;
}
