/* Darwin x86-64 BSD ABI. Fork and pipe return a second result in RDX. */
#ifndef DREAMY_XNU_H
#define DREAMY_XNU_H
static inline long xnu_raw(long number, long a, long b, long c, long d, long e, long f,
                           long *second)
{
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    long result;
    unsigned char failed;
    __asm__ volatile("syscall; setc %1"
        : "=a"(result), "=qm"(failed), "+d"(c)
        : "a"(number | 0x2000000L), "D"(a), "S"(b), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "cc", "memory");
    if (second) *second = c;
    return failed ? -result : result;
}

/* Query the CPUs XNU made available to the scheduler. Firmware and CPUID
 * can describe additional processors that never came online. */
static inline unsigned xnu_active_cpus(void)
{
    int mib[]={6,25}, count=0; /* CTL_HW, HW_AVAILCPU (hw.activecpu) */
    unsigned long len=sizeof count;
    if (xnu_raw(202,(long)mib,2,(long)&count,(long)&len,0,0,0)<0 ||
        len!=sizeof count || count<1) return 1;
    return count;
}
#endif
