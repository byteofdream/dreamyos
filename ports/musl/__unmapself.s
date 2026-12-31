/* A joiner may unmap the thread stack as soon as __thread_list_lock is
 * released. From that point through thread termination use only registers. */
.text
.global __unmapself, __dreamy_end_thread
.hidden __unmapself, __dreamy_end_thread, __thread_list_lock
.type __unmapself,@function
__unmapself:
    mov $0x2000049,%eax       /* munmap on detached thread exit */
    syscall
.type __dreamy_end_thread,@function
__dreamy_end_thread:
    lea __thread_list_lock(%rip),%rsi
    xor %edx,%edx
    xchg %edx,(%rsi)
    mov $0x101,%edi           /* UL_COMPARE_AND_WAIT | ULF_WAKE_ALL */
    xor %edx,%edx
    mov $0x2000204,%eax       /* __ulock_wake */
    syscall
    xor %edi,%edi
    xor %esi,%esi
    xor %edx,%edx
    xor %r10d,%r10d
    mov $0x2000169,%eax       /* bsdthread_terminate */
    syscall
    ud2
