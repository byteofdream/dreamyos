/* Run this test as a Mach-O guest process, or with gcc -pthread on the host. */
#define _GNU_SOURCE
#include <limits.h>
#include <poll.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#ifdef __dreamyOS__
#include "xnu.h"
#endif

#define REQUIRE(expr) do { if (!(expr)) { \
    dprintf(2, "threads-test: line %d failed: %s\n", __LINE__, #expr); \
    _exit(1); \
} } while (0)
#define CALL(expr) do { int rc = (expr); if (rc) { \
    dprintf(2, "threads-test: line %d failed: %s returned %d\n", __LINE__, #expr, rc); \
    _exit(1); \
} } while (0)

enum { WORKERS = 4, INCREMENTS = 128 };
struct worker {
    pthread_t self;
    int *error_address;
    int marker, destroyed;
};

static pthread_key_t key;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static pthread_cond_t start = PTHREAD_COND_INITIALIZER;
static int waiting, released, counter;

static void test_stack(void)
{
    pthread_attr_t attr;
    void *base;
    size_t size;
    CALL(pthread_getattr_np(pthread_self(), &attr));
    CALL(pthread_attr_getstack(&attr, &base, &size));
    REQUIRE((uintptr_t)&attr - (uintptr_t)base < size);
    CALL(pthread_attr_destroy(&attr));
}

static void test_thread_info(void)
{
    char name[16];
    test_stack();
    CALL(pthread_setname_np(pthread_self(), "dreamy-main"));
    CALL(pthread_getname_np(pthread_self(), name, sizeof name));
    REQUIRE(!strcmp(name, "dreamy-main"));
    REQUIRE(pthread_setname_np(pthread_self(), "0123456789abcdef") == ERANGE);
    struct timespec deadline;
    REQUIRE(clock_gettime(CLOCK_MONOTONIC, &deadline) == 0);
    if ((deadline.tv_nsec += 2000000) >= 1000000000) {
        deadline.tv_nsec -= 1000000000;
        deadline.tv_sec++;
    }
    CALL(clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, NULL));
    enum { WAIT_BITSET_PRIVATE = 9 | 128 };
    int word = 0;
    REQUIRE(syscall(SYS_futex, &word, WAIT_BITSET_PRIVATE, 0, &deadline, NULL, UINT_MAX) == -1
            && errno == ETIMEDOUT);
    REQUIRE(syscall(SYS_futex, &word, WAIT_BITSET_PRIVATE, 1, &deadline, NULL, UINT_MAX) == -1
            && errno == EAGAIN);
    puts("threads-test: stack, thread names and absolute waits OK");
}
static _Thread_local int local = 71;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_barrier_t gate;
static pthread_rwlock_t rw = PTHREAD_RWLOCK_INITIALIZER;
static int once_count, writers;
static void initialize(void) { ++once_count; }

static void test_cpu_count(void)
{
    cpu_set_t set, thread_set;
    memset(&set,0xff,sizeof set);
    REQUIRE(sched_getaffinity(0,sizeof set,&set)==0);
    CALL(pthread_getaffinity_np(pthread_self(),sizeof thread_set,&thread_set));
    REQUIRE(CPU_EQUAL(&set,&thread_set));
    int count=CPU_COUNT(&set);
    REQUIRE(count>0);
#ifdef __dreamyOS__
    /* Read hw.activecpu independently by name to catch a hardcoded mask. */
    static const char name[]="hw.activecpu";
    int active=0;
    size_t len=sizeof active;
    REQUIRE(xnu_raw(274,(long)name,sizeof name-1,(long)&active,(long)&len,0,0,0)==0);
    REQUIRE(len==sizeof active && count==active);
    REQUIRE(sysconf(_SC_NPROCESSORS_ONLN)==active);
    for (int i=0;i<active;i++) REQUIRE(CPU_ISSET(i,&set));
    REQUIRE(sched_getaffinity(0,1,&set)==-1 && errno==EINVAL);
#endif
    printf("threads-test: affinity includes %d CPU(s)\n",count);
}

static void destroy_value(void *arg)
{
    struct worker *w = arg;
    REQUIRE(pthread_getspecific(key) == NULL);
    w->destroyed++;
}

