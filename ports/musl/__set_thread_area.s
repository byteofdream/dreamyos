.text
.global __set_thread_area
.hidden __set_thread_area
.type __set_thread_area,@function
__set_thread_area:
    mov $0x3000003,%eax  /* thread_fast_set_cthread_self64 */
    syscall
    xor %eax,%eax
    ret
