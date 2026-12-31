/* XNU starts this Mach-O with the ELF pathname followed by the caller's
 * complete argv. Keep the path separate from the caller's chosen argv[0]. */
#include "loader.h"

__asm__(".globl _start\n_start:\n movq %rsp,%rdi\n andq $-16,%rsp\n callq _launch\n");

void launch(unsigned long *stack)
{
    unsigned long argc = stack[0];
    const char **argv = (const char **)(stack + 1);
    if (argc >= 2) {
        /* Keep AT_EXECFN usable after chdir, including relative execve. */
        char path[1024];
        long fd = BSD(5, argv[1], 0, 0, 0, 0, 0);
        if (fd >= 0) {
            long r = BSD(92, fd, 50, path, 0, 0, 0); /* F_GETPATH */
            BSD(6, fd, 0, 0, 0, 0, 0);
            load_musl_image(r < 0 ? argv[1] : path, argv + 2, argv + argc + 1);
        }
    }
    static const char error[] = "dreamy-musl: cannot start " LD_PATH "\n";
    BSD(4, 2, error, sizeof error - 1, 0, 0, 0);
    BSD(1, 126, 0, 0, 0, 0, 0);
    __builtin_unreachable();
}
