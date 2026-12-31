/* Bootstrap the musl dynamic linker as an ELF interpreter inside a Mach-O
 * process. It owns relocation, dependencies and TLS for all ELF programs. */
#include "xnu.h"
#define BSD(n,a,b,c,d,e,f) xnu_raw(n,(long)(a),(long)(b),(long)(c),(long)(d),(long)(e),(long)(f),0)
#define LD_PATH "/lib/ld-musl-x86_64.so.1"
struct elf_header {
    unsigned char ident[16];
    unsigned short type, machine;
    unsigned version;
    unsigned long entry, phoff, shoff;
    unsigned flags;
    unsigned short ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct elf_segment {
    unsigned type, flags;
    unsigned long offset, vaddr, paddr, filesz, memsz, align;
};
static long load_musl_image(const char *program, const char **args, const char **env)
{
    struct elf_header h;
    struct elf_segment seg[32];
    long fd = BSD(5, LD_PATH, 0, 0, 0, 0, 0);
    if (fd < 0) return fd;
    if (BSD(3,fd,&h,sizeof h,0,0,0) != sizeof h ||
        h.ident[0]!=127 || h.ident[1]!='E' || h.ident[2]!='L' || h.ident[3]!='F' ||
        h.ident[4]!=2 || h.ident[5]!=1 || h.type!=3 || h.machine!=62 ||
        h.phnum>32 || h.phentsize!=sizeof seg[0] || h.phoff>4096) return -8;
    unsigned long len = h.phnum * sizeof seg[0];
    if (BSD(153,fd,seg,len,h.phoff,0,0) != (long)len) return -8;
    unsigned long end = 0;
    int executable = 0;
    for (int i=0; i<h.phnum; i++) {
        struct elf_segment *s = &seg[i];
        if (s->type != 1) continue;
        if (s->vaddr > 0x1000000 || s->memsz > 0x1000000 || s->filesz > s->memsz ||
            s->offset > 0x1000000 || (s->flags & 3) == 3) return -8;
        if (s->vaddr+s->memsz > end) end = s->vaddr+s->memsz;
        if ((s->flags & 1) && h.entry>=s->vaddr && h.entry<s->vaddr+s->filesz) executable=1;
    }
    if (!executable || h.phoff+len>end) return -8;
    long base = BSD(197,0,end,3,0x1002,-1,0);
    if (base < 0) return base;
    for (int i=0; i<h.phnum; i++) {
        struct elf_segment *s = &seg[i];
        if (s->type != 1 || !s->memsz) continue;
        long p = base+s->vaddr;
        if (BSD(153,fd,p,s->filesz,s->offset,0,0) != (long)s->filesz) return -5;
        int prot = (s->flags&4 ? 1 : 0) | (s->flags&2) | (s->flags&1 ? 4 : 0);
        long r = BSD(74,p&~4095L,s->memsz+(p&4095),prot,0,0,0);
        if (r < 0) return r;
    }
    BSD(6,fd,0,0,0,0,0);
    /* The Darwin stack already holds all strings. Size the new ELF entry
     * stack for the vectors passed by execve, including long linker lines. */
    unsigned long argc=0, envc=0;
    while (args[argc]) argc++;
    while (env[envc]) envc++;
    unsigned char entropy[16];
    if (BSD(500,entropy,16,0,0,0,0)<0) return -5;
    /* argc, loader, up to four extra arguments, two NULLs and 14 aux pairs. */
    unsigned long stack[argc+envc+8+2*14] __attribute__((aligned(16)));
    unsigned i=1;
    stack[i++]=(long)LD_PATH;
    if (program) {
        stack[i++]=(long)"--argv0";
        stack[i++]=(long)(*args ? *args++ : program);
        stack[i++]=(long)"--";
        stack[i++]=(long)program;
    }
    while (*args) stack[i++]=(long)*args++;
    stack[0]=i-1;
    stack[i++]=0;
    while (*env) stack[i++]=(long)*env++;
    stack[i++]=0;
#define AUX(key,val) do { stack[i++]=key; stack[i++]=(unsigned long)(val); } while(0)
    AUX(3,base+h.phoff); AUX(4,h.phentsize); AUX(5,h.phnum); AUX(6,4096);
    AUX(7,base); AUX(9,base+h.entry);
    long uid=BSD(24,0,0,0,0,0,0), euid=BSD(25,0,0,0,0,0,0);
    long gid=BSD(47,0,0,0,0,0,0), egid=BSD(43,0,0,0,0,0,0);
    AUX(11,uid); AUX(12,euid); AUX(13,gid); AUX(14,egid);
    AUX(23,uid!=euid || gid!=egid); AUX(25,entropy); AUX(31,program ? program : LD_PATH); AUX(0,0);
#undef AUX
    __asm__ volatile("mov %0, %%rsp; jmp *%1" :: "r"(stack), "r"(base+h.entry) : "memory");
    __builtin_unreachable();
}

/* Existing launchers supply musl's command-line options themselves. */
static inline long load_musl(const char **args, const char **env)
{
    return load_musl_image(0, args, env);
}
