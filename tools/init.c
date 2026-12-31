/* Copyright (c) 2026 The prismxnu authors.
 * dreamyOS Mach-O PID 1. Supervise an isolated Weston/Wayland pair. */
#include "../ports/musl/loader.h"
#include "../ports/weston/display.h"

static void print(const char *s)
{
    long n=0;
    while (s[n]) n++;
    BSD(4,2,s,n,0,0,0);
}
static char *decimal(char *end, unsigned long number)
{
    *--end=0;
    do { *--end='0'+number%10; } while ((number/=10));
    return end;
}
static void report(const char *s,long value)
{
    char buf[24];
    print(s);
    if (value<0) print("-");
    print(decimal(buf+sizeof buf, value<0 ? -value : value));
    print("\n");
}
#ifdef DREAMY_WESTON
static struct dreamy_screen screen;
static char width[24],height[24],lp_threads[32];
static char *option(char *out,const char *prefix,unsigned value)
{
    char buf[16],*dest=out;
    while (*prefix) *dest++=*prefix++;
    char *s=decimal(buf+sizeof buf,value);
    do { *dest++=*s; } while (*s++);
    return out;
}
static void configure_renderer(void)
{
    /* Limit software raster workers to physical cores and keep large
     * machines from growing a full CPU-sized pool in every GL client. */
    static const char name[]="hw.physicalcpu";
    int cores=0;
    unsigned long len=sizeof cores;
    unsigned active=xnu_active_cpus(), workers=active;
    if (BSD(274,name,sizeof name-1,&cores,&len,0,0)==0 && len==sizeof cores &&
        cores>0 && (unsigned)cores<workers) workers=cores;
    if (workers>8) workers=8;
    option(lp_threads,"LP_NUM_THREADS=",workers);
    report("dreamyOS: active CPUs ",active);
    report("dreamyOS: llvmpipe workers ",workers);
}
enum renderer { GL_NATIVE, GL_128, PIXMAN };

static long spawn(int sockets[2],int client,enum renderer mode,int ready_read,int ready_write)
{
    long child;
    long pid=xnu_raw(2,0,0,0,0,0,0,&child);
    if (pid<0 || !child) return pid;
    if (!client) BSD(6,ready_read,0,0,0,0,0);
    BSD(6,sockets[!client],0,0,0,0,0);
    if (sockets[client]!=3) {
        if (BSD(90,sockets[client],3,0,0,0,0)<0) BSD(1,125,0,0,0,0,0);
        BSD(6,sockets[client],0,0,0,0,0);
    }
    char notify[40];
    const char *weston[]={"/usr/bin/weston","--backend=headless",
        mode==PIXMAN ? "--renderer=pixman" : "--renderer=gl",
        "--shell=kiosk","--no-config","--idle-time=0","--modules=dreamy.so",
        option(width,"--width=",screen.width),option(height,"--height=",screen.height),0};
    const char *desktop[]={"/usr/bin/dreamy-session",0};
    const char *env[]={client ? "WAYLAND_SOCKET=3" : "WAYLAND_SERVER_SOCKET=3",
        "PATH=/bin:/usr/bin:/usr/sbin", client ? "XDG_RUNTIME_DIR=/tmp/runtime" : "XDG_RUNTIME_DIR=/tmp/weston",
        "HOME=/tmp/home", "TZ=UTC",
        "SHELL=/bin/sh", client ? "USER=dreamy" : "USER=root", client ? "LOGNAME=dreamy" : "LOGNAME=root",
        "ENV=/etc/profile", "LANG=C.UTF-8", "XDG_SESSION_DESKTOP=cinnamon",
        "XDG_CURRENT_DESKTOP=X-Cinnamon", "DESKTOP_SESSION=cinnamon", "XDG_SESSION_TYPE=x11",
        "XDG_DATA_DIRS=/usr/share", client ? "GSETTINGS_BACKEND=dconf" : "GSETTINGS_BACKEND=memory",
        "GDK_BACKEND=x11", "DISPLAY=:0", "XCURSOR_THEME=Adwaita", "XCURSOR_SIZE=24",
        "QT_QPA_PLATFORM=xcb", "QT_PLUGIN_PATH=/usr/lib/qt6/plugins",
        "QT_QPA_PLATFORMTHEME=gtk3",
        "QT_X11_NO_MITSHM=1", "QT_XCB_GL_INTEGRATION=none",
        /* XNU shared-memory objects are non-executable. Use Qt's bytecode
         * interpreter for the JavaScript in KTextEditor indentation scripts. */
        "QV4_FORCE_INTERPRETER=1",
        "DBUS_SESSION_BUS_ADDRESS=unix:path=/tmp/runtime/bus", "NO_AT_BRIDGE=1", "GIO_USE_VFS=local",
        "LD_LIBRARY_PATH=/lib:/usr/lib:/usr/lib/weston", "LIBGL_ALWAYS_SOFTWARE=1",
        "GALLIUM_DRIVER=llvmpipe", lp_threads, "MESA_SHADER_CACHE_DISABLE=true",
        "LIBGL_DRIVERS_PATH=/usr/lib/dri", "XKB_CONFIG_ROOT=/usr/share/X11/xkb",
        client ? 0 : option(notify,"DREAMY_READY_FD=",ready_write),
        mode==GL_128 ? "LP_NATIVE_VECTOR_WIDTH=128" : mode==PIXMAN ? "DREAMY_PIXMAN=1" : 0,
        mode==GL_128 ? "GALLIUM_OVERRIDE_CPU_CAPS=sse4.1" : 0,0};
    if (client) {
        long error=BSD(59,desktop[0],desktop,env,0,0,0);
        report("dreamyOS: execve desktop error ",error);
    } else {
        long error=load_musl(weston,env);
        report("dreamyOS: cannot load musl, error ",error);
    }
    BSD(1,126,0,0,0,0,0);
    __builtin_unreachable();
}

