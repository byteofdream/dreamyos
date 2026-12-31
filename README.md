# dreamyOS

An experimental x86_64 operating system built around Apple's
`xnu-8020.101.4` kernel. It cross-builds on Linux and boots through UEFI.

The desktop runs Cinnamon, Nemo, kitty and Kate on Xwayland and Weston,
with Mesa llvmpipe software rendering. The runtime includes ported musl,
a Mach-O dynamic linker, GNU Coreutils, LLVM tools and Linux-style procfs.

## Build and run

Use an x86_64 Linux host. Install the tools listed in the
[build guide](docs/build.md#host-requirements), then run from the project root.

```sh
./deps/setup.sh
./xnu-build.sh -j"$(nproc)"
./xnu-boot.sh
```

Build an image without launching QEMU with `./xnu-boot.sh --no-run`.
The boot image is written to `BUILD/boot/esp.img`.
Use `./xnu-boot.sh --console` for the small console image or
`./xnu-boot.sh --test-runtime` for guest integration tests.

## Status

This is a development system with partial hardware and application support.
**User files and settings in `/tmp/home` disappear on shutdown.** Networking,
audio, persistent storage writes and general Linux binary compatibility
remain unavailable. Read the [limitations](docs/limitations.md) before use.

## Documentation

- [Build instructions and configuration](docs/build.md)
- [Desktop, applications and appearance](docs/desktop.md)
- [Architecture and source layout](docs/architecture.md)
- [Boot, hardware and troubleshooting](docs/boot.md)
- [Filesystem and procfs](docs/filesystems.md)
- [Kernel patch catalogue](docs/patches.md)
- [Testing](docs/testing.md)
- [Repository maintenance](docs/maintenance.md)

The [documentation index](docs/README.md) also links to the dynamic linker,
DriverKit stand-in and artwork notes.

## Acknowledgements

The UEFI loader is a fork of
[PureDarwin's xnu-loader](https://github.com/PureDarwin/xnu-loader).
The Linux cross-build approach draws on HakiOS
(`oosexgang/hackios-xnu-kernel`). Third-party components retain their own
licenses, including XNU's Apple license in the fetched source tree and the
[loader licenses](xnu-loader/README.md#license).
