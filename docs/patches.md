# Kernel patches

Setup applies the files in deps/patches in filename order to the
xnu-8020.101.4 source tree. Later patches can modify files introduced by
earlier patches, so retain that order. The setup script detects an applied
prefix before attempting further changes.

| Patch | Purpose |
| --- | --- |
| [0001-linux-host-portability.patch](../deps/patches/0001-linux-host-portability.patch) | Linux host paths, build commands and configuration portability. |
| [0002-upstream-bugfixes.patch](../deps/patches/0002-upstream-bugfixes.patch) | Upstream source fixes needed by the selected compiler. |
| [0003-kextsymboltool-linux.patch](../deps/patches/0003-kextsymboltool-linux.patch) | Linux kextsymboltool behavior and informational export mismatches. |
| [0004-prismxnu-bringup.patch](../deps/patches/0004-prismxnu-bringup.patch) | Built-in platform expert, RTC, NVRAM resource, CPU registration and boot stubs. |
| [0005-prismxnu-xfs.patch](../deps/patches/0005-prismxnu-xfs.patch) | Initial XNU-native root filesystem and kext-free root mount support. |
| [0006-prismxnu-video-console-mirror.patch](../deps/patches/0006-prismxnu-video-console-mirror.patch) | Mirror kernel console messages to the GOP framebuffer. |
| [0007-prismxnu-nvram-panic-log.patch](../deps/patches/0007-prismxnu-nvram-panic-log.patch) | Save early panic output in an EFI NVRAM variable. |
| [0008-prismxnu-cpuid-accept-unknown-intel.patch](../deps/patches/0008-prismxnu-cpuid-accept-unknown-intel.patch) | Accept unknown Intel family-6 models using a fallback CPU family. |
| [0009-prismxnu-warn-instead-of-panic-on-hybrid-Intel-P-E-c.patch](../deps/patches/0009-prismxnu-warn-instead-of-panic-on-hybrid-Intel-P-E-c.patch) | Relax symmetric-topology checks for hybrid Intel processors. |
| [0010-prismxnu-polled-xhci-keyboard.patch](../deps/patches/0010-prismxnu-polled-xhci-keyboard.patch) | Polled xHCI keyboard and hub bring-up. |
| [0011-dreamyos-xfs.patch](../deps/patches/0011-dreamyos-xfs.patch) | Large root images and private writable mappings. |
| [0011a-dreamyos-branding.patch](../deps/patches/0011a-dreamyos-branding.patch) | dreamyOS branding while retaining the existing panic-variable name. |
| [0012-dreamyos-display-tls-tcg.patch](../deps/patches/0012-dreamyos-display-tls-tcg.patch) | Userspace framebuffer access, TLS and TCG clock fallback. |
| [0013-dreamyos-threads.patch](../deps/patches/0013-dreamyos-threads.patch) | Thread lifecycle interfaces used by the musl port. |
| [0014-dreamyos-input-signals.patch](../deps/patches/0014-dreamyos-input-signals.patch) | Input controls and signal support. |
| [0015-dreamyos-xfs-tmp.patch](../deps/patches/0015-dreamyos-xfs-tmp.patch) | Writable RAM tree and larger directories. |
| [0016-dreamyos-damage-wheel.patch](../deps/patches/0016-dreamyos-damage-wheel.patch) | Rectangular display updates and mouse wheel input. |
| [0017-dreamyos-pty.patch](../deps/patches/0017-dreamyos-pty.patch) | Pseudo-terminal initialization. |
| [0018-dreamyos-graphics-console.patch](../deps/patches/0018-dreamyos-graphics-console.patch) | Transfer framebuffer ownership to the desktop and restore the text console. |
| [0019-dreamyos-xfs-hardlinks.patch](../deps/patches/0019-dreamyos-xfs-hardlinks.patch) | Hard links for temporary regular files. |
| [0020-dreamyos-tsc-crystal.patch](../deps/patches/0020-dreamyos-tsc-crystal.patch) | Intel CPUID crystal/TSC frequency handling. |
| [0021-dreamyos-gop-write-combining.patch](../deps/patches/0021-dreamyos-gop-write-combining.patch) | GOP write-combining validation and batched scanline copies. |
| [0022-dreamyos-ramdisk-physmap.patch](../deps/patches/0022-dreamyos-ramdisk-physmap.patch) | Validate ramdisk ranges and map them through the physical map. |
| [0023-dreamyos-commpage-init.patch](../deps/patches/0023-dreamyos-commpage-init.patch) | Publish initialized commpage pointers safely. |
| [0024-dreamyos-sysv-msg.patch](../deps/patches/0024-dreamyos-sysv-msg.patch) | System V message selectors and musl MSG_EXCEPT handling. |
| [0025-dreamyos-musl-elf.patch](../deps/patches/0025-dreamyos-musl-elf.patch) | Execute supported x86_64 musl ELF PIEs through the Mach-O launcher. |
| [0026-dreamyos-shm-private.patch](../deps/patches/0026-dreamyos-shm-private.patch) | Private copy-on-write POSIX shared-memory mappings. |
| [0027-dreamyos-procfs.patch](../deps/patches/0027-dreamyos-procfs.patch) | Register the Linux-style procfs implementation with XNU. |

## Related implementation

The procfs implementation is maintained in ports/procfs and copied into the
fetched kernel by xnu-build.sh. Loader changes live in xnu-loader. Init,
filesystem image generation and kernel collection wrapping live in tools.
These sources are maintained directly in this repository.

Read [Architecture](architecture.md) for the platform and runtime layout,
[Boot](boot.md) for hardware diagnostics and [Limitations](limitations.md)
for the consequences of development stubs and relaxed build checks.

To apply newly added patches to an existing checkout, run the setup tree
stage, rebuild the kernel and regenerate the image.

```sh
./deps/setup.sh --tree
./xnu-build.sh -j"$(nproc)"
./xnu-boot.sh --no-run
```
