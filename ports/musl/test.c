/* Guest integration test. Run the Mach-O executable with its full path as
 * argv[0]. The second invocation receives a Wayland-style SHM descriptor. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/msg.h>
#include <sys/resource.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { \
    dprintf(2, "musl-test: line %d failed: %s (errno %d)\n", __LINE__, #expr, errno); \
    _exit(1); \
} } while (0)

/* XNU sends SIGBUS on a protection fault. Exercise the same fault-address
 * delivery that libwayland relies on for its SHM access guard. */
static void *volatile page;
static volatile sig_atomic_t handled;
static void on_bus(int sig, siginfo_t *info, void *context)
{
    if (handled || sig != SIGBUS || !context || info->si_addr != page ||
        mprotect(page, 4096, PROT_READ|PROT_WRITE)) _exit(2);
    handled = 1;
}

static void test_ipc(char *path, int receiver)
{
    char byte = 0;
    struct iovec iov = { &byte, 1 };
    union { struct cmsghdr align; char data[CMSG_SPACE(sizeof(int))]; } control = {0};
    struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1,
        .msg_control = control.data, .msg_controllen = sizeof control.data };
    int fd;
    if (receiver >= 0) {
        CHECK(recvmsg(receiver, &msg, MSG_CMSG_CLOEXEC) == 1 && byte == 'W');
        struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
        CHECK(c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS);
        CHECK(c->cmsg_len == CMSG_LEN(sizeof fd) && !(msg.msg_flags & MSG_CTRUNC));
        memcpy(&fd, CMSG_DATA(c), sizeof fd);
        CHECK(fcntl(fd, F_GETFD) == FD_CLOEXEC);
        struct sigaction action = { .sa_sigaction = on_bus, .sa_flags = SA_SIGINFO|SA_NODEFER };
        CHECK(sigaction(SIGBUS, &action, NULL) == 0);
        page = mmap(NULL, 4096, PROT_NONE, MAP_SHARED, fd, 0);
        volatile int *pixel = page;
        CHECK(pixel != MAP_FAILED && *pixel == 41 && handled);
        *pixel = 42;
        return;
    }

    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM|SOCK_CLOEXEC, 0, sv) == 0);
    struct ucred peer;
    socklen_t size = sizeof peer;
    CHECK(getsockopt(sv[0], SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0);
    CHECK(size == sizeof peer && peer.uid == geteuid() && peer.pid == getpid());
    CHECK(fcntl(sv[1], F_SETFD, 0) == 0);
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        char number[16];
        snprintf(number, sizeof number, "%d", sv[1]);
        char *args[] = { path, "child", number, NULL };
        char *env[] = { "DREAMY_MUSL_TEST=ipc", NULL };
        CHECK(execve(path, args, env) == 0);
    }
    CHECK(close(sv[1]) == 0);
    fd = memfd_create("musl-test", MFD_CLOEXEC);
    CHECK(fd >= 0 && ftruncate(fd, 4096) == 0);
    int *pixel = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(pixel != MAP_FAILED);
    *pixel = 41;
    /* Qt QV4 uses a private writable memfd for its JavaScript stack. */
    int *priv = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_PRIVATE, fd, 0);
    CHECK(priv != MAP_FAILED && *priv == 41);
    *priv = 99;
    CHECK(*pixel == 41 && *priv == 99);
    CHECK(munmap(priv, 4096) == 0);
    byte = 'W';
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof fd);
    memcpy(CMSG_DATA(c), &fd, sizeof fd);
    CHECK(sendmsg(sv[0], &msg, MSG_NOSIGNAL) == 1);
    CHECK(close(fd) == 0 && close(sv[0]) == 0);
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    CHECK(*pixel == 42 && munmap(pixel, 4096) == 0);
}

