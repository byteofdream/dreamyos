/* XNU enters MH_DYLINKER with the executable's Mach header, argc, argv,
 * envp and apple on the initial stack. Keep all of it alive above musl's
 * stack, so the Mach-O program receives the original argument vectors. */
#include "../musl/loader.h"

__asm__(".globl _start\n_start:\n movq %rsp,%rdi\n andq $-16,%rsp\n callq _boot\n");

void boot(unsigned long *stack)
{
    const char **env = (const char **)(stack + 3 + stack[1]);
    char address[17];
    unsigned long value = (unsigned long)stack;
    address[16] = 0;
    for (int i = 15; i >= 0; --i, value >>= 4)
        address[i] = "0123456789abcdef"[value & 15];
    const char *args[] = { "/usr/lib/dyld-musl", address, 0 };
    load_musl(args, env);
    static const char error[] = "dyld: cannot start " LD_PATH "\n";
    BSD(4, 2, error, sizeof error - 1, 0, 0, 0);
    BSD(1, 127, 0, 0, 0, 0, 0);
    __builtin_trap();
}
