# Documentation

Start with the [build guide](build.md) to assemble and boot dreamyOS.
Commands in these guides run from the repository root unless stated otherwise.

| Guide | Contents |
| --- | --- |
| [Build](build.md) | Host requirements, setup stages, images and configuration |
| [Desktop](desktop.md) | Cinnamon, applications, themes, time and session defaults |
| [Architecture](architecture.md) | Toolchain, boot flow, runtime and source layout |
| [Boot](boot.md) | UEFI deployment, CPU support, console, USB and panic diagnosis |
| [Filesystems](filesystems.md) | Root image format, writable RAM tree and procfs |
| [Patches](patches.md) | Ordered XNU patches and their purposes |
| [Testing](testing.md) | Guest tests, loader tests and validation commands |
| [Limitations](limitations.md) | Hardware, compatibility, persistence and security boundaries |
| [Maintenance](maintenance.md) | Generated files, caches, cleanup and repository hygiene |

## Component notes

- [Mach-O dynamic linker and application builds](../ports/dyld/README.md)
- [UEFI loader](../xnu-loader/README.md)
- [DriverKit interface generator stand-in](../deps/iig-impl/README.md)
- [dreamyOS Night artwork](../ports/mate/artwork/README.md)