static void *run(void *arg)
{
    struct worker *w = arg;
    test_stack();
    REQUIRE(pthread_getspecific(key) == NULL);
    CALL(pthread_setspecific(key, w));
    REQUIRE(local == 71);
    local = w->marker;
    CALL(pthread_once(&once, initialize));
    CALL(pthread_mutex_lock(&lock));
    w->self = pthread_self();
    w->error_address = &errno;
    errno = w->marker;
    if (++waiting == WORKERS) CALL(pthread_cond_signal(&ready));
    while (!released) CALL(pthread_cond_wait(&start, &lock));
    CALL(pthread_mutex_unlock(&lock));

    for (int i = 0; i < INCREMENTS; i++) {
        CALL(pthread_mutex_lock(&lock));
        counter++;
        CALL(pthread_mutex_unlock(&lock));
    }
    REQUIRE(errno == w->marker && local == w->marker);
    CALL(pthread_rwlock_wrlock(&rw));
    ++writers;
    CALL(pthread_rwlock_unlock(&rw));
    int r = pthread_barrier_wait(&gate);
    REQUIRE(!r || r == PTHREAD_BARRIER_SERIAL_THREAD);
    CALL(pthread_rwlock_rdlock(&rw));
    REQUIRE(writers == WORKERS);
    REQUIRE(pthread_rwlock_trywrlock(&rw) == EBUSY);
    CALL(pthread_rwlock_unlock(&rw));
    REQUIRE(pthread_getspecific(key) == w);
    return w;
}

static sem_t started, seen;
static volatile sig_atomic_t caught;
static int pipefd[2], cleaned;

static void *abandon(void *lock)
{
    CALL(pthread_mutex_lock(lock));
    return NULL;
}

static void *detached(void *data)
{
    REQUIRE(sem_post(data)==0);
    return NULL;
}

static void test_attributes(void)
{
    pthread_t t;
    pthread_attr_t attr;
    pthread_mutexattr_t ma;
    pthread_mutex_t mutex;
    struct timespec deadline;
    pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
    CALL(pthread_attr_init(&attr));
    CALL(pthread_attr_setstacksize(&attr, 256*1024));
    CALL(pthread_attr_setguardsize(&attr, 4096));
    CALL(pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED));
    CALL(pthread_mutexattr_init(&ma));
    CALL(pthread_mutexattr_setrobust(&ma, PTHREAD_MUTEX_ROBUST));
    CALL(pthread_mutex_init(&mutex, &ma));
    CALL(pthread_create(&t, &attr, abandon, &mutex));
    CALL(pthread_join(t, NULL));
    REQUIRE(pthread_mutex_lock(&mutex)==EOWNERDEAD);
    CALL(pthread_mutex_consistent(&mutex));
    REQUIRE(clock_gettime(CLOCK_REALTIME, &deadline)==0);
    if ((deadline.tv_nsec+=3000000)>=1000000000) {
        deadline.tv_nsec-=1000000000;
        ++deadline.tv_sec;
    }
    REQUIRE(pthread_cond_timedwait(&cv,&mutex,&deadline)==ETIMEDOUT);
    CALL(pthread_mutex_unlock(&mutex));
    CALL(pthread_mutex_destroy(&mutex));
    CALL(pthread_mutexattr_setrobust(&ma, PTHREAD_MUTEX_STALLED));
    CALL(pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_RECURSIVE));
    CALL(pthread_mutex_init(&mutex, &ma));
    CALL(pthread_mutex_lock(&mutex));
    CALL(pthread_mutex_trylock(&mutex));
    CALL(pthread_mutex_unlock(&mutex));
    CALL(pthread_mutex_unlock(&mutex));
    CALL(pthread_mutex_destroy(&mutex));
    CALL(pthread_mutexattr_destroy(&ma));
    CALL(pthread_cond_destroy(&cv));
    REQUIRE(sem_init(&started,0,0)==0);
    for (int i=0;i<20;i++) {
        CALL(pthread_create(&t, &attr, detached, &started));
        CALL(pthread_detach(t));
        REQUIRE(sem_wait(&started)==0);
    }
    CALL(pthread_attr_destroy(&attr));
    puts("threads-test: attributes, robust mutexes and detached workers OK");
}

static void catch_user(int sig)
{
    caught=sig;
    sem_post(&seen);
}

static void cleanup(void *arg)
{
    ++*(int *)arg;
}

