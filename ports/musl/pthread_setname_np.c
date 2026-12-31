#define _GNU_SOURCE
#include "pthread_impl.h"
#include <string.h>
#include <sys/prctl.h>

struct rename_request {
    pthread_t target;
    const char *name;
    int result;
};

static void rename_self(void *arg)
{
    struct rename_request *req = arg;
    if (__pthread_self() == req->target)
        req->result = -__syscall(SYS_prctl, PR_SET_NAME, req->name);
}

int pthread_setname_np(pthread_t t, const char *name)
{
    if (strnlen(name, 16) > 15) return ERANGE;
    /* Darwin can only rename the calling thread. musl's synccall holds
     * the live thread list stable and runs the callback on each member. */
    struct rename_request req = { t, name, ESRCH };
    if (t == __pthread_self()) rename_self(&req);
    else __synccall(rename_self, &req);
    return req.result;
}
