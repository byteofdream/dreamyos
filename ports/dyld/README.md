# dreamyOS dynamic linker

XNU starts `/usr/lib/dyld` for an x86_64 Mach-O executable with
`LC_LOAD_DYLINKER` and `LC_MAIN`. This small `MH_DYLINKER` has no imports
or relocations. It retains XNU's original argument stack and starts the
ported musl interpreter with the ELF PIE `/usr/lib/dyld-musl`. The second
stage applies Mach-O rebases, binds both regular and lazy pointers before
execution, runs library constructors, then calls `main(argc, argv, envp)`.
The return value becomes the process exit status through musl.

## Build and test

From the project root, after `./deps/setup.sh`, use the same work directory
as the Weston build. The first command downloads the pinned dependencies.

```sh
work=$PWD/BUILD/graphics
ports/weston/fetch.sh "$work"
ports/musl/build.sh "$work"
ports/dyld/build.sh "$work"
```

`build.sh` and `dreamy-cc` use `BUILD/graphics` by default. Pass another
work directory as the first argument to share a different build cache.
The wrapper builds the test, its startup library and a separate runtime plugin.
The files in `$work/dyld-root/` belong in the guest root alongside the
ported `$work/musl/lib/libc.so` installed as `/lib/ld-musl-x86_64.so.1`.
The test expects the equivalent of `DREAMY_TEST=ok /usr/bin/dyld-test hello`
in the guest. A successful run exits with status 0 and prints both lines.

```text
dyld-test: dlopen Mach-O + ELF OK
dyld-test: dreamyOS Mach-O + musl OK (argv=hello env=ok)
```

## Build an application

Use ordinary Clang C options with `dreamy-cc`. It selects musl headers,
Mach-O output and the project's ld64. To build a small C program and a
Mach-O dependency, run these commands with `work` set as above.

```sh
cc=ports/dyld/dreamy-cc
cat > "$work/demo.c" <<'C'
#include <stdio.h>
extern const char *dreamy_name(void);
int main(void) { puts(dreamy_name()); }
C
"$cc" "$work" -O2 -shared -Wl,-install_name,/usr/lib/libdemo.dylib \
  ports/dyld/testlib.c -o "$work/libdemo.dylib"
"$cc" "$work" -O2 "$work/demo.c" -L"$work" -ldemo -o "$work/demo"
```

Place `demo` under `/usr/bin` and `libdemo.dylib` at its absolute install
name in the guest tree before packaging the root filesystem.

For an ELF dependency, generate a link-time stub from the guest library,
then add the corresponding `-l` option when linking the application.

```sh
lib=/usr/lib/libwayland-client.so.0
ports/dyld/elf-tbd.sh "$work/sysroot$lib" "$lib" > "$work/dyld/libwayland-client.tbd"
"$cc" "$work" -I"$work/headers/usr/include" client.c -lwayland-client -o "$work/client"
```

Install the actual shared object and its ELF dependencies in the guest.
The loader resolves `.so` dependencies through musl's `dlopen` and `dlsym`.
The generated `libSystem.tbd` declares the C symbols of the ported musl.
Its install name, `/usr/lib/libmusl.dylib`, refers to musl already in memory.
The `.tbd` files stay on the build host.

## Loading plugins at runtime

A Mach-O program can use musl's `<dlfcn.h>` with either format. For a
Mach-O library, call `dlopen("/usr/lib/libplugin.dylib", RTLD_NOW)` and
`dlsym(handle, "dreamy_plugin_runs")`. Use C symbol names without the extra
Mach-O underscore. See [test.c](test.c) and [plugin.c](plugin.c).

- Absolute `.dylib` paths load the library and its `LC_LOAD_DYLIB` dependencies.
  Constructors run once per path, in dependency order. `dlclose` leaves the
  image mapped, matching musl's lifetime policy. Calls for ELF libraries and
  their handles go to musl directly.
- Choose `RTLD_NOW` or `RTLD_LAZY`. Both bind eagerly. The default is
  `RTLD_LOCAL`. A handle searches its own dependency tree. `RTLD_GLOBAL`
  also publishes the tree to `RTLD_DEFAULT` and `dlopen(NULL, RTLD_NOW)`.
- Failed loads and lookups return `NULL`. Read the calling thread's error
  once with `dlerror()`. The Mach-O interface rejects `RTLD_NEXT`,
  `RTLD_NOLOAD` and `RTLD_NODELETE`.
- A recursive mutex protects the image list. Constructors may call the
  loader on their own thread. Avoid waiting in a constructor for another
  thread that needs the loader.

## Thread-local variables

C programs and Mach-O libraries can declare `_Thread_local` variables.
At first access the loader copies that image's initialized data and zeroes
the remaining thread-local storage. A pthread key owns each thread's copy
and frees it at thread exit. For an exported thread-local variable,
`dlsym` returns its address in the calling thread. The test plugin exercises
this lookup after updating a thread-local variable in its constructor.

The x86_64 descriptor thunk preserves general registers other than the
result in RAX, flags, x87 state and XMM registers. Use the default target
without AVX. Alignments up to 1 MiB are supported. C++ thread-local
initializers and destructors are unsupported.

## Scope

- The supported target is x86_64 C with the port's musl ABI and available
  XNU syscall adapters. Apple's libSystem, frameworks and Objective-C runtime
  are outside the port.
- Use the bundled linker, classic `LC_DYLD_INFO_ONLY` pointer fixups and
  absolute load paths. Chained fixups, weak-definition coalescing, re-exports,
  and `@rpath` search are unsupported.
- The Mach-O loader tracks up to 64 images, with up to 64 direct dependencies
  and 16 segments per image. Symbol lookup accepts C names up to 1022 bytes.