static void *blocked(void *arg)
{
    char byte;
    CALL(pthread_sigmask(SIG_UNBLOCK, arg, NULL));
    pthread_cleanup_push(cleanup, &cleaned);
    REQUIRE(sem_post(&started)==0);
    while (read(pipefd[0],&byte,1)<0 && errno==EINTR) {}
    pthread_cleanup_pop(0);
    return NULL;
}

static void test_cancel(void)
{
    pthread_t t;
    sigset_t mask, old;
    sigemptyset(&mask);
    sigaddset(&mask,SIGUSR1);
    CALL(pthread_sigmask(SIG_BLOCK,&mask,&old));
    struct sigaction action={.sa_handler=catch_user};
    REQUIRE(sigaction(SIGUSR1,&action,NULL)==0);
    REQUIRE(sem_init(&seen,0,0)==0);
    REQUIRE(pipe(pipefd)==0);
    CALL(pthread_create(&t,NULL,blocked,&mask));
    REQUIRE(sem_wait(&started)==0);
    clockid_t id;
    struct timespec cpu;
    CALL(pthread_getcpuclockid(t,&id));
    REQUIRE(clock_gettime(id,&cpu)==0 && cpu.tv_nsec<1000000000);
    int policy;
    struct sched_param param;
    CALL(pthread_getschedparam(t,&policy,&param));
    REQUIRE(policy==SCHED_OTHER && param.sched_priority==0);
    CALL(pthread_kill(t,0));
    CALL(pthread_kill(t,SIGUSR1));
    REQUIRE(sem_wait(&seen)==0 && caught==SIGUSR1);
    puts("threads-test: directed signal received");
    usleep(20000);
    CALL(pthread_cancel(t));
    void *result=NULL;
    CALL(pthread_join(t,&result));
    REQUIRE(result==PTHREAD_CANCELED && cleaned==1);
    close(pipefd[0]);
    close(pipefd[1]);
    CALL(pthread_sigmask(SIG_SETMASK,&old,NULL));
    REQUIRE(sem_destroy(&started)==0 && sem_destroy(&seen)==0);
    puts("threads-test: cancelled blocking read and ran cleanup");
}

static void test_shared(void)
{
    struct shared_state { sem_t ready; pthread_mutex_t mutex; int value; };
    struct shared_state *state=mmap(NULL,sizeof *state,PROT_READ|PROT_WRITE,
        MAP_SHARED|MAP_ANONYMOUS,-1,0);
    REQUIRE(state!=MAP_FAILED);
    pthread_mutexattr_t attr;
    CALL(pthread_mutexattr_init(&attr));
    CALL(pthread_mutexattr_setpshared(&attr,PTHREAD_PROCESS_SHARED));
    CALL(pthread_mutex_init(&state->mutex,&attr));
    CALL(pthread_mutexattr_destroy(&attr));
    REQUIRE(sem_init(&state->ready,1,0)==0);
    CALL(pthread_mutex_lock(&state->mutex));
    pid_t child=fork();
    REQUIRE(child>=0);
    if (!child) {
        REQUIRE(sem_post(&state->ready)==0);
        CALL(pthread_mutex_lock(&state->mutex));
        ++state->value;
        CALL(pthread_mutex_unlock(&state->mutex));
        _exit(0);
    }
    REQUIRE(sem_wait(&state->ready)==0);
    usleep(10000);
    state->value=41;
    CALL(pthread_mutex_unlock(&state->mutex));
    int status;
    REQUIRE(waitpid(child,&status,0)==child && status==0 && state->value==42);
    CALL(pthread_mutex_destroy(&state->mutex));
    REQUIRE(sem_destroy(&state->ready)==0);
    REQUIRE(munmap(state,sizeof *state)==0);
}

/* Qt 6's QSemaphore::release uses FUTEX_WAKE_OP_PRIVATE with OR 0 and
 * a comparison against zero on the high half of a two-word counter. */
enum { WAIT_PRIVATE = 128, WAKE_OP_PRIVATE = 133, OR_ZERO_NE_ZERO = 0x21000000 };

static void *wait_word(void *arg)
{
    const struct timespec timeout = { .tv_sec = 5 };
    REQUIRE(syscall(SYS_futex,arg,WAIT_PRIVATE,*(int *)arg,&timeout,NULL,0)==0);
    return NULL;
}

