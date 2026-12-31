/* musl 1.2.5 pthread_create uses exactly one CLONE_* combination and
 * passes (entry, stack, flags, arg, &td->tid, td, &__thread_list_lock).
 * Other forms of Linux clone have no equivalent in this XNU port. */
.text
.global __clone
.hidden __clone, __set_thread_area, __thread_list_lock
.type __clone,@function
__clone:
    mov $-38,%eax
    cmp $0x7d0f00,%edx
    jne .Ldone
    lea __thread_list_lock(%rip),%rax
    cmp %rax,8(%rsp)
    jne .Lunsupported
    and $-16,%rsi
    sub $32,%rsi
    mov %rdi,(%rsi)
    mov %rcx,8(%rsi)
    mov %r8,16(%rsi)
    mov %r9,24(%rsi)
    movl $0,(%r8)
    lea .Lchild(%rip),%rdi
    mov %rsi,%rdx
    xor %r10d,%r10d
    mov $0x44524d59,%r8d
    mov $0x2000168,%eax       /* bsdthread_create */
    syscall
    jc .Lfailed
    mov 16(%rsi),%rdx
    mov %eax,(%rdx)           /* publish tid before child enters libc */
.Ldone:
    ret
.Lunsupported:
    mov $-38,%eax
    ret
.Lfailed:
    mov $-11,%eax
    ret
.Lchild:
    mov 24(%rsp),%rdi
    call __set_thread_area
    mov 16(%rsp),%rdx
.Lready:
    cmpl $0,(%rdx)
    jne .Lstart
    pause
    jmp .Lready
.Lstart:
    mov 8(%rsp),%rdi
    call *(%rsp)              /* musl's start or start_c11 never returns */
    ud2
