#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char *dreamy_name(void);

static void (*volatile release)(void *) = free;

static int test_plugin(void)
{
    const char *path = "/usr/lib/libplugin.dylib";
    if (dlopen("/usr/lib/missing.dylib", RTLD_NOW) || !dlerror() || dlerror()) return 3;
    if (dlopen(path, RTLD_NOW | RTLD_NOLOAD) || !dlerror()) return 4;
    void *local = dlopen(path, RTLD_LAZY | RTLD_LOCAL);
    if (!local) return 5;
    int (*runs)(void) = dlsym(local, "dreamy_plugin_runs");
    int *value = dlsym(local, "dreamy_plugin_value");
    if (!value || *value != 42) return 13;
    const char *(*dependency)(void) = dlsym(local, "dreamy_name");
    if (!runs || runs() != 1 || !dependency || strcmp(dependency(), "dreamyOS")) return 6;
    if (dlsym(RTLD_DEFAULT, "dreamy_plugin_runs") || !dlerror() || dlerror()) return 7;
    if (dlclose(local)) return 8;
    void *global = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
    if (!global || dlsym(RTLD_DEFAULT, "dreamy_plugin_runs") != (void *)runs || runs() != 1)
        return 9;
    if (dlclose(global)) return 10;
    void *elf = dlopen("libc.so", RTLD_NOW);
    if (!elf) return 11;
    size_t (*length)(const char *) = dlsym(elf, "strlen");
    if (!length || length("dreamyOS") != 8 || dlclose(elf)) return 12;
    return 0;
}

int main(int argc, char **argv, char **envp)
{
    const char *name = dreamy_name();
    const char *value = getenv("DREAMY_TEST");
    if (argc != 2 || strcmp(argv[1], "hello") || !envp || !*envp ||
        !value || strcmp(value, "ok") || !name || strcmp(name, "dreamyOS")) {
        printf("dyld-test: bad argv, environment or dylib initialization\n");
        return 1;
    }
    char *copy = malloc(32);
    if (!copy) return 2;
    strcpy(copy, name);
    int status = test_plugin();
    if (status) {
        const char *error = dlerror();
        printf("dyld-test: dlopen check %d failed (%s)\n", status, error ? error : "unexpected result");
        release(copy);
        return status;
    }
    printf("dyld-test: dlopen Mach-O + ELF OK\n");
    printf("dyld-test: %s Mach-O + musl OK (argv=%s env=%s)\n", copy, argv[1], value);
    release(copy);
    return 0;
}
