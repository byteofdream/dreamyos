#define _GNU_SOURCE
#include "pthread_impl.h"
#include "xnu.h"

int pthread_getattr_np(pthread_t t, pthread_attr_t *a)
{
    *a = (pthread_attr_t){0};
    a->_a_detach = t->detach_state >= DT_DETACHED;
    a->_a_guardsize = t->guard_size;
    if (t->stack) {
        a->_a_stackaddr = (uintptr_t)t->stack;
        a->_a_stacksize = t->stack_size;
        return 0;
    }

    /* XNU creates the initial stack at exec. The launcher builds the ELF
     * auxiliary vector on that stack, so its address identifies the writable
     * VM region even from another thread. Exclude the PROT_NONE guard. */
    struct { uint32_t protection, unused[19]; uint64_t base, size; } region;
    _Static_assert(sizeof region == 96, "Darwin LP64 proc_regioninfo");
    uintptr_t anchor = (uintptr_t)libc.auxv;
    long pid = __syscall(SYS_getpid);
    /* PROC_INFO_CALL_PIDINFO / PROC_PIDREGIONINFO */
    long r = xnu_raw(336, 2, pid, 7, anchor, (long)&region, sizeof region, 0);
    if (r != sizeof region || !(region.protection & PROT_WRITE) ||
        anchor - region.base >= region.size) return EINVAL;
    a->_a_stackaddr = region.base + region.size;
    a->_a_stacksize = region.size;
    return 0;
}
