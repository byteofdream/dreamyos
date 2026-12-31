/* This library is opened only by the test's runtime dlopen call. */
#include <dlfcn.h>
#include <string.h>

extern const char *dreamy_name(void);
static int runs;
_Thread_local int dreamy_plugin_value = 41;

__attribute__((constructor)) static void setup(void)
{
    const char *name = dreamy_name();
    /* Exercise recursive access to the loader while constructing a plugin. */
    const char *(*lookup)(void) = dlsym(RTLD_DEFAULT, "dreamy_name");
    ++dreamy_plugin_value;
    if (name && lookup && !strcmp(name, "dreamyOS") && !strcmp(name, lookup())) ++runs;
}

int dreamy_plugin_runs(void)
{
    return runs;
}
