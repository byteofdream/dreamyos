/* Weston/Wayland's Linux event loop on Darwin kqueue. Each emulated fd is
 * a real kqueue, so poll and a parent kqueue can monitor it just like a
 * socket. Threads and dup() aliases share the process's registration tables. */
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <sys/syscall.h>
#include <errno.h>
#include <limits.h>
#include <string.h>
#include <time.h>

enum {
    KQ_READ = -1, KQ_WRITE = -2, KQ_SIGNAL = -6, KQ_TIMER = -7, KQ_USER = -10,
    KQ_ADD = 1, KQ_DELETE = 2, KQ_ONESHOT = 16, KQ_CLEAR = 32,
    KQ_ERROR = 0x4000, KQ_EOF = 0x8000,
    KQ_NSECONDS = 4, KQ_CRITICAL = 0x20, KQ_TRIGGER = 0x01000000,
    EVENT_EPOLL = 1, EVENT_TIMER, EVENT_SIGNAL, EVENT_COUNTER,
    EVENT_LIMIT = 64, WATCH_LIMIT = 128, BATCH_LIMIT = 32,
};

/* Darwin x86-64 struct kevent, bsd/sys/event.h. */
struct event_note {
    unsigned long ident;
    short filter;
    unsigned short flags;
    unsigned fflags;
    long data;
    unsigned long udata;
};
_Static_assert(sizeof(struct event_note) == 32, "XNU kevent LP64");

struct event_state {
    int kind, flags, refs; /* one reference per fd plus a pool reservation */
    unsigned long value; /* eventfd counter or Linux signalfd mask */
    long deadline, interval;
};
struct event_watch {
    struct event_state *owner;
    int fd;
    struct epoll_event event;
};
static struct event_state event_pool[EVENT_LIMIT];
static struct event_state *event_fds[1024];
static struct event_watch event_watches[WATCH_LIMIT];

static struct event_state *event_lookup(int fd)
{
    return (unsigned)fd < sizeof event_fds / sizeof *event_fds
        ? __atomic_load_n(&event_fds[fd], __ATOMIC_ACQUIRE) : 0;
}

static void event_forget(int fd)
{
    struct event_state *s = 0;
    if (event_lookup(fd)) s = __atomic_exchange_n(&event_fds[fd], 0, __ATOMIC_ACQ_REL);
    if (s && __atomic_fetch_sub(&s->refs, 1, __ATOMIC_ACQ_REL) != 2) s = 0;
    for (int i = 0; i < WATCH_LIMIT; i++) {
        struct event_watch *w = &event_watches[i];
        if (w->owner && (w->fd == fd || w->owner == s)) w->owner = 0;
    }
    /* Do not reuse a slot while the last close is removing its watches. */
    if (s) __atomic_store_n(&s->refs, 0, __ATOMIC_RELEASE);
}

