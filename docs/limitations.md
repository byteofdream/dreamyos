# Limitations

dreamyOS is an experimental development system. Hardware behavior varies,
and successful QEMU tests do not establish support for every physical machine.

## Applications and platform services

- The runtime supports selected x86_64 musl applications through XNU
  adapters. General Linux syscall ABI compatibility, glibc applications and
  Linux kernel modules are unavailable.
- Apple's libSystem, application frameworks, Objective-C runtime and
  ordinary macOS applications are outside the current runtime.
- The Mach-O dynamic linker targets C programs with bounded image tables
  and classic fixups. Its [scope notes](../ports/dyld/README.md#scope) list
  unsupported loader and C++ thread-local features.
- Networking, audio servers, NetworkManager, UPower and several other
  desktop system services are unavailable. Related settings have limited
  functionality. The battery icon indicates unknown state.
- Screen locking is disabled. Account Details and standalone Go kittens
  are unavailable.

## Storage and hardware

- The root image is read-only. User files and settings live in RAM and
  disappear at shutdown. Swap and persistent writes are unavailable.
- Rendering uses Mesa llvmpipe on the CPU. Hardware GPU acceleration is
  unavailable. Recovery through narrower llvmpipe or Pixman can reduce speed.
- CPU support targets Intel x86_64. AMD support is unavailable.
- USB support is a polled bring-up implementation with boot-protocol
  keyboard limits. USB storage and a general USB stack are unavailable.
- Timezones reset to `Etc/UTC` on reboot. Network time synchronization is
  unavailable. Manual clock writes treat the CMOS RTC as UTC.

## Build and security

- Kernel export checks are relaxed by patch `0003`. Build success includes
  informational export-list mismatches.
- The DriverKit generator stand-in supplies kernel RPC glue while
  user-space-only methods return `kIOReturnUnsupported`. It does not provide
  a complete user-space DriverKit environment.
- Stock Clang uses conservative replacements for Apple's allocation-type
  builtins, reducing the precision of kernel allocation typing.
- The DEVELOPMENT kernel is unsigned. Build signing adapters are no-ops.
- Boot bring-up includes placeholder kernel facilities and security-related
  stubs. This system has not been security-hardened for production use.

Preserve serial output when reporting failures. The [boot guide](boot.md)
explains the handoff indicators and early-panic logging requirements.
