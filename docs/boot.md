# Boot and hardware troubleshooting

## Deploying an image

`./xnu-boot.sh --no-run` writes the FAT32 boot image to `BUILD/boot/esp.img`.
When updating an existing UEFI boot volume, deploy all three files from
the same build to their matching paths.

| Path on boot volume | Contents |
| --- | --- |
| `EFI/BOOT/BOOTX64.EFI` | UEFI loader |
| `EFI/BOOT/kernel` | Kernel collection |
| `ramdisk.img` | Root filesystem image |

The loader and kernel must agree on ramdisk mapping. Patch `0022` enables
kernel access through the permanent physical map, including above 4 GiB.
Older kernels can fault when accessing an image placed by the newer loader.

## Kernel arguments

The loader accepts `EFI/BOOT/boot-args.txt`. Its contents replace the default
kernel command line. Retain the defaults when adding a diagnostic switch.

```text
-v debug=0x219 -nogzalloc_mode keepsyms=1 serial=3 gopconsole=1
```

| Switch | Purpose |
| --- | --- |
| `gopwc=0` | Disable GOP write combining for diagnosis |
| `xhci_kbd=0` | Disable the polled xHCI input driver |
| `svam=1` | Enable firmware runtime virtual-address-map setup |

Runtime address-map setup is disabled by default because firmware on the
bring-up machine could hang in `SetVirtualAddressMap()`. Firmware runtime
calls, including the NVRAM panic writer, require successful setup. The
platform's CMOS clock access is independent of that firmware RTC interface.

## Ramdisk reads

The loader disables the boot watchdog, reads local files in chunks up to
1 MiB, resumes short reads and retries transfer failures with 64 KiB reads.
Progress is reported every 32 MiB. Empty files and premature EOF stop boot,
leave the error visible for 15 seconds and return control to firmware.

For images of at least 128 MiB, allocation first tries contiguous reserved
RAM between 1 and 4 GiB, then memory above 4 GiB. High memory uses a 1 MiB
transfer buffer below 4 GiB for firmware reads. Small images prefer the
legacy address `0x2820000`, which also provides a low-memory fallback.

Look for the ramdisk reservation, its address and size, and the eventual
`xfs: mounted` message. The [loader tests](testing.md#loader-file-io) cover
short reads, retry and placement behavior.

## CPU support

Use the boot script's Intel Skylake defaults in QEMU. The original XNU
release recognizes Intel family-6 models through Ice Lake. Patch `0008`
provides a fallback for unknown Intel models, and patch `0009` relaxes
symmetric-topology checks for hybrid P-core/E-core systems. AMD support
is unavailable.

These checks run before the framebuffer console and EFI runtime mapping.
An early CPU failure can therefore leave the screen at the loader's last
message. The loader's CPU report compares against the original model table
and can still warn about a model accepted by the patched kernel. A loader
warning alone does not establish the cause of a later failure.

The platform expert registers processors from the ACPI MADT. Serial output
reports the number of logical processors and each started CPU. Patch `0020`
uses CPUID crystal/TSC ratios when firmware omits frequency information.

## Console and framebuffer ownership

Patch `0006` mirrors kernel console output to the GOP framebuffer after
`vcattach()`. Patch `0018` transfers framebuffer ownership when Weston
presents its first frame. During the desktop session, diagnostics continue
on serial. Init restores text mode with `DREAMY_TEXT` after session exit.

QEMU's default GTK display exposes VGA and Serial tabs. The Serial virtual
console is also reachable through `Ctrl+Alt+3`. The serial log is saved to
`BUILD/boot/serial.log`, or the selected `XNUBOOT_WORK` directory.

```sh
XNUBOOT_DISPLAY=none XNUBOOT_SERIAL=stdio ./xnu-boot.sh --console
```

The GOP log identifies the PAT mapping and initial frame-copy timing. Use
`gopwc=0` to compare uncached behavior when investigating display corruption.

## Handoff checkpoints

The loader draws a stage line, a hexadecimal value and ten progress cells
directly into the GOP framebuffer. They remain usable after firmware
`ConOut` has stopped. Green cells indicate completed stages and red marks
indicate reported failures.

| Step | Milestone |
| --- | --- |
| 1 | Entered the exit-boot-services sequence |
| 2 | Refreshed the memory map |
| 3 | Computed usable memory size |
| 4 | Issued `ExitBootServices()` |
| 5 | Boot services exited successfully |
| 6 | Attempted runtime mapping or displayed `SVAM SKIPPED` |
| 7 | Prepared the runtime-services table |
| 8 | Relocated the memory map |
| 9 | Copied the kernel image |
| 10 | Jumped to the kernel |

All ten completed cells place the failure after loader handoff. The kernel
clearing the strip shows that its video console initialization was reached.
The loader mutes firmware console mirroring once the strip is active so
firmware scrolling cannot move it. Serial logging continues.

## Early panic logs

Patch `0007` stores up to 2 KiB of an early panic buffer in the EFI variable
`prismxnu-panic-log`, using vendor GUID
`1e5f6a7b-2c3d-4e5f-a6b7-c8d9eafb0c1d`. The variable name is retained for
compatibility with older images. This path requires working runtime services
and a panic before the graphical console becomes live.

On the next boot, the loader displays the saved log and deletes the variable.
It preserves the log on screen by skipping the normal splash. QEMU must
reuse the same writable OVMF variable store to exercise this across boots.
The boot script normally copies a clean template on each invocation.

## USB input

The polled xHCI driver performs PCI power-up, firmware ownership handoff,
controller setup, root-port resets, hub enumeration and HID boot reports.
It handles keyboard hotplug, lock-key LED reports and desktop mouse input.
Serial messages identify controller, port and enumeration failures.

The keyboard bring-up limits include twelve devices per controller, fifteen
downstream ports per hub and five route-string levels. Keyboards use the
boot protocol and a US keymap. General USB storage support is unavailable.

```sh
XNUBOOT_USB_KBD=1 XNUBOOT_USB_HUB=1 ./xnu-boot.sh --console
```

## Desktop startup failures

Capture serial output around the first Weston error and its exit status.
`EXC_CORPSE_NOTIFY` by itself does not identify the original fault. Check
the renderer name, first-frame message, Xwayland readiness and Cinnamon
session messages. Init logs any renderer recovery attempts. See
[Desktop](desktop.md#rendering) for that sequence.
