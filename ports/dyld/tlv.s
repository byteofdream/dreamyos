/* Clang's Darwin TLV call passes the descriptor in RDI and expects all
 * registers except the result in RAX to survive. Save SysV volatile GPRs,
 * flags and SSE/x87 state around the C helper. The other GPRs are callee-saved. */
.text
.hidden tlv_access
.globl tlv_bootstrap
.hidden tlv_bootstrap
.type tlv_bootstrap,@function
tlv_bootstrap:
    pushq %rbp
    movq %rsp,%rbp
    pushfq
    pushq %rdi
    pushq %rsi
    pushq %rdx
    pushq %rcx
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    andq $-16,%rsp
    subq $512,%rsp
    fxsave64 (%rsp)
    call tlv_access
    fxrstor64 (%rsp)
    leaq -72(%rbp),%rsp
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rcx
    popq %rdx
    popq %rsi
    popq %rdi
    popfq
    popq %rbp
    ret
.size tlv_bootstrap,.-tlv_bootstrap
.section .note.GNU-stack,"",@progbits
