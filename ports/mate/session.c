/* Supervise a rootful Xwayland as Weston's Wayland client. The MATE
 * components share the X display and the user's private D-Bus socket. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include "../weston/display.h"
#include <sys/wait.h>
#include <unistd.h>

static pid_t spawn(char *const *argv)
{
    pid_t pid=fork();
    if (pid<0) { perror("mate: fork"); exit(1); }
    if (!pid) {
        execvp(argv[0],argv);
        perror(argv[0]);
        _exit(127);
    }
    fprintf(stderr,"mate: started %s [%d]\n",argv[0],pid);
    return pid;
}
#define start(...) spawn((char *const []){__VA_ARGS__,NULL})

static int directory(const char *path, mode_t mode)
{
    if (mkdir(path,mode)<0 && errno!=EEXIST) return -1;
    return chmod(path,mode);
}

int main(void)
{
    struct dreamy_screen screen;
    if (ioctl(0,DREAMY_SCREEN,&screen)<0) { perror("mate: screen"); return 1; }
    /* Keep the shared X and ICE socket directories root-owned. The MATE
     * panel only registers with the session manager as a regular user. */
    umask(0022);
    if (directory("/tmp/.X11-unix",01777) || directory("/tmp/.ICE-unix",01777) ||
        chown("/tmp/runtime",1000,1000) || setgroups(0,NULL) || setgid(1000) || setuid(1000)) {
        perror("mate: start desktop user");
        return 1;
    }
    if (directory("/tmp/home",0700) || directory("/tmp/home/Desktop",0755) ||
        directory("/tmp/xkb",0700) || chdir("/tmp/home")) {
        perror("mate: create home");
        return 1;
    }
    int fds[2];
    if (pipe(fds)<0) { perror("displayfd"); return 1; }
    fcntl(fds[0],F_SETFD,FD_CLOEXEC);
    char displayfd[24];
    snprintf(displayfd,sizeof displayfd,"%d",fds[1]);
    char geometry[32];
    snprintf(geometry,sizeof geometry,"%ux%u",screen.width,screen.height);
    pid_t x=start("Xwayland",":0","-fullscreen","-geometry",geometry,"-dpi","96","-shm","-nolisten","tcp","-noreset",
        "-nolock","-displayfd",displayfd,"-extension","MIT-SHM");
    close(fds[1]);
    close(3);
    unsetenv("WAYLAND_SOCKET");
    struct pollfd pfd={fds[0],POLLIN,0};
    /* Some servers write the number and the newline separately. */
    char digit=0;
    while (poll(&pfd,1,90000)>0 && read(fds[0],&digit,1)==1 && digit!='\n') {}
    if (digit!='\n') {
        int status=0;
        waitpid(x,&status,WNOHANG);
        fprintf(stderr,"mate: Xwayland did not become ready, status %d\n",status);
        return 1;
    }
    close(fds[0]);
    fprintf(stderr,"mate: Xwayland ready on :0\n");
    pid_t bus=start("dbus-daemon","--session","--nofork","--nopidfile","--address=unix:path=/tmp/runtime/bus");
    for (int i=0;i<300 && access("/tmp/runtime/bus",F_OK);i++) usleep(20000);
    if (access("/tmp/runtime/bus",F_OK)) { perror("mate: session bus"); return 1; }
    /* Keep the bus daemon on local VFS to avoid recursively activating GVfs. */
    if (setenv("GIO_USE_VFS","gvfs",1)<0) { perror("mate: GVfs"); return 1; }
    if (access("/usr/share/mate/test.sh",R_OK)==0)
        start("/bin/sh","/usr/share/mate/test.sh");
    /* MATE manages the desktop components. Weston already verifies llvmpipe
     * and Xwayland uses shared memory, so a GLX probe isn't needed here. */
    pid_t manager=start("mate-session","--failsafe","--disable-acceleration-check");
    for (;;) {
        int status;
        pid_t pid=waitpid(-1,&status,0);
        if (pid<0 && errno==EINTR) continue;
        if (pid<0) return 1;
        fprintf(stderr,"mate: process %d exited, status %d\n",pid,status);
        if (pid==x || pid==bus || pid==manager) return pid==manager && status==0 ? 0 : 1;
    }
}