static void test_qt_wake(void)
{
    int words[2] = {0,1};
    pthread_t thread;
    for (int i=0;i<2;i++) {
        CALL(pthread_create(&thread,NULL,wait_word,&words[i]));
        /* Retry if the new thread has not yet entered the kernel. The
         * unchanged word makes a missed first wake harmless. */
        long woke=0;
        for (int retry=0;retry<2000 && !woke;retry++) {
            if (i==1) {
                /* NE 1 is false. Only the following NE 0 may wake it. */
                REQUIRE(syscall(SYS_futex,words,WAKE_OP_PRIVATE,1,INT_MAX,
                                words+1,OR_ZERO_NE_ZERO | 1)==0);
            }
            woke=syscall(SYS_futex,words,WAKE_OP_PRIVATE,1,INT_MAX,words+1,OR_ZERO_NE_ZERO);
            REQUIRE(woke==0 || woke==1);
            if (!woke) usleep(1000);
        }
        REQUIRE(woke==1 && words[0]==0 && words[1]==1);
        CALL(pthread_join(thread,NULL));
    }
    /* ADD -1 checks the signed 12-bit operand and the actual atomic store. */
    REQUIRE(syscall(SYS_futex,words,WAKE_OP_PRIVATE,1,INT_MAX,words+1,0x10fff001)==0);
    REQUIRE(words[1]==0);
}

static void *post_events(void *arg)
{
    int alias = dup(*(int *)arg);
    REQUIRE(alias >= 0);
    int result = pthread_barrier_wait(&gate);
    REQUIRE(!result || result == PTHREAD_BARRIER_SERIAL_THREAD);
    /* Each event loop must have a distinct counter even on concurrent open. */
    int local_fd = eventfd(1, EFD_NONBLOCK);
    REQUIRE(local_fd >= 0);
    result = pthread_barrier_wait(&gate);
    REQUIRE(!result || result == PTHREAD_BARRIER_SERIAL_THREAD);
    eventfd_t value;
    REQUIRE(eventfd_read(local_fd, &value) == 0 && value == 1);
    REQUIRE(close(local_fd) == 0);
    for (int i = 0; i < INCREMENTS; i++) REQUIRE(eventfd_write(alias, 1) == 0);
    REQUIRE(close(alias) == 0);
    return NULL;
}

static void test_event_wake(int flags)
{
    int fd = eventfd(0, flags | EFD_NONBLOCK);
    REQUIRE(fd >= 0);
    pthread_t threads[WORKERS];
    CALL(pthread_barrier_init(&gate, NULL, WORKERS));
    for (int i = 0; i < WORKERS; i++) CALL(pthread_create(&threads[i], NULL, post_events, &fd));
    struct pollfd p = { .fd = fd, .events = POLLIN };
    eventfd_t value, remaining = WORKERS * INCREMENTS;
    while (remaining) {
        REQUIRE(poll(&p, 1, 5000) == 1 && (p.revents & POLLIN));
        REQUIRE(eventfd_read(fd, &value) == 0 && value && value <= remaining);
        if (flags & EFD_SEMAPHORE) REQUIRE(value == 1);
        remaining -= value;
    }
    for (int i = 0; i < WORKERS; i++) CALL(pthread_join(threads[i], NULL));
    CALL(pthread_barrier_destroy(&gate));
    REQUIRE(eventfd_read(fd, &value) == -1 && errno == EAGAIN);
    REQUIRE(close(fd) == 0);
}

