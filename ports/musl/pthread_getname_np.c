#define _GNU_SOURCE
#include "pthread_impl.h"
#include "lock.h"

hidden long __dreamy_getname(int, char *);

int pthread_getname_np(pthread_t t, char *name, size_t len)
{
    if (len < 16) return ERANGE;
    sigset_t mask;
    __block_app_sigs(&mask);
    LOCK(t->killlock);
    int result = t->tid ? -__dreamy_getname(t->tid, name) : ESRCH;
    UNLOCK(t->killlock);
    __restore_sigs(&mask);
    return result;
}
