/* XNU loads this static Mach-O through /bin/<name> symlinks. Preserve the
 * original argv[0] so GNU's multicall executable selects the right command. */
#include "../musl/loader.h"

__asm__(".globl _start\n_start:\n movq %rsp,%rdi\n andq $-16,%rsp\n callq _launch\n");

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

void launch(unsigned long *stack)
{
    unsigned long argc = stack[0];
    const char **argv = (const char **)(stack + 1);
    const char **env = argv + argc + 1;
    const char *args[350];
    if (argc && argc <= 347 && argv[0]) {
        const char *name = argv[0];
        for (const char *s = name; *s; ++s) if (*s == '/') name = s + 1;
        args[0] = "--argv0";
        args[1] = argv[0];
        /* Alpine builds these three commands separately. Use fixed image
         * paths, never a pathname constructed from user-supplied argv[0]. */
        args[2] = equal(name, "env") ? "/usr/libexec/coreutils/env" :
                  equal(name, "fmt") ? "/usr/libexec/coreutils/fmt" :
                  equal(name, "sha512sum") ? "/usr/libexec/coreutils/sha512sum" :
                  "/usr/libexec/coreutils/coreutils";
        for (unsigned long i = 1; i <= argc; ++i) args[i + 2] = argv[i];
        load_musl(args, env);
    }
    static const char error[] = "coreutils: cannot start musl or too many arguments\n";
    BSD(4, 2, error, sizeof error - 1, 0, 0, 0);
    BSD(1, 126, 0, 0, 0, 0, 0);
    __builtin_trap();
}