/* Keep the Wayland peer in PID 1 until Weston has actually presented a frame.
 * EOF on the separate pipe also detects a crash inside EGL/LLVM initialization. */
static long start_weston(int sockets[2],enum renderer mode)
{
    long writefd;
    long readfd=xnu_raw(42,0,0,0,0,0,0,&writefd);
    if (readfd<0) { report("dreamyOS: ready pipe error ",readfd); return -1; }
    long pid=spawn(sockets,0,mode,readfd,writefd);
    BSD(6,writefd,0,0,0,0,0);
    if (pid<0) {
        BSD(6,readfd,0,0,0,0,0);
        report("dreamyOS: Weston fork error ",pid);
        return -1;
    }
    struct { int fd; short events,revents; } p={readfd,1,0}; /* POLLIN */
    long r;
    char ready=0;
    do { r=BSD(230,&p,1,60000,0,0,0); } while (r==-4);
    int timeout=r==0;
    if (r>0) {
        do { r=BSD(3,readfd,&ready,1,0,0,0); } while (r==-4);
    }
    BSD(6,readfd,0,0,0,0,0);
    if (r==1 && ready=='R') return pid;

    if (timeout || r!=0) BSD(37,pid,9,1,0,0,0);
    int status;
    do { r=BSD(7,pid,&status,0,0,0,0); } while (r==-4);
    BSD(54,0,DREAMY_TEXT,0,0,0,0);
    if (timeout) print("dreamyOS: Weston first frame timed out\n");
    if (r<0) report("dreamyOS: Weston wait error ",r);
    else if (status&127) report("dreamyOS: Weston startup signal ",status&127);
    else report("dreamyOS: Weston startup exit ",(status>>8)&255);
    return 0;
}
#ifdef DREAMY_TEST_RUNTIME
static void run_test(const char *test, const char *arg, const char *message)
{
    long child;
    long pid=xnu_raw(2,0,0,0,0,0,0,&child);
    if (pid<0) { report("runtime test: fork error ",pid); return; }
    if (child) {
        const char *args[]={test,arg,0};
        const char *env[]={"DREAMY_TEST=ok","PATH=/bin:/usr/bin","LANG=C","TZ=UTC",0};
        report("runtime test: execve error ",BSD(59,args[0],args,env,0,0,0));
        BSD(1,127,0,0,0,0,0);
        __builtin_unreachable();
    }
    int status;
    long r;
    do { r=BSD(7,pid,&status,0,0,0,0); } while (r==-4);
    report(message,r<0 ? r : status);
}
#endif
static void session(void)
{
    int sockets[2], status;
    long r=BSD(54,0,DREAMY_SCREEN,&screen,0,0,0);
    if (r<0) { report("dreamyOS: framebuffer unavailable, error ",r); return; }
    print("dreamyOS: starting Weston and Wayland desktop via musl on XNU\n");
    configure_renderer();
    /* Darwin termios64. Deliver individual keystrokes to the Weston seat. */
    struct { unsigned long in,out,control,local; unsigned char cc[20]; unsigned long speed[2]; } tty, saved;
    int restore=BSD(54,0,0x40487413,&tty,0,0,0)==0;
    if (restore) {
        saved=tty;
        tty.local &= ~0x198UL; /* ICANON | ISIG | ECHONL | ECHO */
        tty.in &= ~0x200UL; /* IXON */
        tty.cc[16]=1;
        tty.cc[17]=0;
        if (BSD(54,0,0x80487414,&tty,0,0,0)<0) print("dreamyOS: raw tty unavailable\n");
    }
    BSD(136,"/tmp/runtime",0700,0,0,0,0);
    BSD(136,"/tmp/weston",0700,0,0,0,0);
    long server=-1,client=-1;
    for (enum renderer mode=GL_NATIVE;mode<=PIXMAN;mode++) {
        if (mode==GL_128) print("dreamyOS: retrying Weston with 128-bit llvmpipe\n");
        if (mode==PIXMAN) print("dreamyOS: retrying Weston with Pixman\n");
        /* Never reuse a socket with protocol data from a failed compositor. */
        r=BSD(135,1,1,0,sockets,0,0);
        if (r<0) { report("dreamyOS: socketpair error ",r); break; }
        server=start_weston(sockets,mode);
        if (server>0) client=spawn(sockets,1,GL_NATIVE,-1,-1);
        BSD(6,sockets[0],0,0,0,0,0);
        BSD(6,sockets[1],0,0,0,0,0);
        if (server!=0) break;
    }
    if (server>0 && client<0) {
        report("dreamyOS: desktop fork error ",client);
        BSD(37,server,9,1,0,0,0);
    }
    while (server>0 || client>0) {
        long pid=BSD(7,-1,&status,0,0,0,0);
        if (pid==-4) continue;
        if (pid<0) break;
        if (pid==server) { server=-1; report("dreamyOS: Weston wait status ",status); }
        else if (pid==client) { client=-1; report("dreamyOS: desktop wait status ",status); }
        else continue; /* reaped an orphan of the terminal */
        if (server>0) BSD(37,server,9,1,0,0,0);
        if (client>0) BSD(37,client,9,1,0,0,0);
    }
    if (restore) BSD(54,0,0x80487414,&saved,0,0,0);
    BSD(54,0,DREAMY_TEXT,0,0,0,0);
}
#endif

