/* Forward the six syscall arguments past musl's cancellation flag. */
.text
.global __cp_begin, __cp_end, __cp_cancel, __syscall_cp_asm
.hidden __cp_begin, __cp_end, __cp_cancel, __syscall_cp_asm, __cancel, __dreamy_syscall
.type __syscall_cp_asm,@function
__syscall_cp_asm:
__cp_begin:
    cmpl $0,(%rdi)
    jne __cp_cancel
    mov %rsi,%rdi
    mov %rdx,%rsi
    mov %rcx,%rdx
    mov %r8,%rcx
    mov %r9,%r8
    mov 8(%rsp),%r9
    mov 16(%rsp),%rax
    mov %rax,8(%rsp)
    jmp __dreamy_syscall
__cp_end:
__cp_cancel:
    jmp __cancel
