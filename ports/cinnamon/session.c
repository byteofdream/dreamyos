/* Supervise a rootful Xwayland as Weston's Wayland client. The Cinnamon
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
    if (pid<0) { perror("cinnamon: fork"); exit(1); }
    if (!pid) {
        execvp(argv[0],argv);
        perror(argv[0]);
        _exit(127);
    }
    fprintf(stderr,"cinnamon: started %s [%d]\n",argv[0],pid);
    return pid;
}
#define start(...) spawn((char *const []){__VA_ARGS__,NULL})

static int directory(const char *path, mode_t mode)
{
    if (mkdir(path,mode)<0 && errno!=EEXIST) return -1;
    return chmod(path,mode);
}

static int seed_terminal_config(void)
{
    const char *target="/tmp/home/.config/kitty/kitty.conf";
    if (directory("/tmp/home/.config",0700) || directory("/tmp/home/.config/kitty",0700)) return -1;
    FILE *out=fopen(target,"wx");
    if (!out) return errno==EEXIST ? 0 : -1;
    FILE *in=fopen("/etc/xdg/kitty/kitty.conf","r");
    if (!in) { fclose(out); unlink(target); return -1; }
    char block[1024];
    size_t size;
    int error=0;
    while ((size=fread(block,1,sizeof block,in)))
        if (fwrite(block,1,size,out)!=size) { error=1; break; }
    error|=ferror(in);
    fclose(in);
    error|=fclose(out)!=0;
    if (error) unlink(target);
    return error ? -1 : 0;
}

int main(void)
{
    struct dreamy_screen screen;
    if (ioctl(0,DREAMY_SCREEN,&screen)<0) { perror("cinnamon: screen"); return 1; }
    /* Keep the shared X and ICE socket directories root-owned. The Cinnamon
     * panel only registers with the session manager as a regular user. */
    umask(0022);
    unsetenv("TZ");
    setenv("DBUS_SYSTEM_BUS_ADDRESS","unix:path=/tmp/runtime/system-bus",1);
    start("/usr/libexec/dreamy-timedated");
    for (int i=0;i<100 && access("/tmp/dreamyos-time/ready",F_OK);i++) usleep(20000);
    if (access("/tmp/dreamyos-time/ready",F_OK)) { perror("cinnamon: timezone data"); return 1; }
    if (directory("/tmp/.X11-unix",01777) || directory("/tmp/.ICE-unix",01777) ||
        chown("/tmp/runtime",1000,1000) || setgroups(0,NULL) || setgid(1000) || setuid(1000)) {
        perror("cinnamon: start desktop user");
        return 1;
    }
    if (directory("/tmp/home",0700) || directory("/tmp/home/Desktop",0755) ||
        directory("/tmp/xkb",0700) || chdir("/tmp/home")) {
        perror("cinnamon: create home");
        return 1;
    }
    if (seed_terminal_config()) { perror("cinnamon: terminal config"); return 1; }
    setenv("QT_QPA_PLATFORMTHEME","dreamyos",1);
    setenv("XCURSOR_THEME","Adwaita",1);
    setenv("XCURSOR_SIZE","24",1);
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
        fprintf(stderr,"cinnamon: Xwayland did not become ready, status %d\n",status);
        return 1;
    }
    close(fds[0]);
    fprintf(stderr,"cinnamon: Xwayland ready on :0\n");
    /* Xwayland exposes emulated modes up to 5K. Use the GOP mode before
     * Muffin snapshots the monitor configuration and the pointer scale. */
    pid_t mode=start("xrandr","--size",geometry);
    int mode_status=0;
    setenv("DREAMY_SCREEN_SIZE",geometry,1);
    while (waitpid(mode,&mode_status,0)<0 && errno==EINTR) {}
    if (mode_status) {
        fprintf(stderr,"cinnamon: cannot select GOP X11 mode %s, status %d\n",geometry,mode_status);
        return 1;
    }
    fprintf(stderr,"cinnamon: selected X11 mode %s\n",geometry);
    pid_t bus=start("dbus-daemon","--session","--nofork","--nopidfile","--address=unix:path=/tmp/runtime/bus");
    for (int i=0;i<300 && access("/tmp/runtime/bus",F_OK);i++) usleep(20000);
    if (access("/tmp/runtime/bus",F_OK)) { perror("cinnamon: session bus"); return 1; }
    /* Keep the bus daemon on local VFS to avoid recursively activating GVfs. */
    if (setenv("GIO_USE_VFS","gvfs",1)<0) { perror("cinnamon: GVfs"); return 1; }
    setenv("DBUS_SYSTEM_BUS_ADDRESS","unix:path=/tmp/runtime/system-bus",1);
    pid_t system_bus=start("dbus-daemon","--config-file=/etc/dbus-1/dreamyos-system.conf","--nofork","--nopidfile");
    for (int i=0;i<300 && access("/tmp/runtime/system-bus",F_OK);i++) usleep(20000);
    if (access("/tmp/runtime/system-bus",F_OK)) { perror("cinnamon: system bus"); return 1; }
    /* The session owns Muffin, settings daemons and Nemo on the X display. */
    setenv("PATH","/bin:/usr/bin:/usr/sbin:/usr/libexec",1);
    setenv("ICU_DATA","/usr/share/icu/78.3",1);
    if (access("/usr/share/cinnamon/test.sh",R_OK)==0)
        start("/bin/sh","/usr/share/cinnamon/test.sh");
    pid_t manager=start("cinnamon-session","--session=cinnamon","--failsafe");
    /* Muffin selects the largest emulated mode during its first monitor
     * probe. Apply the GOP mode again after it owns the desktop bus name. */
    pid_t shell_ready=start("gdbus","wait","--session","--timeout=30","org.Cinnamon");
    int ready_status=0;
    while (waitpid(shell_ready,&ready_status,0)<0 && errno==EINTR) {}
    if (ready_status) return 1;
    mode=start("xrandr","--size",geometry);
    while (waitpid(mode,&mode_status,0)<0 && errno==EINTR) {}
    if (mode_status) return 1;
    fprintf(stderr,"cinnamon: desktop X11 mode %s ready\n",geometry);
    start("kitty","--title","dreamyOS Terminal");
    for (;;) {
        int status;
        pid_t pid=waitpid(-1,&status,0);
        if (pid<0 && errno==EINTR) continue;
        if (pid<0) return 1;
        fprintf(stderr,"cinnamon: process %d exited, status %d\n",pid,status);
        if (pid==x || pid==bus || pid==system_bus || pid==manager) return pid==manager && status==0 ? 0 : 1;
    }
}