static void test_messages(void)
{
    int q = msgget(IPC_PRIVATE, IPC_CREAT|0600);
    CHECK(q >= 0);
    struct msqid_ds st;
    CHECK(msgctl(q, IPC_STAT, &st) == 0 && st.msg_qnum == 0 && st.msg_qbytes >= 32);
    CHECK(st.msg_perm.uid == geteuid() && (st.msg_perm.mode & 0777) == 0600);
    st.msg_qbytes = 32;
    st.msg_perm.mode = 0640;
    CHECK(msgctl(q, IPC_SET, &st) == 0);

    struct message { long type; char text[16]; } m;
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        struct message entries[] = {{7, "first"}, {3, "second"}, {3, "third"}, {9, "last"}};
        for (unsigned i = 0; i < sizeof entries / sizeof entries[0]; i++)
            CHECK(msgsnd(q, &entries[i], 8, IPC_NOWAIT) == 0);
        CHECK(msgsnd(q, &entries[0], 1, IPC_NOWAIT) == -1 && errno == EAGAIN);
        _exit(0);
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    CHECK(msgctl(q, IPC_STAT, &st) == 0 && st.msg_qnum == 4 && st.msg_lspid == child);
    CHECK(st.msg_qbytes == 32 && st.msg_cbytes == 32 && (st.msg_perm.mode & 0777) == 0640);
    CHECK(msgrcv(q, &m, 8, -2, IPC_NOWAIT) == -1 && errno == ENOMSG);
    CHECK(msgrcv(q, &m, 8, -7, IPC_NOWAIT) == 8 && m.type == 3 && !strcmp(m.text, "second"));
    CHECK(msgrcv(q, &m, 8, LONG_MIN, IPC_NOWAIT) == 8 && m.type == 3 && !strcmp(m.text, "third"));
    CHECK(msgrcv(q, &m, 2, 9, IPC_NOWAIT) == -1 && errno == E2BIG);
    CHECK(msgrcv(q, &m, 2, 7, IPC_NOWAIT|MSG_EXCEPT|MSG_NOERROR) == 2);
    CHECK(m.type == 9 && !memcmp(m.text, "la", 2));
    CHECK(msgrcv(q, &m, 8, 0, IPC_NOWAIT) == 8 && m.type == 7 && !strcmp(m.text, "first"));
    CHECK(msgctl(q, IPC_STAT, &st) == 0 && !st.msg_qnum && !st.msg_cbytes && st.msg_lrpid == getpid());
    CHECK(msgctl(q, IPC_RMID, NULL) == 0);
    CHECK(msgctl(q, IPC_STAT, &st) == -1 && errno == EINVAL);
    puts("musl-test: System V message queues OK");
}

static volatile sig_atomic_t caught;
static void on_int(int sig)
{
    if (raise(SIGUSR2) == 0) caught = sig;
}

static void watch(int ep, int fd)
{
    struct epoll_event ev = { .events = EPOLLIN, .data.fd = fd };
    CHECK(epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev) == 0);
}

static void ready(int ep, int fd)
{
    struct epoll_event ev;
    CHECK(epoll_wait(ep, &ev, 1, 1000) == 1 && (ev.events & EPOLLIN) && ev.data.fd == fd);
}

