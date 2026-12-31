# Testing

## Guest integration tests

Build and run a dedicated test image after preparing the toolchain and kernel.

```sh
XNUBOOT_WORK="$PWD/BUILD/runtime-test" ./xnu-boot.sh --test-runtime
```

Init exercises procfs, the dynamic linker, musl adapters, pthreads, PTYs,
the shell and GNU Coreutils. After the desktop starts, Cinnamon's test
script checks the display, settings, application dependencies and tools.

| Area | Test sources |
| --- | --- |
| Kernel procfs | `ports/procfs/test.c` |
| Mach-O linking and plugins | `ports/dyld/test.c`, `testlib.c`, `plugin.c` |
| musl adapters and IPC | `ports/musl/test.c` |
| Threads and synchronization | `ports/musl/test-threads.c` |
| Pseudo-terminals | `ports/musl/test-pty.c` |
| Coreutils | `ports/coreutils/test.sh` |
| Display, wallpaper and GTK icons | `ports/cinnamon/test-desktop.py` |
| Clock, timezones and permissions | `ports/cinnamon/test-time.py` |
| File identification and MIME | `ports/cinnamon/test-file.py` |
| GIO monitoring | `ports/mate/test-file-monitor.c` |
| Qt palettes and Kate action icons | `ports/mate/test-icons.cpp` |
| Desktop coordination and application checks | `ports/cinnamon/test.sh` |

The date/time test temporarily changes guest clock and timezone settings
and restores them. Clock setters also reach the guest's CMOS RTC. Use an
isolated VM when running these tests.

Review `BUILD/runtime-test/serial.log` for each test's result and a final
`cinnamon-test: PASS`. The desktop remains running after tests finish.
Investigate nonzero wait statuses, test failure messages, tracebacks and
kernel panics even if another suite reports success.

For terminal-only logging, use a headless QEMU display.

```sh
XNUBOOT_WORK="$PWD/BUILD/runtime-test" \
XNUBOOT_DISPLAY=none XNUBOOT_SERIAL=stdio \
  ./xnu-boot.sh --test-runtime
```

`dreamy-perf` supplies additional guest CPU, clock and directory-listing
measurements. The GUI driver in `tools/test-desktop.py` targets the earlier
MATE layout and requires Pillow. It does not validate the Cinnamon desktop.

## Loader file I/O

The loader has host-side mock EFI tests for reads, transfer retries and
ramdisk allocation. Run from the repository root with GNU-EFI headers installed.
Set `GNU_EFI_DIR` for a prefix outside `/usr`.

```sh
inc=${GNU_EFI_DIR:-/usr}/include/efi
mkdir -p BUILD/qa
cc -std=c11 -no-pie -fshort-wchar -ffunction-sections -Wl,--gc-sections \
  -DGNU_EFI_USE_MS_ABI -Ixnu-loader/include \
  -I"$inc" -I"$inc/x86_64" -I"$inc/.." \
  xnu-loader/src/fileio.c xnu-loader/src/lowmem.c \
  xnu-loader/tests/fileio.c -o BUILD/qa/fileio-test
BUILD/qa/fileio-test
```

The high-memory path can also be exercised with QEMU machine option
`q35,max-ram-below-4g=1536M`, 3072 MiB of RAM and a large ramdisk.
Check for a high-memory reservation followed by a successful root mount.

## Cleanup script

The cleanup regression tests use temporary mock checkouts. They test actual
deletion there, source preservation, dry-run behavior, repeated cleanup,
paths containing spaces and symlink boundaries. The real checkout's
dependencies and images remain untouched.

```sh
python3 tools/test-clean.py
```

## Host validation

Desktop fetch tests use local APK fixtures with the real checksum and
extraction tools. They cover empty, partial and corrupt caches, repeat
downloads, shared applications, Cinnamon, Kitty and development headers.
Missing cache entries produce no checksum errors. Invalid downloads must
still fail verification. No network access is needed.

```sh
python3 tools/test-fetch.py
```

The setup regression tests run stage 1 in temporary cached checkouts without
network access. They cover development and runtime termcap libraries, user
linker flags, missing libraries, build diagnostics and repeated setup.
They also compile and run the local UUID generator, checking UUID size,
version and variant without linking libuuid.

```sh
python3 tools/test-setup.py
```

After changing build scripts, validate shell syntax and Python parsing,
then build an image. Keep generated files under `BUILD`.

```sh
find ports tools -name '*.sh' -exec bash -n {} ';'
bash -n deps/setup.sh
bash -n xnu-env.sh && bash -n xnu-build.sh && bash -n xnu-boot.sh
./xnu-boot.sh --no-run
```

Read the [limitations](limitations.md) before treating a successful test
run as evidence of broader hardware or application compatibility.