static long event_create(int kind, int flags)
{
    int valid = O_CLOEXEC | (kind == EVENT_EPOLL ? 0 : O_NONBLOCK);
    if (kind == EVENT_COUNTER) valid |= EFD_SEMAPHORE;
    if (flags & ~valid) return -EINVAL;
    long fd = darwin(362, 0, 0, 0, 0, 0, 0);
    if (fd < 0) return fd;
    long r = 0;
    if ((unsigned long)fd >= sizeof event_fds / sizeof *event_fds) r = -EMFILE;
    else if (!(flags & O_CLOEXEC)) r = ipc_fcntl(fd, F_SETFD, 0);
    if (r < 0) { ipc_close(fd); return r; }
    for (int i = 0; i < EVENT_LIMIT; i++) {
        struct event_state *s = &event_pool[i];
        int free = 0;
        if (!__atomic_compare_exchange_n(&s->refs, &free, 2, 0,
                                         __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) continue;
        s->kind = kind;
        s->flags = flags;
        s->value = s->deadline = s->interval = 0;
        __atomic_store_n(&event_fds[fd], s, __ATOMIC_RELEASE);
        return fd;
    }
    ipc_close(fd);
    return -EMFILE;
}

static long event_change(int fd, unsigned long id, int filter, int flags,
                         unsigned fflags, long data, unsigned long udata)
{
    struct event_note note = { id, filter, flags, fflags, data, udata };
    return darwin(363, fd, (long)&note, 1, 0, 0, 0);
}

static long event_take(int fd, struct event_note *note, int nonblock)
{
    struct timespec now = { 0, 0 };
    long r = darwin(363, fd, 0, 0, (long)note, 1, nonblock ? (long)&now : 0);
    if (r <= 0) return r ? r : -EAGAIN;
    return note->flags & KQ_ERROR ? -EIO : 0;
}

static long event_signalfd(int fd, const void *set, long size, int flags)
{
    if (!set) return -EFAULT;
    if (size != 8 || (flags & ~(SFD_CLOEXEC | SFD_NONBLOCK))) return -EINVAL;
    int create = fd == -1;
    if (create) {
        fd = event_create(EVENT_SIGNAL, flags);
        if (fd < 0) return fd;
    }
    struct event_state *s = event_lookup(fd);
    if (!s || s->kind != EVENT_SIGNAL) return -EINVAL;
    unsigned long mask;
    memcpy(&mask, set, sizeof mask);
    for (int i = 1; i <= 31; i++) {
        unsigned long bit = 1UL << (i-1);
        int sig = xsignal[i];
        if (!sig || sig == 9 || sig == 17 || !((s->value ^ mask) & bit)) continue;
        long r = event_change(fd, sig, KQ_SIGNAL, mask & bit ? KQ_ADD : KQ_DELETE,
                              0, 0, i);
        if (r < 0) {
            if (create) { event_forget(fd); ipc_close(fd); }
            return r;
        }
        s->value ^= bit;
    }
    return fd;
}

static long event_signal_read(int fd, void *buf, size_t size, int nonblock)
{
    if (size < sizeof(struct signalfd_siginfo)) return -EINVAL;
    struct event_note note;
    long r = event_take(fd, &note, nonblock);
    if (r < 0) return r;
    /* An EVFILT_SIGNAL notification also fires for ignored signals (such
     * as SIGCHLD). Consume the blocked signal only when it is pending. */
    unsigned pending = 0, mask = 1U << (note.ident - 1);
    if (!darwin(52, (long)&pending, 0, 0, 0, 0, 0) && (pending & mask)) {
        r = darwin(330, (long)&mask, 0, 0, 0, 0, 0);
        if (r < 0) return r;
    }
    struct signalfd_siginfo info = { .ssi_signo = note.udata };
    memcpy(buf, &info, sizeof info);
    return sizeof info;
}

static long event_nanoseconds(struct timespec t)
{
    if (t.tv_nsec < 0 || t.tv_nsec >= 1000000000 || t.tv_sec < 0 ||
        t.tv_sec > (LONG_MAX - t.tv_nsec) / 1000000000L) return -EINVAL;
    return t.tv_sec * 1000000000L + t.tv_nsec;
}

static struct timespec event_timespec(long ns)
{
    return (struct timespec){ ns / 1000000000L, ns % 1000000000L };
}

static long event_arm(int fd, long delay)
{
    /* NOTE_ABSOLUTE uses the calendar epoch in XNU. Compute the relative
     * nanosecond delay against the same monotonic clock as clock_gettime. */
    return event_change(fd, 1, KQ_TIMER, KQ_ADD | KQ_ONESHOT,
                        KQ_NSECONDS | KQ_CRITICAL, delay > 0 ? delay : 1, 0);
}

static long event_timer(int fd, int flags, const struct itimerspec *set,
                        struct itimerspec *old)
{
    struct event_state *s = event_lookup(fd);
    if (!s || s->kind != EVENT_TIMER || (flags & ~TFD_TIMER_ABSTIME)) return -EINVAL;
    long now = monotonic_ns();
    long deadline = 0, interval = 0;
    if (set) {
        deadline = event_nanoseconds(set->it_value);
        interval = event_nanoseconds(set->it_interval);
        if (deadline < 0 || interval < 0) return -EINVAL;
        if (deadline && !(flags & TFD_TIMER_ABSTIME)) {
            if (deadline > LONG_MAX - now) return -EINVAL;
            deadline += now;
        }
    }
    if (old) {
        long delta = s->deadline - now;
        if (s->deadline && delta <= 0 && s->interval)
            delta = s->interval - (-delta % s->interval);
        old->it_value = event_timespec(delta > 0 ? delta : 0);
        old->it_interval = event_timespec(s->interval);
    }
    if (!set) return 0;
    /* Wayland resets an expired timer without first reading its counter. */
    if (s->deadline) {
        long r = event_change(fd, 1, KQ_TIMER, KQ_DELETE, 0, 0, 0);
        if (r < 0 && r != -ENOENT) return r;
        s->deadline = 0;
    }
    if (deadline) {
        long r = event_arm(fd, deadline - now);
        if (r < 0) return r;
    }
    s->deadline = deadline;
    s->interval = interval;
    return 0;
}

static long event_trigger(int fd)
{
    return event_change(fd, 1, KQ_USER, 0, KQ_TRIGGER, 0, 0);
}

static long event_read(int fd, struct event_state *s, void *buf, size_t size)
{
    if (!buf) return -EFAULT;
    int nonblock = s->flags & O_NONBLOCK;
    if (s->kind == EVENT_SIGNAL) return event_signal_read(fd, buf, size, nonblock);
    if (size < 8 || s->kind == EVENT_EPOLL) return -EINVAL;
    struct event_note note;
    long r = event_take(fd, &note, nonblock);
    if (r < 0) return r;
    uint64_t count = 1;
    if (s->kind == EVENT_COUNTER) {
        if (s->flags & EFD_SEMAPHORE) {
            unsigned long old = __atomic_fetch_sub(&s->value, 1, __ATOMIC_ACQ_REL);
            if (old > 1 && (r = event_trigger(fd)) < 0) return r;
        } else {
            count = __atomic_exchange_n(&s->value, 0, __ATOMIC_ACQ_REL);
        }
    } else if (s->interval) {
        long now = monotonic_ns();
        if (now >= s->deadline) count += (now - s->deadline) / s->interval;
        if (count > (uint64_t)((LONG_MAX - s->deadline) / s->interval))
            s->deadline = 0;
        else {
            s->deadline += count * s->interval;
            if ((r = event_arm(fd, s->deadline - now)) < 0) return r;
        }
    } else s->deadline = 0;
    memcpy(buf, &count, sizeof count);
    return sizeof count;
}

static long event_write(int fd, struct event_state *s, const void *buf, size_t size)
{
    if (!buf) return -EFAULT;
    if (s->kind != EVENT_COUNTER || size < 8) return -EINVAL;
    uint64_t add;
    memcpy(&add, buf, sizeof add);
    if (add == UINT64_MAX) return -EINVAL;
    if (!add) return sizeof add;
    /* KQ_CLEAR consumes a wake before event_take returns. Publish the counter
     * first so a reader on another CPU cannot drain an empty counter and
     * leave all subsequent writes coalesced behind a missing wake. */
    unsigned long old = __atomic_load_n(&s->value, __ATOMIC_RELAXED);
    do {
        if (add >= UINT64_MAX - old) return -EAGAIN;
    } while (!__atomic_compare_exchange_n(&s->value, &old, old + add, 0,
                                          __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
    if (!old) {
        long r = event_trigger(fd);
        if (r < 0) {
            if (__atomic_fetch_sub(&s->value, add, __ATOMIC_ACQ_REL) > add)
                event_trigger(fd); /* another writer joined this wake */
            return r;
        }
    }
    return sizeof add;
}

/* Install both filters on the same watch so a readable and writable socket
 * produces a single event with the exact opaque data supplied by Wayland. */
static long event_filters(int ep, struct event_watch *w, unsigned mask, int add)
{
    unsigned flags = add ? KQ_ADD | (mask & EPOLLET ? KQ_CLEAR : 0) : KQ_DELETE;
    int read = mask & (EPOLLIN | EPOLLRDHUP);
    long r = 0;
    if (read) {
        r = event_change(ep, w->fd, KQ_READ, flags, 0, 0, (unsigned long)w);
        if (r < 0 && add) return r;
    }
    if (mask & EPOLLOUT) {
        r = event_change(ep, w->fd, KQ_WRITE, flags, 0, 0, (unsigned long)w);
        if (r < 0 && add && read) event_change(ep, w->fd, KQ_READ, KQ_DELETE, 0, 0, 0);
    }
    return r;
}

static long event_ctl(int ep, int op, int fd, const struct epoll_event *ev)
{
    struct event_state *s = event_lookup(ep);
    if (!s || s->kind != EVENT_EPOLL || fd == ep) return -EINVAL;
    if (op != EPOLL_CTL_ADD && op != EPOLL_CTL_DEL && op != EPOLL_CTL_MOD) return -EINVAL;
    if (op != EPOLL_CTL_DEL && !ev) return -EFAULT;
    struct event_watch *w = 0, *vacant = 0;
    for (int i = 0; i < WATCH_LIMIT; i++) {
        struct event_watch *it = &event_watches[i];
        if (it->owner == s && it->fd == fd) { w = it; break; }
        if (!it->owner) vacant = it;
    }
    if (op == EPOLL_CTL_ADD) {
        if (w) return -EEXIST;
        if (!vacant) return -ENOSPC;
        w = vacant;
        w->fd = fd;
    } else {
        if (!w) return -ENOENT;
        event_filters(ep, w, w->event.events, 0);
        if (op == EPOLL_CTL_DEL) { w->owner = 0; return 0; }
    }
    long r = event_filters(ep, w, ev->events, 1);
    if (r < 0) {
        if (op == EPOLL_CTL_MOD) event_filters(ep, w, w->event.events, 1);
        return r;
    }
    w->owner = s;
    w->event = *ev;
    return 0;
}

static long event_wait(int ep, struct epoll_event *out, int count, int ms,
                       const unsigned long *mask, long size)
{
    struct event_state *s = event_lookup(ep);
    if (!s || s->kind != EVENT_EPOLL || count < 1 || (mask && size != 8)) return -EINVAL;
    if (!out) return -EFAULT;
    if (count > BATCH_LIMIT) count = BATCH_LIMIT;
    struct timespec timeout = event_timespec((long)ms * 1000000L);
    struct event_note batch[BATCH_LIMIT];
    struct event_watch *seen[BATCH_LIMIT];
    unsigned long saved;
    if (mask) {
        long r = mask_signals(2, mask, &saved);
        if (r < 0) return r;
    }
    long ready = darwin(363, ep, 0, 0, (long)batch, count, ms < 0 ? 0 : (long)&timeout);
    if (mask) mask_signals(2, &saved, 0);
    if (ready < 0) return ready;
    int n = 0;
    for (int i = 0; i < ready; i++) {
        struct event_note *k = &batch[i];
        struct event_watch *w = (struct event_watch *)k->udata;
        unsigned flags = k->filter == KQ_READ ? EPOLLIN : EPOLLOUT;
        flags &= w->event.events;
        if (k->flags & KQ_EOF) flags |= EPOLLHUP | (w->event.events & EPOLLRDHUP);
        if ((k->flags & KQ_ERROR) || ((k->flags & KQ_EOF) && k->fflags)) flags |= EPOLLERR;
        int j = 0;
        while (j < n && seen[j] != w) j++;
        if (j == n) {
            seen[n++] = w;
            out[j].events = 0;
            out[j].data = w->event.data;
        }
        out[j].events |= flags;
    }
    for (int i = 0; i < n; i++) {
        struct event_watch *w = seen[i];
        if (w->event.events & EPOLLONESHOT) {
            event_filters(ep, w, w->event.events, 0);
            w->event.events = 0;
        }
    }
    return n;
}

static long event_call(long n, long a, long b, long c, long d, long e, long f)
{
    struct event_state *s = event_lookup(a);
    switch (n) {
    case SYS_epoll_create1: return event_create(EVENT_EPOLL, a);
    case SYS_epoll_ctl: return event_ctl(a, b, c, (void *)d);
    case SYS_epoll_wait: return event_wait(a, (void *)b, c, d, 0, 0);
    case SYS_epoll_pwait: return event_wait(a, (void *)b, c, d, (void *)e, f);
    case SYS_timerfd_create:
        if (a != CLOCK_MONOTONIC) return -EINVAL;
        return event_create(EVENT_TIMER, b);
    case SYS_timerfd_settime:
        if (!c) return -EFAULT;
        return event_timer(a, b, (void *)c, (void *)d);
    case SYS_timerfd_gettime:
        if (!b) return -EFAULT;
        return event_timer(a, 0, 0, (void *)b);
    case SYS_signalfd4: return event_signalfd(a, (void *)b, c, d);
    case SYS_eventfd2: {
        long fd = event_create(EVENT_COUNTER, b);
        if (fd < 0) return fd;
        /* Allocate the knote here so writes only touch an existing filter. */
        event_lookup(fd)->value = (unsigned)a;
        long r = event_change(fd, 1, KQ_USER, KQ_ADD | KQ_CLEAR,
                              (unsigned)a ? KQ_TRIGGER : 0, 0, 0);
        if (r < 0) { event_forget(fd); ipc_close(fd); return r; }
        return fd;
    }
    case SYS_read: return s ? event_read(a, s, (void *)b, c) : -ENOSYS;
    case SYS_write: return s ? event_write(a, s, (void *)b, c) : -ENOSYS;
    case SYS_close:
        event_forget(a);
        return s ? darwin(6, a, 0, 0, 0, 0, 0) : -ENOSYS;
    case SYS_fcntl:
        if (!s) return -ENOSYS;
        if (b == F_GETFL) return O_RDWR | (s->flags & O_NONBLOCK);
        if (b == F_SETFL) {
            s->flags = (s->flags & ~O_NONBLOCK) | (c & O_NONBLOCK);
            return 0;
        }
        if (b != F_DUPFD && b != F_DUPFD_CLOEXEC) return -ENOSYS;
        /* libwayland registers a duplicate of the wakeup fd. */
        /* fall through */
    case SYS_dup: case SYS_dup2: case SYS_dup3: {
        if (!s && (n == SYS_dup || !event_lookup(b))) return -ENOSYS;
        long fd = ipc_call(n, a, b, c, d, e, f);
        if (fd < 0 || fd == a) return fd;
        event_forget(fd);
        if (s) {
            if ((unsigned long)fd >= sizeof event_fds / sizeof *event_fds) {
                ipc_close(fd);
                return -EMFILE;
            }
            __atomic_fetch_add(&s->refs, 1, __ATOMIC_RELAXED);
            __atomic_store_n(&event_fds[fd], s, __ATOMIC_RELEASE);
        }
        return fd;
    }
    default: return -ENOSYS;
    }
}