static void test_events(void)
{
    int ep = epoll_create1(EPOLL_CLOEXEC);
    int counter = eventfd(0, EFD_CLOEXEC|EFD_NONBLOCK);
    int alias = fcntl(counter, F_DUPFD_CLOEXEC, 3);
    CHECK(ep >= 0 && counter >= 0 && alias >= 0);
    watch(ep, alias);
    uint64_t n = 2;
    CHECK(write(counter, &n, sizeof n) == sizeof n);
    ready(ep, alias);
    CHECK(read(alias, &n, sizeof n) == sizeof n && n == 2);
    CHECK(read(counter, &n, sizeof n) < 0 && errno == EAGAIN);

    int p[2];
    char byte;
    CHECK(pipe(p) == 0 && p[0] != p[1]);
    struct pollfd pipe_in = { .fd = p[0], .events = POLLIN };
    struct timespec delay = { .tv_nsec = 500000 };
    CHECK(ppoll(&pipe_in, 1, &delay, NULL) == 0 && !pipe_in.revents);
    delay.tv_nsec = 1000000000;
    CHECK(ppoll(&pipe_in, 1, &delay, NULL) == -1 && errno == EINVAL);
    delay = (struct timespec){ .tv_sec = -1 };
    CHECK(ppoll(&pipe_in, 1, &delay, NULL) == -1 && errno == EINVAL);
    watch(ep, p[0]);
    CHECK(write(p[1], "x", 1) == 1);
    delay.tv_sec = INT64_MAX;
    CHECK(ppoll(&pipe_in, 1, &delay, NULL) == 1 && (pipe_in.revents & POLLIN));
    CHECK(ppoll(&pipe_in, 1, NULL, NULL) == 1 && (pipe_in.revents & POLLIN));
#ifdef __dreamyOS__
    sigset_t empty;
    sigemptyset(&empty);
    CHECK(ppoll(&pipe_in, 1, NULL, &empty) == -1 && errno == ENOSYS);
#endif
    ready(ep, p[0]);
    CHECK(read(p[0], &byte, 1) == 1 && byte == 'x');
    CHECK(close(p[1]) == 0 && read(p[0], &byte, 1) == 0 && close(p[0]) == 0);

    int timer = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC|TFD_NONBLOCK);
    CHECK(timer >= 0);
    watch(ep, timer);
    struct itimerspec t = { .it_value.tv_nsec = 10000000 };
    CHECK(timerfd_settime(timer, 0, &t, NULL) == 0);
    ready(ep, timer);
    CHECK(read(timer, &n, sizeof n) == sizeof n && n == 1);

    /* Weston redirects SIGINT to a blocked SIGUSR2 watched by libwayland. */
    sigset_t mask, old;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR2);
    CHECK(sigprocmask(SIG_BLOCK, &mask, &old) == 0);
    int sfd = signalfd(-1, &mask, SFD_CLOEXEC|SFD_NONBLOCK);
    CHECK(sfd >= 0);
    watch(ep, sfd);
    struct sigaction action = { .sa_handler = on_int }, before;
    CHECK(sigaction(SIGINT, &action, &before) == 0);
    CHECK(kill(getpid(), SIGINT) == 0 && caught == SIGINT);
    ready(ep, sfd);
    struct signalfd_siginfo info;
    CHECK(read(sfd, &info, sizeof info) == sizeof info && info.ssi_signo == SIGUSR2);
    CHECK(sigaction(SIGINT, &before, NULL) == 0 && sigprocmask(SIG_SETMASK, &old, NULL) == 0);
    CHECK(close(ep) == 0 && close(sfd) == 0 && close(timer) == 0);
    CHECK(close(alias) == 0 && close(counter) == 0);
}

static void test_accounting(void)
{
    struct rusage ru, children;
    struct timespec cpu;
    clockid_t id;
    CHECK(getrusage(RUSAGE_SELF, &ru) == 0 && ru.ru_maxrss > 0);
    CHECK((unsigned long)ru.ru_utime.tv_usec < 1000000 && (unsigned long)ru.ru_stime.tv_usec < 1000000);
    CHECK(getrusage(RUSAGE_THREAD, &ru) == 0);
    CHECK(clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu) == 0 && (unsigned long)cpu.tv_nsec < 1000000000);
    CHECK(clock_getcpuclockid(getpid(), &id) == 0 && clock_gettime(id, &cpu) == 0);

    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        CHECK(signal(SIGUSR1, SIG_DFL) != SIG_ERR);
        CHECK(kill(getpid(), SIGSTOP) == 0);
        sleep(5); /* Keep the continued child alive until the parent reaps it. */
        _exit(1);
    }
    int status;
    CHECK(waitpid(child, &status, WUNTRACED) == child && WIFSTOPPED(status) && WSTOPSIG(status) == SIGSTOP);
    siginfo_t info = { .si_signo = SIGCHLD, .si_pid = child };
    CHECK(waitid(P_PID, child, &info, WEXITED|WNOHANG) == 0 && !info.si_pid && !info.si_signo);
    ru.ru_maxrss = -1;
    CHECK(wait4(child, &status, WNOHANG, &ru) == 0 && WIFSTOPPED(status) && ru.ru_maxrss == -1);
    CHECK(kill(child, SIGCONT) == 0);
    CHECK(waitpid(child, &status, WCONTINUED) == child && WIFCONTINUED(status));
    CHECK(kill(child, SIGUSR1) == 0);
    CHECK(waitid(P_PID, child, &info, WEXITED|WNOWAIT) == 0 && info.si_pid == child);
    CHECK(info.si_signo == SIGCHLD && info.si_code == CLD_KILLED && info.si_status == SIGUSR1);
    CHECK(wait4(child, &status, 0, &ru) == child);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGUSR1 && ru.ru_maxrss >= 0);
    CHECK(getrusage(RUSAGE_CHILDREN, &children) == 0 && children.ru_maxrss >= ru.ru_maxrss);

    child = fork();
    CHECK(child >= 0);
    if (!child) _exit(30); /* Darwin SIGUSR1 has the same number. */
    CHECK(waitid(P_ALL, 0, &info, WEXITED|WNOWAIT) == 0 && info.si_pid == child);
    CHECK(info.si_code == CLD_EXITED && info.si_status == 30);
    CHECK(waitid(P_PID, child, &info, WEXITED) == 0 && info.si_status == 30);
    CHECK(waitpid(child, NULL, WNOHANG) == -1 && errno == ECHILD);
    puts("musl-test: process clocks, wait status and resource usage OK");
}

