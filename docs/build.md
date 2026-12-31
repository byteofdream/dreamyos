# Build guide

## Host requirements

Use an x86_64 Linux host with disk space for extracted toolchains, SDKs,
kernel output and desktop package caches. Initial setup and uncached desktop
builds require network access.

| Area | Required tools |
| --- | --- |
| Kernel and setup | Git, curl, tar with xz/gzip, Make, GCC, G++, Clang, binutils, Flex, Bison, m4, Python 3, autoconf/automake, libtool and an ncurses/termcap runtime library |
| Boot image | CMake, GNU-EFI development files, mtools, dosfstools |
| Running the guest | QEMU for x86_64 and OVMF firmware |
| Optional artwork regeneration | Python with Pillow |

The build searches `BUILD/host/bin` for locally unpacked host tools and can
use GNU-EFI and OVMF under `BUILD/host/usr`. These local installations are
machine-specific. A new checkout can use distribution-installed packages.

## First build

```sh
./deps/setup.sh
./xnu-build.sh -j"$(nproc)"
./xnu-boot.sh
```

Setup obtains the target toolchain and SDK, builds host tools, fetches XNU,
applies the patches and prepares the SDK overlay. The kernel build produces
`xnu-src/BUILD/obj/DEVELOPMENT_X86_64/kernel.development`. The target is an
unsigned DEVELOPMENT kernel with LTO and build warnings-as-errors disabled.

The boot script wraps the kernel in a collection, builds the runtime and
desktop, formats the root image, compiles the UEFI loader and starts QEMU.
Desktop package locks live beside their ports as `*.sha256`. Fetch scripts
validate package digests before extraction and retain a local cache. The
toolchain setup has its own upstream URLs and source revisions in
`deps/setup.sh`.

Host tool build logs are saved as `deps/build/mig.log` and
`deps/build/tcsh.log`. Setup prints the last 40 lines when either build fails.
The tcsh build accepts versioned ncurses runtime libraries such as
`libtinfo.so.6`, including Fedora installations without `ncurses-devel`.
If no usable termcap library exists, install `ncurses-devel` on Fedora or
`libncurses-dev` on Debian/Ubuntu. XNU's host UUID generation uses the local
compatibility header and does not require libuuid development files.

## Updating an existing tree

```sh
./deps/setup.sh --tree
./xnu-build.sh -j"$(nproc)"
./xnu-boot.sh --no-run
```

Rebuild kernel changes before combining them with a newer loader or runtime.
High-address ramdisks require patch `0022`.

Setup supports `--stage1` for tools and SDK preparation, `--tree` for XNU
and patches, and `--stage2` for the firehose library. Full setup generates
exported kernel headers when needed. To regenerate those headers explicitly,
run `./xnu-build.sh exporthdrs` before `./deps/setup.sh --stage2`.

## Image modes

| Command | Result |
| --- | --- |
| `./xnu-boot.sh` | Desktop image and QEMU session |
| `./xnu-boot.sh --no-run` | Build image only |
| `./xnu-boot.sh --console` | Small console echo image |
| `./xnu-boot.sh --test-runtime` | Desktop image with guest integration tests |
| `./xnu-boot.sh --no-loader` | Reuse the existing UEFI loader |

The desktop root is 928 MiB and its FAT32 boot image is 992 MiB by default.
Console mode uses a 16 MiB root and a 128 MiB boot image. Keep console and
test outputs separate from an image you want to retain.

```sh
XNUBOOT_WORK="$PWD/BUILD/console" ./xnu-boot.sh --console --no-run
XNUBOOT_WORK="$PWD/BUILD/runtime-test" ./xnu-boot.sh --test-runtime
```

## Configuration

| Variable | Default or purpose |
| --- | --- |
| `XNU_KERNEL` | Kernel path under `xnu-src/BUILD/obj/DEVELOPMENT_X86_64` |
| `XNU_SRC` | Kernel source directory, defaults to `xnu-src` |
| `XNU_CLANG` | Target compiler, defaults to `deps/llvm14/bin/clang` |
| `LD64` | Boot-script Mach-O linker, defaults to `deps/host/bin/ld64` |
| `XNU_LOADER` | Loader path, defaults to `BUILD/loader/xnu-loader.efi` |
| `XNUBOOT_WORK` | Image output directory, defaults to `BUILD/boot` |
| `XNUBOOT_GRAPHICS` | Runtime build/cache directory, defaults to `BUILD/graphics` |
| `XNUFS_SIZE_MB` | Root image size in MiB |
| `XNUFS_LABEL` | Root label, defaults to `dreamyOS` |
| `XNUBOOT_ESP_SIZE` | FAT32 image size in MiB |
| `GNU_EFI_DIR` | GNU-EFI prefix, normally `/usr` or the local host prefix |
| `OVMF_CODE`, `OVMF_VARS` | Firmware and clean variable-store template |
| `XNUBOOT_ACCEL` | `auto`, `kvm` or `tcg` |
| `XNUBOOT_CPU` | Override the selected Intel CPU model |
| `XNUBOOT_MEM` | Guest RAM in MiB, defaults to `3072` |
| `XNUBOOT_SMP` | Virtual CPU count, defaults to 2 on KVM and 1 on TCG |
| `XNUBOOT_DISPLAY` | QEMU display, defaults to `gtk` |
| `XNUBOOT_SERIAL` | `vc`, `stdio` or `file`, defaults to `vc` |
| `XNUBOOT_MONITOR` | Optional QEMU monitor argument |
| `XNUBOOT_USB_KBD`, `XNUBOOT_USB_MOUSE` | USB input, enabled for desktop mode |
| `XNUBOOT_USB_HUB` | Keyboard behind a USB hub when set to `1` |

KVM is selected when `/dev/kvm` is accessible. Its default CPU is
`Skylake-Client,tsc-frequency=3000000000`. TCG uses a reduced Skylake feature
set. CPU support and deployment are covered in [Boot](boot.md).

```sh
XNUBOOT_DISPLAY=none XNUBOOT_SERIAL=stdio ./xnu-boot.sh --console
```

Generated files and cleanup are described in [Maintenance](maintenance.md).
