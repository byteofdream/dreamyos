# Architecture

## Build components

The cross-build adapts XNU's makefiles to a Linux host and supplies the
Darwin target tools they expect.

| Component | Location | Purpose |
| --- | --- | --- |
| LLVM 14.0.6 | `deps/llvm14` | Target C/C++ compiler |
| cctools | `deps/toolchain/linux/iphone/bin` | Mach-O linker, assembler and binary tools |
| macOS 12.3 SDK | `deps/sdk/MacOSX12.3.sdk` | Target headers, libraries and local kernel overlay |
| Host tools and adapters | `deps/host/bin` | MIG, tcsh, unifdef, xcrun, compiler wrappers and build shims |
| Host compatibility headers | `deps/hostinc` | Linux host includes and Apple compiler builtin substitutes |
| DriverKit stand-in | `deps/iig-impl` | Kernel-side RPC glue used by the IIG adapter |
| Kernel patches | `deps/patches` | Linux build support and dreamyOS kernel changes |

`xnu-env.sh` selects paths and the SDK. `xnu-build.sh` copies procfs sources
into the fetched kernel and invokes XNU's own Makefiles. Setup builds the
open-source firehose buffer from libdispatch into the SDK overlay.

The `xnu-clang` wrappers select the Darwin target, use ld64 and filter
unsupported Apple compiler flags. `xcrun` supplies SDK paths and tool
lookups. The signing and property-list adapters support the build's
unsigned development configuration.

## Boot flow

The UEFI loader is a fork of the PureDarwin project's
[xnu-loader](https://github.com/PureDarwin/xnu-loader), with dreamyOS-specific
boot and hardware bring-up changes. Its original BSD 3-Clause license is
preserved in [xnu-loader/LICENSE](../xnu-loader/LICENSE). DreamyByte Labs
modifications carry a separate BSD 3-Clause
[license](../xnu-loader/LICENSE.DreamyByte-Labs).

1. `tools/make-kc.py` creates a minimal `MH_FILESET` kernel collection. It
   appends `LC_FILESET_ENTRY` in existing header padding and marks the image
   with `MH_DYLIB_IN_CACHE`.
2. The UEFI loader reads the kernel and ramdisk, prepares the device tree
   and `boot_args`, leaves boot services and enters XNU.
3. The built-in platform expert supplies RTC, platform identity, CPU
   registration and the IOKit resources needed for boot.
4. XNU mounts the root image, devfs and procfs and executes `/sbin/launchd`.
5. The project's init starts the runtime and graphical session.

A bare kernel image reaches an unsupported kernel-collection path during
early allocation initialization. The collection wrapper is therefore part
of the normal boot process. [Boot](boot.md) explains the handoff and diagnostics.

## Runtime and application formats

The native application entry points use Mach-O. Ported musl provides the C
runtime and translates supported Linux-style operations to XNU calls.
Most packaged desktop programs retain their Alpine x86_64 ELF payloads and
start through generated Mach-O launchers. The payloads live under
`/usr/libexec/dreamy-elf/`.

The separate [Mach-O dynamic linker](../ports/dyld/README.md) supports C
executables and libraries using this musl ABI. Linux ABI support remains
partial, and the runtime does not supply Apple's application frameworks.

## Display and desktop

Weston uses its headless backend and the `dreamy.so` module to present
frames through the XNU GOP framebuffer interface. Mesa llvmpipe provides
software OpenGL rendering. Rootful Xwayland supplies the X display used by
Cinnamon and applications.

Init transfers framebuffer ownership to the compositor and keeps kernel
diagnostics on serial. The session supervises Xwayland, private D-Bus
instances, Cinnamon components and the initial terminal. The desktop user
is `dreamy` with UID 1000.

## Source layout

| Path | Contents |
| --- | --- |
| `docs/` | Build, runtime and maintenance documentation |
| `deps/` | Setup script, patches, host shims and compatibility headers |
| `ports/cinnamon/` | Desktop staging, session, settings, Qt theme and tests |
| `ports/coreutils/` | GNU tools, launch support and tests |
| `ports/dyld/` | Mach-O dynamic linker and compiler wrapper |
| `ports/mate/` | Shared X11, GTK, Kate, LLVM, Python and icon staging, plus the earlier MATE port |
| `ports/musl/` | XNU syscall, thread, signal, IPC and terminal adapters |
| `ports/procfs/` | Kernel procfs implementation and tests |
| `ports/shell/` | Shell launcher and default profile |
| `ports/weston/` | Compositor output, input and staging |
| `tools/` | Init, kernel collection and filesystem builders, diagnostics and tests |
| `xnu-loader/` | UEFI loader sources, tests and build files |
| `xnu-src/` | Fetched and patched XNU tree |
| `BUILD/` | Local generated files and dependency caches |

The default image excludes the MATE session, panel and file manager. Shared
files in `ports/mate` remain part of the Cinnamon build.
