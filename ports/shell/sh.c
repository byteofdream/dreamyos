/* XNU execve entry for Alpine's ash. Always select the shell applet,
 * even if the caller supplies a different argv[0]. */
#include "../musl/loader.h"

__asm__(".globl _start\n_start:\n movq %rsp,%rdi\n andq $-16,%rsp\n callq _shell\n");

void shell(unsigned long *stack)
{
    unsigned long argc=stack[0];
    const char **argv=(const char **)(stack+1);
    const char *args[350];
    args[0]="--argv0";
    args[1]="sh";
    args[2]="/usr/libexec/ash";
    if (argc && argc<=347) {
        for (unsigned long i=1;i<=argc;i++) args[i+2]=argv[i];
        load_musl(args,argv+argc+1);
    }
    const char msg[]="sh: cannot load ash\n";
    BSD(4,2,msg,sizeof msg-1,0,0,0);
    BSD(1,126,0,0,0,0,0);
    __builtin_unreachable();
}
