/* Each installed application gets a tiny Mach-O entry with an absolute,
 * build-time ELF image path. Never dispatch based on caller-controlled argv[0]. */
#include "../musl/loader.h"
__asm__(".globl _start\n_start:\n movq %rsp,%rdi\n andq $-16,%rsp\n callq _launch\n");
static const char payload[256]="/usr/libexec/dreamy-elf/@PROGRAM@";
void launch(unsigned long *stack)
{
    unsigned long argc=*stack;
    const char **argv=(const char **)(stack+1);
    const char *args[352];
    if (argc && argc<=347) {
        args[0]="--argv0";
        args[1]=argv[0];
        args[2]=payload;
        unsigned long offset=3;
        for (unsigned long i=1;i<=argc;i++) args[offset+i-1]=argv[i];
        load_musl(args,argv+argc+1);
    }
    static const char error[]="dreamyOS: application loader failed\n";
    BSD(4,2,error,sizeof error-1,0,0,0);
    BSD(1,126,0,0,0,0,0);
    __builtin_trap();
}
