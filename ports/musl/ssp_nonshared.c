/* Alpine's Clang links -lssp_nonshared even on x86_64. Forward the local
 * entry point to musl without defining a second stack guard in the PIE. */
extern _Noreturn void __stack_chk_fail(void);

__attribute__((visibility("hidden"))) _Noreturn void __stack_chk_fail_local(void)
{
    __stack_chk_fail();
}
