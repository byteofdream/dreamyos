#include "pthread_impl.h"

/* XNU's address waits do not implement the Linux PI futex protocol. Report
 * the POSIX unsupported result so callers can retain ordinary mutexes. */
int pthread_mutexattr_setprotocol(pthread_mutexattr_t *a, int protocol)
{
    switch (protocol) {
    case PTHREAD_PRIO_NONE:
        a->__attr &= ~8;
        return 0;
    case PTHREAD_PRIO_INHERIT:
    case PTHREAD_PRIO_PROTECT:
        return ENOTSUP;
    default:
        return EINVAL;
    }
}