static void test_sysv_ipc(void)
{
    /* Kate guards its single-instance shared memory with a System V lock. */
    int sem=semget(IPC_PRIVATE,1,IPC_CREAT|0600);
    REQUIRE(sem>=0);
    union semun { int val; struct semid_ds *buf; unsigned short *array; } initial = {.val=1};
    REQUIRE(semctl(sem,0,SETVAL,initial)==0);
    struct sembuf op = {.sem_op=-1, .sem_flg=SEM_UNDO|IPC_NOWAIT};
    REQUIRE(semop(sem,&op,1)==0 && semctl(sem,0,GETVAL)==0);
    REQUIRE(semop(sem,&op,1)==-1 && errno==EAGAIN);
    op.sem_op=1;
    REQUIRE(semop(sem,&op,1)==0 && semctl(sem,0,GETVAL)==1);
    REQUIRE(semctl(sem,0,IPC_RMID)==0);

    int id=shmget(IPC_PRIVATE,128,IPC_CREAT|0600);
    REQUIRE(id>=0);
    int *owner=shmat(id,NULL,0);
    REQUIRE(owner!=(void *)-1);
    *owner=42;
    const int *reader=shmat(id,NULL,SHM_RDONLY);
    REQUIRE(reader!=(void *)-1 && *reader==42);
    struct shmid_ds info;
    REQUIRE(shmctl(id,IPC_STAT,&info)==0);
    REQUIRE(info.shm_segsz==128 && info.shm_nattch==2 && info.shm_cpid==getpid());
    REQUIRE(shmdt(reader)==0 && shmdt(owner)==0 && shmctl(id,IPC_RMID,NULL)==0);
}

int main(void)
{
    test_cpu_count();
    struct worker workers[WORKERS] = {0}, parent = {0};
    pthread_t threads[WORKERS];
    CALL(pthread_barrier_init(&gate, NULL, WORKERS));
    CALL(pthread_key_create(&key, destroy_value));
    CALL(pthread_setspecific(key, &parent));
    for (int i = 0; i < WORKERS; i++) {
        workers[i].marker = 100 + i;
        CALL(pthread_create(&threads[i], NULL, run, &workers[i]));
    }

    /* All four thread descriptors and TLS blocks must be live at once.
     * Compare errno addresses here, before any worker can exit. */
    CALL(pthread_mutex_lock(&lock));
    errno = ERANGE;
    while (waiting < WORKERS) CALL(pthread_cond_wait(&ready, &lock));
    for (int i = 0; i < WORKERS; i++) {
        REQUIRE(pthread_equal(workers[i].self, threads[i]));
        REQUIRE(!pthread_equal(workers[i].self, pthread_self()));
        REQUIRE(workers[i].error_address != &errno);
        for (int j = 0; j < i; j++)
            REQUIRE(workers[i].error_address != workers[j].error_address);
    }
    released = 1;
    CALL(pthread_cond_broadcast(&start));
    CALL(pthread_mutex_unlock(&lock));
    for (int i = 0; i < WORKERS; i++) {
        void *result = NULL;
        CALL(pthread_join(threads[i], &result));
        REQUIRE(result == &workers[i] && workers[i].destroyed == 1);
    }
    REQUIRE(counter == WORKERS * INCREMENTS && once_count == 1 && local == 71);
    CALL(pthread_barrier_destroy(&gate));
    CALL(pthread_rwlock_destroy(&rw));
    REQUIRE(errno == ERANGE && pthread_getspecific(key) == &parent && !parent.destroyed);
    CALL(pthread_key_delete(key));
    CALL(pthread_cond_destroy(&start));
    CALL(pthread_cond_destroy(&ready));
    CALL(pthread_mutex_destroy(&lock));
    puts("threads-test: pthreads, mutex, condvars, keys and errno TLS OK");
    test_thread_info();
    test_attributes();
#ifdef __dreamyOS__
    pthread_mutexattr_t protocol_attr;
    CALL(pthread_mutexattr_init(&protocol_attr));
    REQUIRE(pthread_mutexattr_setprotocol(&protocol_attr, PTHREAD_PRIO_INHERIT) == ENOTSUP);
    REQUIRE(pthread_mutexattr_setprotocol(&protocol_attr, PTHREAD_PRIO_PROTECT) == ENOTSUP);
    CALL(pthread_mutexattr_setprotocol(&protocol_attr, PTHREAD_PRIO_NONE));
    CALL(pthread_mutexattr_destroy(&protocol_attr));
    CALL(seteuid(geteuid()));
    CALL(setegid(getegid()));
#endif
    test_cancel();
    test_shared();
    puts("threads-test: barriers, once, rwlock, robust, detach, clocks, signals, cancellation and pshared OK");
    test_qt_wake();
    test_event_wake(0);
    test_event_wake(EFD_SEMAPHORE);
    puts("threads-test: concurrent eventfd counters and wakeups OK");
    test_sysv_ipc();
    puts("threads-test: Qt futex wake, System V semaphores and shared memory OK");
    return 0;
}