__asm__(".globl _start\n_start:\n andq $-16,%rsp\n callq _init_main\n");
void init_main(void)
{
    long fd=BSD(5,"/dev/console",2,0,0,0,0);
    if (fd>=0) for (int i=0;i<3;i++) if (i!=fd) BSD(90,fd,i,0,0,0,0);
    if (fd>2) BSD(6,fd,0,0,0,0,0);
    report("\ndreamyOS: XNU init, pid ",BSD(20,0,0,0,0,0,0));
#ifdef DREAMY_WESTON
    /* Mount before dropping privileges or starting libgtop clients. */
    long proc_mount=BSD(167,"procfs","/proc",1|4|8,0,0,0);
    report("dreamyOS: mount /proc status ",proc_mount);
#ifdef DREAMY_TEST_RUNTIME
    run_test("/usr/bin/procfs-test", 0, "procfs-test: wait status " );
    run_test("/usr/bin/dyld-test", "hello", "dyld-test: wait status ");
    run_test("/usr/bin/musl-test", 0, "musl-test: wait status ");
    run_test("/usr/bin/threads-test", 0, "threads-test: wait status ");
    run_test("/usr/bin/pty-test", 0, "pty-test: wait status ");
    run_test("/bin/sh", "/usr/share/coreutils/test.sh", "shell-test: wait status ");
#endif
    session();
#endif
    print("dreamyOS: serial console echo ready\n");
    for (;;) {
        char buf[256];
        long n=BSD(3,0,buf,sizeof buf,0,0,0);
        if (n>0) BSD(4,1,buf,n,0,0,0);
        else if (n!=-4) BSD(230,0,0,1000,0,0,0);
    }
}