static void test_memory_info(void)
{
    struct sysinfo info;
    memset(&info,0xa5,sizeof info);
    CHECK(sysinfo(&info)==0 && info.mem_unit>0 && info.totalram>0);
    CHECK(info.totalram<=UINT64_MAX/info.mem_unit);
    uint64_t total=(uint64_t)info.totalram*info.mem_unit;
    CHECK(info.freeram<=info.totalram && info.bufferram<=info.totalram-info.freeram);
    long page_size=sysconf(_SC_PAGESIZE);
    long physical=sysconf(_SC_PHYS_PAGES);
    long available=sysconf(_SC_AVPHYS_PAGES);
    CHECK(page_size>0 && physical>0 && (uint64_t)physical==total/page_size);
    CHECK(available>=0 && available<=physical);
#ifdef __dreamyOS__
    CHECK(info.mem_unit==1 && !info.sharedram && !info.bufferram);
    CHECK(!info.totalswap && !info.freeswap && !info.totalhigh && !info.freehigh);
    CHECK(!info.loads[0] && !info.loads[1] && !info.loads[2] && !info.procs && !info.pad);
    /* Include ABI padding in the initialization check, and verify that the
     * syscall does not overwrite musl's extra public reserved space. */
    const unsigned char *bytes=(const void *)&info;
    for (unsigned i=84;i<88;i++) CHECK(bytes[i]==0);
    for (unsigned i=108;i<112;i++) CHECK(bytes[i]==0);
    for (unsigned i=112;i<sizeof info;i++) CHECK(bytes[i]==0xa5);
#endif
    errno=0;
    CHECK(sysinfo(NULL)==-1 && errno==EFAULT);
    puts("musl-test: sysinfo and physical memory pages OK");
}

static void test_directory(void)
{
    char cwd[128];
    CHECK(chdir("/usr") == 0 && getcwd(cwd, sizeof cwd) && !strcmp(cwd, "/usr"));
    DIR *dir = opendir(".");
    CHECK(dir);
    int bin = 0, lib = 0;
    errno = 0;
    for (struct dirent *entry; (entry = readdir(dir)); ) {
        if (!strcmp(entry->d_name, "bin")) bin++;
        if (!strcmp(entry->d_name, "lib")) lib++;
    }
    CHECK(!errno && bin == 1 && lib == 1 && closedir(dir) == 0);
    struct statx sx = {0};
    int flags = AT_EMPTY_PATH | AT_NO_AUTOMOUNT;
    CHECK(statx(AT_FDCWD, "", flags, STATX_TYPE, &sx) == 0 && S_ISDIR(sx.stx_mode));
    int fd = open("lib/qt6/plugins/platforms/libqxcb.so", O_RDONLY);
    CHECK(fd >= 0 && statx(fd, "", flags, STATX_ALL, &sx) == 0);
    CHECK((sx.stx_mask & STATX_SIZE) && sx.stx_size >= 4);
    void *plugin = mmap(NULL, sx.stx_size, PROT_READ, MAP_SHARED, fd, 0);
    CHECK(plugin != MAP_FAILED && !memcmp(plugin, "\177ELF", 4));
    CHECK(munmap(plugin, sx.stx_size) == 0 && close(fd) == 0);
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "child")) {
        const char *mode = getenv("DREAMY_MUSL_TEST");
        CHECK(mode && !strcmp(mode, "ipc") && atoi(argv[2]) >= 3);
        test_ipc(argv[0], atoi(argv[2]));
        return 0;
    }
    CHECK(argc == 1 && argv[0][0] == '/');
    test_events();
    test_ipc(argv[0], -1);
    test_messages();
    test_accounting();
    test_memory_info();
    test_directory();
    puts("musl-test: IPC, events, signals, execve and directories OK");
    return 0;
}
