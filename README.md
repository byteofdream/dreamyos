# dreamyOS

dreamyOS is an experimental x86_64 operating system built around Apple's XNU
kernel. It cross-builds on Linux and boots via UEFI in QEMU.

* Target release: **`xnu-8020.101.4`** — the kernel that shipped in **macOS 12.3
  “Monterey”**.
* Configuration: `ARCH_CONFIGS=X86_64`, `KERNEL_CONFIGS=DEVELOPMENT` (a debug-ish
  kernel; `BUILD_WERROR=0`, `BUILD_LTO=0`).
* Result: a genuine **Mach-O 64-bit x86_64** kernel, `kernel.development`, which
  **boots under QEMU + OVMF** through `bsd_init()`, mounts an `xfs` root and
  `devfs`, and **starts a userspace pid 1** — see [Booting](#booting).

Run `./xnu-boot.sh` for Cinnamon on Xwayland, Weston and Mesa llvmpipe, or `./xnu-boot.sh --console`
for a smaller serial console image. The UEFI loader hands XNU a kernel
collection and a ramdisk. XNU starts IOKit, mounts the [XNU File System](#the-xnu-file-system)
and devfs, then starts `/sbin/launchd`, the project's Mach-O init.
Early panic logs survive a reboot through [NVRAM](#the-panic-log-in-nvram).

## Result

The build artifact is:

```
xnu-src/BUILD/obj/DEVELOPMENT_X86_64/kernel.development
```

```
$ file xnu-src/BUILD/obj/DEVELOPMENT_X86_64/kernel.development
Mach-O 64-bit x86_64 executable, flags:<NOUNDEFS|PIE>

$ deps/host/bin/otool -hv xnu-src/BUILD/obj/DEVELOPMENT_X86_64/kernel.development
Mach header
      magic  cputype cpusubtype  caps    filetype ncmds sizeofcmds      flags
MH_MAGIC_64   X86_64        ALL  0x00     EXECUTE    21       4528   NOUNDEFS PIE

$ deps/host/bin/otool -l .../kernel.development | grep -A2 'segname __TEXT'
  segname __TEXT
   vmaddr 0xffffff8000200000

$ deps/host/bin/nm .../kernel.development | wc -l
48579
```

## Quick start

Use an x86_64 Linux host with `git curl make gcc binutils flex bison m4 python3`,
`autoconf` (for `mig`) and the `uuid`/`libuuid` headers. The boot image needs
CMake, GNU-EFI, mtools and dosfstools. Install QEMU for x86_64 and OVMF to run
it. The first desktop build downloads the pinned Alpine packages, checks their
SHA-256 digests and caches them under `BUILD/graphics/`.

```bash
# 1. Fetch/build the toolchain, SDK and host tools; clone XNU; apply patches.
./deps/setup.sh

# 2. Build the kernel (and the export/symbol-set post-processing).
./xnu-build.sh -j"$(nproc)"

# 3. Wrap it in a kernel collection and boot it in QEMU.
./xnu-boot.sh
```

When updating a checkout with a built toolchain, run `./deps/setup.sh --tree`
and rebuild the kernel before booting to pick up new XNU patches.

Run `./xnu-boot.sh --no-run` to produce `BUILD/boot/esp.img` without starting
QEMU. The desktop defaults to a 928 MiB ramdisk in a 992 MiB FAT32 image.
For an existing UEFI boot volume, copy **all three files from the same image**
to their matching paths on the volume.

* `EFI/BOOT/BOOTX64.EFI`
* `EFI/BOOT/kernel`
* `ramdisk.img` at the volume root

The loader can place the ramdisk above the bootstrap mapping. An older
kernel without patch `0022` can fault when it first accesses that memory.

`deps/setup.sh` is idempotent and can be re-run. Sub-steps are available if a
step needs redoing: `--stage1` (tools/SDK/host tools), `--tree` (clone + patch
XNU), `--stage2` (rebuild `libfirehose_kernel.a`).

## Desktop

Cinnamon runs as `dreamy` (UID 1000) with Muffin, Nemo and a kitty terminal.
The original dark pixel-art dreamyOS Night wallpaper is preserved. Mint-Y
provides application, folder and settings icons. The interface uses 125% text
scaling, 120 DPI and a 24-pixel Adwaita cursor. The UI uses
the upstream dark Cinnamon shell and GTK Adwaita-dark. The GTK theme directory
imports GTK's bundled dark CSS, including its window decorations. Qt 6 uses
the dreamyOS platform theme with a dark Fusion palette and GTK integration
for fonts and native dialogs. A matching KDE color scheme supplies Kate's
application palette. KTextEditor selects its dark editor theme automatically.
Per-user KDE color choices can override the system defaults. The complete Mint-Y
icon theme includes HiDPI, large bitmap and legacy sizes. Identical files
share relative symlink aliases to keep the boot ramdisk small.
Qt uses upstream Breeze Dark icons for readable actions on dark surfaces.
Breeze and Breeze Dark also supply KDE-specific action icons, including
Kate's editor and tool views. The power applet shows an unknown-battery icon
while its power service is unavailable and includes an icon for Power Settings.
The wallpaper's 4K PNG and editable generator are in `ports/mate/artwork/`.

The pinned Cinnamon packages and staging code are in `ports/cinnamon/`.
They share the cached X11, Kate, LLVM and Python dependencies with the earlier
MATE port. MATE's session, panel and file manager are absent from the default
image. Python 3.15 serves Cinnamon settings while Python 3.12 serves kitty
0.31 and pylsp. Kitty uses X11 with llvmpipe and starts a `/bin/sh` shell. Its
initial configuration is copied to `~/.config/kitty/kitty.conf` without replacing
an existing user configuration. Standalone Go kittens are unavailable.

Xwayland exposes emulated modes up to 5K. The session reapplies the GOP mode
after Muffin acquires its desktop D-Bus name, so the X11 desktop matches the
physical framebuffer. This avoids rendering a larger virtual desktop and
shrinking its controls into the output.

Weston first starts with native llvmpipe CPU features and up to eight physical
core workers. Init waits for the first successful framebuffer update before
starting the desktop. If Weston crashes or fails to present within 60 seconds,
init retries with 128-bit llvmpipe using SSE4.1, then with the Pixman renderer.
Each attempt gets a fresh Wayland connection. Recovery attempts are reported
in the serial log and can reduce rendering performance. Successful startup
keeps the native renderer and rectangular framebuffer updates.

* Open Cinnamon Settings (`cinnamon-settings`) for appearance, keyboard,
  mouse, panel and window preferences. Shared settings use dconf.
* Nemo handles directories. Kate, Clang, LLD, clangd and pylsp remain installed.
* The `file` utility and its compiled libmagic database identify file formats,
  including ELF, Mach-O, images and text. `file --mime-type PATH` prints a MIME
  type. Public application entry points are Mach-O launchers, with their ELF
  payloads under `/usr/libexec/dreamy-elf/`.
* MATE System Monitor is available in the Cinnamon menu and as
  `mate-system-monitor`. CPU, memory and process information comes from the
  Linux-compatible procfs. Network graphs have no traffic while the guest
  has no IP networking. Swap is unavailable.
* Date & Time (`cinnamon-settings calendar`) supports manual date/time changes
  and IANA time zones with daylight-saving rules. The region/city selector
  operates without the optional TimezoneMap library. A small root-owned
  `dreamy-timedated` implements the timedate1 D-Bus methods through XNU,
  authorizes the local desktop user and retains XNU's clock permissions.
  The initial zone is Etc/UTC. Running musl applications and the panel clock
  reload changes to the system tzfile. The time state and selected zone live
  in RAM, so the zone resets after reboot. Manual clock changes also update
  the CMOS RTC, which is treated as UTC. Network time synchronization is
  unavailable and its switch is disabled.
* The guest has private session and system D-Bus sockets. Linux system
  services such as NetworkManager, ConsoleKit, UPower and audio servers are
  unavailable. Controls for those services have limited functionality.
  Screen locking is disabled. Account Details remains unavailable because
  its platform dependencies are absent.
  The settings launcher isolates page import failures so the remaining pages
  continue to open.

**The home directory `/tmp/home` lives in RAM.** User files, Trash and
settings disappear when the guest shuts down.

Run `dreamy-perf` in the terminal to check the online CPU count, llvmpipe
worker limit and directory listing times for `/` and `/dev`. It also checks
the monotonic clock against the TSC when CPUID reports a complete frequency.

Use `./xnu-boot.sh --test-runtime` for the kernel, musl, pthread and Cinnamon
guest checks. The Cinnamon checks cover wallpaper and theme defaults, GIO
monitoring, file format and MIME identification, physical resolution, cursor
size, PNG/SVG icons across menu and
desktop sizes, Qt editor action icons, dark GTK and Qt widget palettes,
XNU clock setters, live time-zone
reloads, calendar controls, privilege checks, introspection,
settings dependencies, kitty configuration, application handlers and
development tools. The older MATE GUI driver is in `tools/test-desktop.py`
and does not validate Cinnamon.

### Linux compatibility

The guest runs XNU. Mach-O launchers start selected x86_64 Alpine ELF programs
through the ported musl, which translates supported operations to XNU. The
project also has a [Mach-O dynamic linker](ports/dyld/README.md). There is no
general Linux syscall ABI, glibc runtime or Linux kernel module support.

## How it works

XNU assumes it is being built on macOS by Apple's toolchain. The project supplies
each missing piece and then points the existing XNU makefiles at it.

| Component | Location | Why |
| --------- | -------- | --- |
| `cctools` (Mach-O binutils) | `deps/toolchain/linux/iphone/bin` | the Mach-O linker `ld64` (609), `as`, `otool`, `strip`, `nmedit`, `libtool`, `size`, … Linux has no Mach-O linker. |
| `clang 14.0.6` | `deps/llvm14` | the **target** compiler; closest upstream release to the Apple clang 13/14 that built macOS 12 (modern clang rejects some of this code). |
| `MacOSX12.3.sdk` | `deps/sdk/MacOSX12.3.sdk` | Apple's headers and libraries (Xcode 13.3). |
| host tools | `deps/src` → `deps/host/bin` | `mig` (built from `bootstrap_cmds`), `unifdef`, and `tcsh` — XNU's `SETUP/config/doconf` is a **csh** script. |
| `libfirehose_kernel.a` | SDK overlay | the `os_log` firehose buffer; open source but not part of the XNU tarball. |
| shims | `deps/host/bin` | `xcrun`, `xnu-clang`/`xnu-clang++`, `iig`, `codesign`, `plutil`, `sw_vers`, `install` — see below. |
| host includes | `deps/hostinc` | let XNU's *host* tools compile against glibc, and `xnu_clang_compat.h` supplies the Apple-clang builtins stock clang lacks. |
| DriverKit stand-in | `deps/iig-impl` | replacement for Apple's closed-source `iig`; see `deps/iig-impl/README.md`. |
| XNU patches | `deps/patches` | the few makefile and source edits the Linux build needs. |

The `deps/host/bin` shims are the glue:

* **`xnu-clang`** wraps `clang 14`, forces `-target x86_64-apple-macos12.3`, links
  with `ld64`, force-includes `xnu_clang_compat.h`, and drops flags only Apple's
  clang understands (`-fapple-kext-vtable-verify`, `-Werror*`, …).
* **`xcrun`** answers `-sdk`, `-find`, `-show-sdk-*` from the environment
  (`xnu-env.sh`) instead of Xcode.
* **`iig`** hands out the DriverKit headers the SDK already contains under
  `Kernel.framework`, plus the generated `.iig.cpp` stand-in.
* **`codesign`, `plutil`, `sw_vers`, `install`** are no-ops/adapters so the
  makefiles' macOS-only steps succeed.

`deps/setup.sh` then runs four stages: **stage1** (everything in the table except
the last two rows), **tree** (clone XNU at the tag and apply `deps/patches/`),
**exporthdrs** (generate `EXPORT_HDRS/`), and **stage2** (`libfirehose_kernel.a`).
`./xnu-build.sh` is then a thin wrapper around XNU's own `make`.

## Booting

`./xnu-boot.sh` builds the kernel collection, assembles a UEFI ESP and runs
QEMU. Four things stand between `kernel.development` and a booting kernel.

**1. The kernel has to be a kernel collection (KC).** macOS never boots a bare
kernel Mach-O. It boots a *kernel collection*: a `MH_FILESET` Mach-O with one
`LC_FILESET_ENTRY` per component (the kernel plus every prelinked kext). XNU
checks this early:

```
PE_get_primary_kc_format()   MH_FILESET ? KCFormatFileset : KCFormatDynamic
```

and a bare `MH_EXECUTE` therefore comes out as `KCFormatDynamic`, for which
`kalloc_type_view_parse()` (`osfmk/kern/kalloc.c`) has no parser:

```
panic: kalloc_type_view_parse: couldn't parse kalloc_type_view structs
       for kc_format = 2
```

Apple builds the collection with `kcgen`/`kmutil`, which exist only on macOS, so
XNU's own build cannot emit one. `tools/make-kc.py` does the minimal wrap
instead: it sets `filetype = MH_FILESET`, sets `MH_DYLIB_IN_CACHE` (which both
XNU's `kernel_mach_header_is_in_fileset()` and `xnu-loader` key off), and appends
a single `LC_FILESET_ENTRY` pointing back at the kernel's own header. Nothing
moves — the new command goes into the alignment padding that already sits between
the end of the load commands and the first section.

**2. QEMU must present a supported Intel CPU.** The default
`XNUBOOT_ACCEL=auto` uses KVM when `/dev/kvm` is accessible, otherwise TCG.
KVM defaults to two virtual CPUs with `Skylake-Client,tsc-frequency=3000000000`.
TCG defaults to one Skylake client CPU with unsupported features disabled.
On Intel hardware, patch `0020` reads the crystal frequency from CPUID leaf
`0x15` if EFI omits `ARTFrequency`. When the ratio is unavailable XNU can use
the loader's measured TSC frequency.

**3. The kernel needs a platform expert.** With no kexts loaded, the only
`IOPlatformExpert` IOKit can find is the catch-all `IOPanicPlatform`, which
panics as soon as it starts:

```
panic(cpu 0): Unable to find driver for this platform: "ACPI".
      @IOPlatformExpert.cpp:2314
```

Apple's expert, `AppleACPIPlatformExpert`, is closed source
(`AppleACPIPlatform.kext`) and there is no way to prelink it here. Instead
`0004-prismxnu-bringup.patch` adds one, `prismPlatformExpert` (a subclass
of the open-source `IODTPlatformExpert`), links it into the kernel and matches it
through the built-in personality table `gIOKernelConfigTables` — the same
mechanism the kernel already uses for `IOPanicPlatform`. The device tree the
loader supplies has a root node with `compatible = "ACPI"`, which is what the
personality matches.

The expert does the part of `AppleACPIPlatform`'s job that a kext-free kernel
still needs:

* **RTC.** It publishes an `IORTC` (`prismRTClock`) over the MC146818/CMOS clock
  in I/O ports `0x70`/`0x71`, and overrides `getGMTTimeOfDay()`/`setGMTTimeOfDay()`
  so the calendar starts at wall-clock time. The read/write algorithm follows
  Linux `drivers/rtc/rtc-mc146818-lib.c` (`mc146818_avoid_UIP()` /
  `mc146818_get_time()`); the century register index comes from the ACPI FADT, as
  in Linux `drivers/rtc/rtc-cmos.c`.
* **NVRAM.** It publishes an `IONVRAM`: a RAM-backed `IONVRAMController` holding
  a synthesized Open Firmware/CHRP image (header + `common`/`system` partitions,
  adler32 and CHRP checksums), exposed on `/chosen` as
  `nvram-bank-size`/`nvram-proxy-data` where a real `boot.efi` passes the EFI
  variable store. `/options` becomes the `IODTNVRAM` that `IONVRAMCHRPHandler`
  parses.
* **Platform UUID.** It publishes `IOPlatformUUID` directly from the
  `/options platform-uuid` (or the `/efi/platform system-id` hardware UUID).
  `IOPlatformExpert::registerNVRAMController()` would instead call
  `generatePlatformUUID()`, whose SHA-1 lives in the closed corecrypto kext
  (`g_crypto_funcs == NULL` here) and faults.
* **CPUs / SMP.** It walks the ACPI MADT with `acpi_get_cpu_apic_ids()` and
  registers every enabled logical processor through `ml_processor_register()`,
  then publishes the count with `ml_set_max_cpus()` and brings the application
  processors online. This is the job `AppleACPICPU` normally does; the whole MP
  implementation (`smp_init()`, `cpu_topology_sort()`, `intel_startCPU()`, the
  INIT-SIPI trampoline, the `pstart` slave entry) is already in the kernel, but
  nothing called the registration entry point on x86. The `cpu_id_t` has to be
  an `IOCPU` object, so the expert also provides a minimal `prismCPU` subclass
  of `IOCPU`. `-smp N` now really yields N schedulable CPUs:

  ```
  dreamyOS platform: ACPI MADT reports 4 logical processor(s)
  Started cpu 1 (lapic id 00000001)
  Started cpu 2 (lapic id 00000002)
  Started cpu 3 (lapic id 00000003)
  dreamyOS platform: 4 CPU(s) registered and started
  mcache: 4 CPU(s), 64 bytes CPU cache line size
  ```

* **The `IOBSD` resource.** It registers a do-nothing `prismIOResourcesClient`
  with `IOProviderClass = IOResources`. `IOResources` records the resources
  published to it in its `IOResourceMatched` property only while it has at least
  one match — `IOService::doServiceMatch()` computes the property inside its
  `matches->getCount()` arm — and the personality catalogue is keyed by
  `IOProviderClass`, so with no kexts nothing ever matches `IOResources` and the
  property stays unset. `IOFindBSDRoot()` (`iokit/bsddev/IOKitBSDInit.cpp`) then
  waits its entire 30-second timeout for `IOBSD` to show up there before giving
  up with `!BSD` (its failure path). With the client that wait returns at once,
  so `!BSD` is no longer printed at all:

  ```
  ifnet_attach: ... interface stf0 ... Proceeding.     <- the 30 s stalled here
  rooting via boot-uuid from /chosen: dd5c6498-...
  ```

Without the RTC and NVRAM resources, `IOKitInitializeTime()`
(`bsd_init.c` → `IOStartIOKit.cpp`) blocks for 30 s on each — a 58-second stall
between `dreamyOS platform: platform expert started` and `mcache: N CPU(s)…`.
With them the gap is gone.

Three more gaps that normally only a kext fills are handled by small in-tree
stubs in the same patch: the pthread function table (normally registered by
`com.apple.kec.pthread`), the kernel PRNG (normally installed by the corecrypto
kext), and the AES mode table (`g_crypto_funcs`, also corecrypto — `tcp_init()`
builds a TCP fast open key at boot). See [Patches](#patches).

**4. The kernel needs a root device.** A root device normally arrives as an
`IOMedia` published by a storage kext (AHCI/NVMe/virtio) with an HFS+/APFS
volume on it. Neither exists here, so the loader supplies the root as a
**ramdisk**: `xnu-boot.sh` builds an `xfs` image with `tools/mkxfs.py`, the
loader maps it into memory, adds it to the device tree and the `/chosen` memory
map as `RAMDisk`, and appends `rd=md0` to the boot arguments. `IOFindBSDRoot()`
resolves `rd=md0` through `mdevlookup(0)`, so the boot never waits for `IOMedia`.
For example, a desktop boot with space at 1 GiB produces these log entries.

```
RAMDisk: reserved high memory at 0x40000000
loaded ramdisk.img RAMDisk phys=0x40000000 size=0x30000000
DT: RAMDisk at 0x40000000 size=0x30000000
BSD root: md0, major 2, minor 0
xfs: mounted "dreamyOS" (196608 blocks, 1 AG(s), ...)
```

For images of at least 128 MiB the loader tries to reserve contiguous RAM
between 1 and 4 GiB, then at or above 4 GiB. In the latter case it uses a
1 MiB transfer buffer below that boundary for firmware disk I/O. Small
images prefer the legacy address `0x2820000`, which also serves as a fallback
for larger images that fit in the bootstrap mapping. XNU validates the
range against the kernel allocation or the EFI memory map and accesses the
disk through the permanent physical map with `ml_boot_ramdisk_map()`.

The loader requests that firmware disable the boot watchdog. Local disk reads
use chunks of up to 1 MiB, with a 64 KiB retry on transfer errors and progress
every 32 MiB. See the [loader notes](xnu-loader/README.md#ramdisk-loading-on-x86-64)
for high-memory and short-read tests.

`./xnu-boot.sh --console` performs the following steps.

```bash
python3 tools/make-kc.py .../kernel.development BUILD/boot/kernel.kc   # KC
clang ... -o BUILD/boot/init tools/init.c                             # pid-1 init
python3 tools/mkxfs.py -l 'dreamyOS' -s 16 --init BUILD/boot/init \
        BUILD/boot/ramdisk.img                                        # xfs root
cmake -S xnu-loader -B BUILD/loader -DARCH=x86_64 -DGNU_EFI_DIR=/usr
cmake --build BUILD/loader
mkfs.vfat + mcopy BOOTX64.EFI + kernel + ramdisk -> BUILD/boot/esp.img # ESP
qemu-system-x86_64 -machine q35 -m 3072 -accel kvm -cpu Skylake-Client,... ...
```

The console build defaults to a 16 MiB ramdisk and a 128 MiB ESP. Both builds
log serial output to `BUILD/boot/serial.log`. Use `--no-loader` to reuse the
compiled loader. `XNUFS_SIZE_MB` and `XNUBOOT_ESP_SIZE` override the two image
sizes in MiB. `XNU_KERNEL`, `XNUBOOT_CPU`, `XNUBOOT_MEM`, `XNUBOOT_SMP`,
`XNUBOOT_WORK`, `OVMF_CODE` and `OVMF_VARS` override the other defaults.

### The graphical console

XNU keeps exactly one console for `kprintf()` — `cons_ops_index` is either the
serial port or the framebuffer — and the boot args carry `serial=3`
(`SERIALMODE_OUTPUT | SERIALMODE_INPUT`), so `PE_init_console()` switches it to
the *serial* console. The framebuffer is not dead even so: `vcattach()`
(`osfmk/console/video_console.c`) replays the kernel message buffer into the
GOP framebuffer once at startup, so a QEMU window shows the beginning of the
boot and then freezes.

`0006-prismxnu-video-console-mirror.patch` keeps the graphical console live:
`_cnputc()` now also draws to the video console when the serial console is the
selected one, gated on a `vc_live_output` flag that `vcattach()` sets only after
its replay (so the early log is not drawn twice). The serial log, and the
bring-up init's `/dev/console` on the UART, are unchanged. With that, the QEMU
GTK window shows the whole boot through to the init banner.

For desktop boots, patch `0018` releases the video console when Weston submits
the first full frame. During that session, only the compositor writes to the
framebuffer. Diagnostics continue on serial. When the session exits, PID 1
requests `DREAMY_TEXT` to restore the video console and its previous mirror mode.

The serial log reports the GOP mapping (`PAT WC` or `UC-`) and time to copy
the first frame. To disable write combining for diagnosis, append `gopwc=0`
to the kernel command line in `EFI/BOOT/boot-args.txt`. This file replaces the
loader defaults. To keep the other defaults, use the following line.

```
-v debug=0x219 -nogzalloc_mode keepsyms=1 serial=3 gopconsole=1 gopwc=0
```

`./xnu-boot.sh` puts the serial console in that window too: it uses
`-display gtk,show-tabs=on` with the serial port on a QEMU virtual console, so
the window has **VGA** and **Serial** tabs — the VGA tab is the live
framebuffer, the Serial tab is the interactive console (also reachable with
`Ctrl+Alt+3`). Set `XNUBOOT_DISPLAY=none XNUBOOT_SERIAL=stdio` for a
headless run that keeps the serial console on the launching terminal.

The kernel then boots through IOKit, the platform expert and all of `bsd_init()`,
mounts the `xfs` ramdisk root and `devfs`, runs the filesystem self-test, and
reaches `load_init_program()`:

```
rooting via boot-uuid from /chosen: dd5c6498-90d9-4b35-a95f-1944ebc01791
BSD root: md0, major 2, minor 0
xfs: mounted "dreamyOS" (4096 blocks, 4 AG(s), 16 inodes, uuid 00010203-0405-0607-0809-0a0b0c0d0e0f)
xfs: selftest: README.xfs   ino=100   118 bytes: VFS crc 6c45e5ad/118 vs raw crc 6c45e5ad/118 -> OK
xfs: selftest: launchd      ... -> OK
xfs: selftest: motd         ino=102    21 bytes: VFS crc 246693c7/21 vs raw crc 246693c7/21 -> OK
load_init_program: attempting to load /sbin/launchd
dreamyOS: XNU init, pid 1
dreamyOS: serial console echo ready
```

In `--console` mode the static Mach-O init (`tools/init.c`) opens
`/dev/console` using raw BSD syscalls, prints the banner and echoes input.
The
self-test reads each of those files twice — once through the normal VFS read
operation and once straight from the extent map — and compares the two CRC32c
results; see [The XNU File System](#the-xnu-file-system).

### The USB keyboard (xHCI)

Alder Lake boards have no PS/2 controller, and the target machine has no serial
port either. The only code that ever fed characters to the BSD console was
`serial_keyboard_init()`'s UART poller, so `/dev/console` (the `km` tty) never
saw a keystroke: the bring-up `init` could print its banner but could not be
typed at.

`0010-prismxnu-polled-xhci-keyboard.patch` adds `osfmk/i386/prism_xhci.c`, a
deliberately small, interrupt-free xHCI driver. One kernel thread, started right
after `serial_keyboard_init()`, does all of it:

* scans PCI with the legacy `0xCF8/0xCFC` mechanism for class `0x0C0330`
  (serial bus / USB / xHCI), forces the function to PCI D0 (UEFI can leave it
  in D3hot, where the BAR reads all-ones), enables memory space and bus
  mastering and maps the BAR with `ml_io_map()`;
* performs the USB legacy BIOS/OS handoff (`xECP` id 1: take OS ownership, wait
  for the BIOS-owned bit to clear, mask and clear the legacy SMIs), logging the
  semaphore before and after so the boot log shows whether the firmware let go.
  `HCCPARAMS1.xECP` is decoded as a DWORD offset and capabilities are accepted
  from `0x20`, the first slot after the capability registers — the first
  extended capability can sit below `CAPLENGTH`. Then it resets the controller
  and brings up the DCBAA, the command and event rings, the ERST and the
  scratchpad buffers. The event ring dequeue pointer is published as xHCI 4.9.4
  requires: pointer masked to 16 bytes, low dword first, EHB added as its own
  bit, and a read-back to flush the posted write. `CONFIG.MaxSlotsEn` is
  programmed in bits 7:0, not 15:8: a shifted write leaves real hardware with
  zero enabled slots and every `Enable Slot` command fails with `cc=9`
  (`No Slots Available`), even though QEMU tolerates it;
* powers every root port after reset (`PPC=1` controllers start with all ports
  unpowered, and an unpowered port never latches a connection) and dumps
  `PORTSC` for every port once at start-up, so the boot log proves what the
  controller can see before any driver logic runs;
* resets the root ports (resuming a U3-suspended port to U0 first, and a warm
  reset first for a cold-attached USB3 device), retries a failed
  reset/enumeration a few times and dumps that port's `PORTSC` before giving up,
  reads the descriptors of what is there, and, if it finds a HID boot-protocol
  keyboard interface, addresses the device, selects the configuration, puts the
  interface in boot protocol with no idle reports and configures its interrupt
  IN endpoint;
* enumerates external hubs too: it reads the hub descriptor, configures the hub
  slot, powers the downstream ports, resets them and walks the tree recursively,
  building the xHCI route string and (for full/low-speed devices behind a
  high-speed hub) the transaction-translator slot/port fields. USB3 hubs get
  their `SET_HUB_DEPTH`; nested hubs work up to the five route-string nibbles;
* keeps one interrupt IN transfer in flight per keyboard, decodes the 8-byte boot
  report into characters and injects them with `cons_cinput()` — the same
  function the serial keyboard thread calls — so the tty line discipline
  (`ICRNL`, echo) and `init`'s `read()` work exactly as they do over the UART.
  Num Lock, Caps Lock and Scroll Lock are tracked on the press edge and sent
  back to the keyboard as the boot-protocol output report (`SET_REPORT`), so the
  lock LEDs follow the key state instead of staying wherever the firmware left
  them. The initial state is Num Lock on (`0x01`) and Caps Lock off, matching
  what the driver uses to decide letter case; pressing Caps Lock lights the LED
  exactly when letters become uppercase;
* configures non-keyboard devices too and keeps one interrupt IN transfer in
  flight on the first HID interface that has one. A bus-powered HID device such
  as the target's VEIKK S640 tablet resets itself when it is left merely
  addressed and never sees an IN token (Linux keeps `usbhid` bound to all of its
  interfaces, which is why it stays quiet there). Devices without such an
  endpoint stay addressed and configured, and their port is marked *ignored*:
  a later self-reset neither resets the port nor re-enumerates the device, and
  its disconnect is not logged. The port is reopened after it has stayed empty
  for about five seconds, so a keyboard plugged in later is still found.

Nothing is interrupt driven and no failure panics: a controller, port, hub or
device that does not come up is logged and skipped, a disconnected device is
detached and its port rescanned — removing a hub removes its whole subtree — so
hotplug works on root ports and behind hubs. A failed keyboard transfer resets
the endpoint and re-arms the transfer (the log is throttled), so one transient
error cannot leave the keyboard with no transfer in flight. A keepalive-only HID
device that stops answering after three consecutive errors is dropped from
polling instead of being poked every 10 ms forever; its port remains ignored.
Mouse or non-boot interfaces are configured and stay addressed: releasing their
slot made every scan reset and re-enumerate them, which flooded the console and
repeatedly disturbed the hub the keyboard was attached to. More than one
keyboard may be attached at once. All
DMA comes from `IOMallocContiguous()` (physically contiguous and below 4 GiB);
on x86 that memory is cache coherent, so no cache maintenance is needed.

Every `xhci:` message goes through `console_write()` and follows the current
console routing. This keeps USB diagnostics visible during text boot and
prevents mouse clicks from scrolling the boot log over the desktop.

The boot log on QEMU's `qemu-xhci` with a `usb-hub` and a `usb-kbd` behind it
(port lines trimmed):

```
xhci: found 00:02.0 1b36:000d mmio=0x800004000
xhci: no USBLEGSUP extended capability (xECP start 0x20)
xhci: protocol USB 2.0 ports 5-8
xhci: protocol USB 3.0 ports 1-4
xhci: 00:02.0 ports=8 slots=64 ctx=32 sp=0 ppc=0 mmio=0x800004000
xhci: port 4 usb3 psc=0x000202a0 CCS=0 PP=1 PE=0 PLS=RxDetect spd=0
xhci: port 5 usb2 psc=0x000206e1 CCS=1 PP=1 PE=0 PLS=Polling spd=1
...
xhci: device 0409:55aa class 9/0/0 on root port 5
xhci: hub attached on root port 5 slot 1 ports 8 proto 0 speed 1
xhci: device 0627:0001 class 0/0/0 on route 0x2 (root port 5 level 2)
xhci: keyboard attached on route 0x2 (root port 5 level 2) slot 2 ep 0x81 mps 8 interval 7 speed 1
```

A non-keyboard HID device (for example the QEMU mouse on route `0x3`) produces
one `HID device route 0x3 ... kept alive on ep 0x81` line; a device without an
interrupt IN endpoint produces one `is not a boot keyboard ..., keeping it
addressed` line instead. Either way it is not reset or re-enumerated every scan,
and a later self-reset is silent. Typing on the keyboard is echoed
by `init`. The per-port dump is the first thing to read on real hardware:
`CCS=1` means the controller sees *something*
on that port, `PP=0` means it is unpowered, `PLS=U3` means the link is
suspended and the driver will resume it before resetting. If no port shows
`CCS=1`, the keyboard is not on that controller (or the firmware routed it
elsewhere); if a port shows `CCS=1` but no `device ...` line follows, the
`reset-failed`/`did not enable` line in the same log says why.

The service can be turned off with the boot-arg `xhci_kbd=0` (read with
`PE_parse_boot_argn()`); on a machine with no xHCI controller it logs
`xhci: no xHCI controller found` and the thread exits.

To try it in QEMU, add a controller and a keyboard (or set
`XNUBOOT_USB_KBD=1`, which makes `xnu-boot.sh` add them). Set
`XNUBOOT_USB_HUB=1` as well to put the keyboard behind a hub:

```bash
XNUBOOT_USB_KBD=1 XNUBOOT_USB_HUB=1 ./xnu-boot.sh
```

or on a raw QEMU command line:

```bash
-device qemu-xhci,id=xhci \
-device usb-hub,bus=xhci.0,port=1 \
-device usb-kbd,bus=xhci.0,port=1.2
```

In the GTK window the **VGA** tab shows the console and receives that keyboard's
input, while the Serial tab still types into the UART. With
`-monitor unix:/tmp/xhci-mon.sock,server,nowait` a real keyboard is not needed at
all (`device_add usb-kbd,bus=xhci.0,port=1.3,id=kbd2` exercises hub hotplug):

```bash
socat - UNIX-CONNECT:/tmp/xhci-mon.sock
(qemu) sendkey h
(qemu) sendkey ret
```

Limitations, on purpose: up to twelve devices per controller (hubs, keyboards
and other addressed devices together), fifteen downstream ports per hub, and
five levels in the route string;
a multi-TT high-speed hub is used in single-TT mode; US keymap only, no NKRO, and
only the HID boot protocol — a keyboard without a boot-protocol interface is
skipped. Lock LEDs follow the three lock keys, but keypad digits are always
emitted as digits (the Num Lock state is not used to switch them to navigation
keys). It is a bring-up driver, not a replacement for `IOUSBHostFamily`.

### The panic log in NVRAM

A crash that happens before `vcattach()` runs is invisible. `kprintf()` has
nowhere to go but the serial port, the framebuffer is still blank, and on
hardware without a serial port the machine just sits there looking hung — which
is precisely the symptom this tree was originally assembled to chase. So the
kernel leaves a copy of such a panic in NVRAM for the **next** boot to show.

`0007-prismxnu-nvram-panic-log.patch` adds the writer. At the end of
`SavePanicInfo()` (`osfmk/i386/AT386/model_dep.c`), if `vc_live_output` is still
false, the kernel calls `prism_nvram_save_panic_log()`, which stores the first
2 KiB of the debug buffer — the panic line, the backtrace, the register dump —
in the EFI variable `prismxnu-panic-log` (vendor GUID
`1e5f6a7b-2c3d-4e5f-a6b7-c8d9eafb0c1d`), using the firmware's runtime
`SetVariable` through `pal_efi_call_in_64bit_mode()`. If the debug buffer is
empty it stores a fixed placeholder string instead, so "died too early to say
anything" is still distinguishable from "never died".

The gate is the whole point, and it is one flag: `vc_live_output` becomes true
at the end of `vcattach()` (the flag added by
`0006-prismxnu-video-console-mirror.patch`, see
[The graphical console](#the-graphical-console)), so a panic that is already
readable on screen leaves NVRAM strictly alone.

The loader is the other half. `report_previous_panic()`
(`xnu-loader/src/main.c`) probes for the variable before it loads anything,
prints it to `ConOut` and the serial port, and deletes it, so it occupies NVRAM
for exactly one boot:

```
==== dreamyOS: panic log from a previous boot ====
panic(cpu 0 caller 0xffffff80003e7437): dreamyOS: test early panic, vc_live_output=0 @model_dep.c:621
...
==== end of previous panic log ====
```

For that to be possible the firmware's runtime services have to be virtualised
before the kernel takes over, because `pal_efi_call_in_64bit_mode()` refuses any
target below `VM_MIN_KERNEL_ADDRESS` (the runtime table otherwise still holds
physical addresses). `exit_boot_services_retry()`
(`xnu-loader/src/boot.c`) therefore calls `ExitBootServices()` **first** and
`SetVirtualAddressMap()` **second** — EDK2 answers `EFI_UNSUPPORTED` to the
opposite order, since its `mRuntime.AtRuntime` is only set by the
exit-boot-services event — handing the firmware the packed window of kernel-half
virtual addresses described in `boot_assign_runtime_vas()`, and growing `ksize`
so the window stays inside the bootstrap page tables XNU still owns.

One detail there cost a long afternoon: `SetVirtualAddressMap()` has to go
through `uefi_call_wrapper()` like every other firmware call. This loader is a
SysV x86-64 EFI application while the firmware speaks the Microsoft x86-64 ABI,
so a direct call delivers `MemoryMapSize` in `rdi` and `DescriptorVersion` in
`rdx`; the firmware reads `DescriptorSize` out of the version field, and EDK2
then rejects the map with `EFI_INVALID_PARAMETER` before it looks at it. (The
pre-`ExitBootServices` attempt looked like a different problem — it returned
`EFI_UNSUPPORTED` — only because that check runs before any argument is
touched.)

Both branches were verified on QEMU + OVMF: panicking in `machine_init()` (i.e.
before `PE_init_iokit()`) logs `dreamyOS: nvram panic log: kr=0
efi_status=0x0 len=2048`, the next boot prints and deletes the variable, and the
boot after that is clean; panicking just after `PE_init_iokit()` (video console
live) writes nothing. (The throwaway `panic()` used for those runs is not in the
tree; one line in `machine_init()` / `kernel_bootstrap()` brings it back.)

### Seeing the loader finish on hardware with no serial port

Everything the loader logs after `entry     = ...` used to go to COM1 only, so a
board without a serial port showed exactly one thing no matter where the boot
died: the frozen screen ending at that line. `xnu-loader/src/gopfb.c` fixes that
by drawing straight into the linear GOP framebuffer — which, unlike `ConOut`,
does not go away with `ExitBootServices()`. Three rows sit at the bottom of the
screen:

* **stage line** — what the loader is doing right now, in 16×32 glyphs, so it
  survives being read off a photo of the screen: `STEP 6/10 SVAM SKIPPED`. The
  font is a generated 8×16 console bitmap (`xnu-loader/src/font8x16.c`, made by
  `tools/gen-font.py`), because the loader has no text output of its own once
  `ConOut` is gone.
* **value line** — `VAL 0x...`, the last value of interest in 16 hex digits
  (`EFI_STATUS`, a CRC32, `ksize`, the entry point, ...).
* **cells** — one per handoff checkpoint, lit **green** as each one completes
  (**red** on failure), for a "how many of the ten" glance. The order is the
  `EBS_STEP_*` list in `xnu-loader/include/boot.h`:

  | cell | stage line | milestone |
  | ---- | ---------- | --------- |
  | 0 | `STEP 1/10`  | entered `exit_boot_services_retry()` |
  | 1 | `STEP 2/10`  | memory map refreshed |
  | 2 | `STEP 3/10`  | usable memory computed into `boot_args->PhysicalMemorySize` |
  | 3 | `STEP 4/10`  | reached the `ExitBootServices()` call |
  | 4 | `STEP 5/10`  | `ExitBootServices()` returned `EFI_SUCCESS` |
  | 5 | `STEP 6/10`  | `SetVirtualAddressMap()` (or `SVAM SKIPPED`) |
  | 6 | `STEP 7/10`  | runtime-services copy for the kernel is final |
  | 7 | `STEP 8/10`  | memory map relocated (`main.c`) |
  | 8 | `STEP 9/10`  | kernel image copied |
  | 9 | `STEP 10/10` | jumping to the kernel |

  Step 6 has two endings, and they are the interesting ones: with `svam=1` in
  the boot args the line reads `STEP 6/10 SETVIRTUALADDRESSMAP` and the value is
  the firmware's `EFI_STATUS`; by default the call is skipped (it hangs inside
  the firmware on the board this was brought up on) and it reads
  `STEP 6/10 SVAM SKIPPED`. Either way step 7 completes — `RUNTIME TABLE READY`
  after a successful `SetVirtualAddressMap`, `RUNTIME TABLE PHYS` when it was
  skipped, where the table XNU reads is the pre-`ExitBootServices` copy with
  physical function pointers still in it. Runtime services — NVRAM, the panic
  log, the real time clock — need `svam=1`; booting does not.

  A stage that does not complete leaves the *next* cell dark while the text
  stays on that stage, so "all ten cells green, `STEP 10/10 JUMPING TO KERNEL`"
  means the loader is done and everything after it is the kernel's problem. The
  strip disappears when the kernel's own video console clears the screen, which
  is itself a useful signal: the kernel reached `vcattach()`.

The strip is redrawn from saved state on every update *and* the loader stops
mirroring to `ConOut` as soon as it appears (`console_mute()`,
`xnu-loader/src/console.c`). A firmware console scrolls: printing one more line
with the cursor at the bottom of the screen shifts every pixel up a text row,
which dragged the strip — and stale copies of earlier stage lines — up the
screen. Serial output is unaffected by the mute, so `-serial` still shows the
whole handoff.

The same framebuffer is used for a black screen with the dreamyOS crescent in the
middle (`gopfb_splash()`, `xnu-loader/src/logo.c`), painted in `boot_fill_video()`
so the firmware console's scrollback is out of the way for the rest of the
load. It is skipped when the loader has just printed a panic log from NVRAM
(`console_splash_block()` in `main.c`), because wiping the screen would throw
away the one thing the user has to read.

`xnu-loader/src/cpuinfo.c` runs `CPUID` before `ExitBootServices` and prints the
vendor, the brand string, family/model/stepping, and a verdict comparing the
model against the list `cpuid_set_cpufamily()` accepts. This is the fix for a
symptom that looks exactly like a loader hang — see
[The CPU the kernel will accept](#the-cpu-the-kernel-will-accept).

## The CPU the kernel will accept

`cpuid_set_info()` panics `"Unsupported CPU"` for any CPU that is not Intel
family 6 with a model `cpuid_set_cpufamily()` knows
(`osfmk/i386/cpuid.c`), which in `xnu-8020.101.4` means nothing newer than Ice
Lake — no Alder Lake, no Raptor Lake, no Sapphire Rapids, and no AMD at all.

That panic is reached from `cpuid_cputype()` inside `cpu_init()`, which
`i386_init()` runs **before** `machine_startup()` → `kernel_bootstrap()` →
`machine_init()` → `efi_init()`. At that point the EFI runtime services are not
mapped yet and there is no video console, so the machine neither prints anything
nor writes the NVRAM panic log: the screen simply stops on the loader's last
line, which is why this was first mistaken for a loader bug.

`0008-prismxnu-cpuid-accept-unknown-intel.patch` makes an unknown Intel model
fall back to the newest family in the table (Ice Lake) instead of panicking,
since `cpufamily` only selects tuning and is reported to user space. Pre-Skylake
unknown models fall back to the Westmere-era default; non-Intel vendors still
panic, because this tree has no support for them.

There is a second early panic of the same shape, one step later:
`x86_validate_topology()` enforces a symmetric topology, so the hybrid
P-core/E-core parts (Alder Lake and later) fail its count checks and panic
during `i386_init()` — again before `efi_init()` maps the runtime services and
before any console exists, so it is silent on a serial-less board.
`0009-prismxnu-warn-instead-of-panic-on-hybrid-Intel-P-E-c.patch` prints the
mismatching counts instead and keeps booting; only a pointer-consistency
failure still stops the validation walk, and it stops it with a message rather
than a panic. Both are visible on the serial console, and on the video console
as soon as `vcattach()` has run.

The loader reports the verdict on screen before `ExitBootServices()`, so a photo
of the first screenful says whether this is the problem *before* anything is
reflashed:

```
CPU vendor: GenuineIntel
CPU brand : Intel Core Processor (Skylake)
CPU id    : family 6 model 0x5E stepping 3
CPU verdict: model 0x5E is in the kernel's table -> OK
```

## The XNU File System

`xfs` (the **XNU File System**) is the filesystem the ramdisk root is formatted
with. It is *XFS-inspired, not XFS*: Linux XFS is ~100k lines bound to the Linux
buffer cache, workqueues and transaction log, while the XNU VFS exposes a
different KPI (`vfsops`/`vnodeops`, UBC, `buf`/`buf_strategy`). What is shared is
the **design**:

* a CRC32c-protected superblock (`'XFSB'`) and big-endian on-disk metadata;
* a per-allocation-group layout — an AGF free-space header, an AGI inode header,
  a free-space btree leaf and an inode btree leaf;
* 256-byte inodes with packed, extent-based data forks (XFS's two-word,
  bit-packed extent record);
* shortform directories (entries inline in the inode) and block-format
  directories (entries in data blocks).

It is registered like any other BSD filesystem, in `vfs_conf.c` with
`VFC_VFSCANMOUNTROOT`, so `vfs_mountroot()` offers the boot device to it and no
kext is involved. `tools/mkxfs.py` formats an image from a directory tree; the
console image contains the following files.

```
dev/            (mount point for devfs)
sbin/launchd    (the pid-1 init, mode 0755, when --init is given)
etc/motd
README.xfs
```

Small images retain 4 MiB allocation groups. For larger trees the formatter
can use one group spanning the image, so a single extent can hold a large
shared library. Private writable mappings use copy-on-write pages.

Disk inodes are read-only. The desktop image provides a writable RAM tree at
`/tmp` with limits of 128 MiB of backing storage, 4096 inodes and 4096 names.
It supports shared file mappings, local sockets, symlinks, advisory locks and
hard links to temporary regular files. MATE uses these for session sockets and
ICE authority locking. `xfs_mount()` runs a self-test that lists the root
directory, `/sbin` and `/etc`, and reads three files twice — through
`VNOP_READ` → `cluster_read` → `blockmap`/`strategy`, and by hand via
`xfs_bmap_lookup()` + `xfs_read_meta()` — to prove the two agree:

```
xfs: selftest:   [ 0] .            ino=96     dir
xfs: selftest:   [ 1] ..           ino=96     dir
xfs: selftest:   [ 2] dev          ino=97     dir
xfs: selftest:   [ 3] sbin         ino=98     dir
xfs: selftest:   [ 4] etc          ino=99     dir
xfs: selftest:   [ 5] README.xfs   ino=100    file
xfs: selftest: README.xfs   ino=100   118 bytes: VFS crc 6c45e5ad/118 vs raw crc 6c45e5ad/118 -> OK
```

`"."` and `".."` are stored on disk like any other entry and are enumerated
verbatim — XNU's `namei` resolves them itself (`bsd/vfs/vfs_lookup.c`), so
synthesising them in `readdir` would list them twice.

## Layout

```
deps/
  setup.sh              one-shot, idempotent setup (stage1 / tree / exporthdrs / stage2)
  gen-iig-stubs.py      regenerates the DriverKit .iig.cpp stand-in
  iig-impl/             the stand-in itself + regeneration notes
  patches/              XNU tree patches applied by setup.sh
  host/bin/             shims and symlinks (checked in; symlinks filled by setup.sh)
  hostinc/              glibc compat + clang builtin compat headers
  src/ llvm14/ sdk/ toolchain/   downloaded/built by setup.sh (not checked in)
xnu-env.sh              environment (paths, SDK version, target clang)
xnu-build.sh            build entry point: ./xnu-build.sh -j"$(nproc)"
xnu-boot.sh             boot entry point: builds the KC, the ESP and runs QEMU
tools/make-kc.py        wraps the kernel in a fileset kernel collection
tools/init.c            the freestanding static Mach-O pid-1 init (/sbin/launchd)
tools/test-desktop.py   headless QEMU integration test and screenshots
ports/                  musl, dyld, shell, GNU Coreutils, Weston and Cinnamon
tools/mkxfs.py          formats an xfs image — the ramdisk root (see below)
xnu-src/                the XNU source tree (cloned by setup.sh)
xnu-loader/             the UEFI bootloader (BOOTX64.EFI) that loads the KC and the ramdisk
BUILD/boot/             xnu-boot.sh's output: kernel.kc, ramdisk.img, esp.img, serial.log
```

## Patches

`deps/setup.sh` applies `deps/patches/*.patch` to the pristine tag:

* **`0001-linux-host-portability.patch`** — makefile-only changes: replace
  hard-coded Apple host paths (`/usr/sbin/sysctl`, `/bin/rm`, `/usr/bin/xcrun`, …)
  with `PATH` lookups, read memory size from `/proc/meminfo`, and fix the
  `#!/bin/csh -f` line in `SETUP/config/doconf`.
* **`0002-upstream-bugfixes.patch`** — three genuine bugs in this XNU release,
  each replaced with **Apple's own later fix** (verified against upstream tags):
  a `return NULL;` in a `bool` function, a VLA declaration/`goto` ordering issue,
  and a `static_assert` that does not account for `XNU_NO_TYPE_BUILTINS`.
* **`0003-kextsymboltool-linux.patch`** — makes the post-link export validation
  succeed on Linux: `lseek()` on `/dev/null` returns `0` here (macOS returns the
  offset), and the KPI import-list check is made informational, since this
  kernel legitimately exports DriverKit RPC entry points (from the `iig`
  stand-in) that Apple's lists do not contain.
* **`0004-prismxnu-bringup.patch`** — the in-kernel bring-up for a kext-free
  boot: the `prismPlatformExpert` platform expert (RTC, NVRAM, platform UUID,
  SMP/CPU registration and the `IOResources` client that unstalls the `IOBSD`
  wait) plus the stubs for the three things the kernel expects a kext to provide
  (pthread function table, kernel PRNG, corecrypto AES table). Described in
  [Booting](#booting) point 3; the files are
  `iokit/Kernel/prismPlatformExpert.cpp` (new),
  `iokit/KernelConfigTables.cpp`, `iokit/conf/files`, `iokit/conf/files.x86_64`,
  `osfmk/i386/acpi.c`, `osfmk/i386/acpi.h`, `bsd/pthread/pthread_stub.c` (new),
  `bsd/conf/files`, `osfmk/prng/prng_random.c` and
  `libkern/crypto/corecrypto_aes.c`.
* **`0005-prismxnu-xfs.patch`** — the **XNU File System** and the kernel changes
  a kext-free boot needs to mount it: `bsd/xfs/{xfs.h,xfs_subr.c,xfs_vfsops.c,
  xfs_vnops.c}` (new), its registration in `bsd/vfs/vfs_conf.c` and
  `bsd/conf/files`, an `M_XFS` malloc type in `bsd/sys/malloc.h`, two relaxed
  `IOService` assertions in `iokit/Kernel/IOService.cpp` (for a kernel without
  `IOStorageFamily.kext`, which is where `IOMedia`/`IOBlockStorageDriver` live),
  and a `g_crypto_funcs == NULL` SHA-2 fallback in
  `libkern/crypto/corecrypto_sha2.c` (the real digests are in the closed
  `com.apple.kec.corecrypto` kext, yet `VM_KERNEL_ADDRHASH()` needs SHA-256 while
  `devfs` mounts, before any kext could load). See
  [The XNU File System](#the-xnu-file-system). The matching loader/ramdisk/init
  changes (`xnu-loader/`, `tools/mkxfs.py`, `tools/init.c`, `xnu-boot.sh`) are in
  this repository, not in the XNU tree, so they are not part of `deps/patches/`.
* **`0006-prismxnu-video-console-mirror.patch`** — keeps the graphical console
  live. XNU's `kprintf()` targets one console (`serial=3` selects the UART), and
  the GOP framebuffer otherwise only gets `vcattach()`'s one-time message-buffer
  replay. `_cnputc()` is changed to also draw to the video console, gated on the
  `vc_live_output` flag that `vcattach()` sets after its replay. See
  [The graphical console](#the-graphical-console). Files:
  `osfmk/console/serial_console.c`, `osfmk/console/video_console.c`,
  `osfmk/console/video_console.h`.
* **`0007-prismxnu-nvram-panic-log.patch`** — leaves a panic log in NVRAM when
  the kernel dies before the framebuffer console is live, so an early crash on
  hardware without a serial port is visible on the next boot. `SavePanicInfo()`
  calls a new `prism_nvram_save_panic_log()` — gated on `!vc_live_output`, the
  flag `0006` introduced — which stores up to 2 KiB of the debug buffer in the
  EFI variable `prismxnu-panic-log` via `pal_efi_call_in_64bit_mode()`. The
  matching loader half (`report_previous_panic()`, the `ExitBootServices()` →
  `SetVirtualAddressMap()` ordering) lives in `xnu-loader/`, not in the XNU
  tree. See [The panic log in NVRAM](#the-panic-log-in-nvram). File:
  `osfmk/i386/AT386/model_dep.c`.
* **`0008-prismxnu-cpuid-accept-unknown-intel.patch`** — stops `cpuid_set_info()`
  from panicking `"Unsupported CPU"` on Intel models newer than the Ice Lake
  entries in `cpuid_set_cpufamily()`'s table (Alder Lake, Raptor Lake, Sapphire
  Rapids, ...). That panic fires from `cpu_init()`, before `efi_init()` maps the
  runtime services and before any console exists, so it is indistinguishable
  from a hang and cannot be caught by the NVRAM panic log. Unknown family-6
  models fall back to Ice Lake (or the pre-Skylake default); non-Intel vendors
  still panic. See [The CPU the kernel will accept](#the-cpu-the-kernel-will-accept).
  File: `osfmk/i386/cpuid.c`.
* **`0009-prismxnu-warn-instead-of-panic-on-hybrid-Intel-P-E-c.patch`** — stops
  `x86_validate_topology()` from panicking on Intel's hybrid (P/E core) parts.
  That function checks the topology it just built against the counts ACPI and
  CPUID reported, under the assumption that every core in a package is the same;
  Alder Lake and later ship two kinds of core, so the counts legitimately
  disagree and the panics fire on machines that boot fine otherwise. The counts
  are now printed (`x86_validate_topology: Should have N Cores, but only found
  M ...`) and the boot continues; only the pointer-consistency checks still stop
  the walk, and they stop it with a message rather than a panic — the code right
  after each of them dereferences the pointer it just rejected, so a warning
  alone would fault on a genuinely broken link. File:
  `osfmk/i386/cpu_threads.c`.
* **`0010-prismxnu-polled-xhci-keyboard.patch`** — a polled xHCI driver so the
  console can be typed at on a board with neither PS/2 nor a serial port. One
  kernel thread finds the xHCI PCI function, does the legacy BIOS/OS handoff,
  brings up the rings/DCBAA/scratchpads, resets the root ports, enumerates HID
  boot-protocol keyboards directly or behind USB2/USB3 hubs (route strings,
  transaction translators, `SET_HUB_DEPTH`, hotplug and nested hubs), and injects
  their keystrokes with `cons_cinput()` — the entry point the serial keyboard
  thread already uses. It forces the function to D0, powers and resumes root
  ports, dumps `PORTSC` per port at start-up, tracks the lock keys and sends the
  LED report (Num Lock starts on, Caps Lock off), keeps non-keyboard devices
  configured and addressed, polls a keepalive HID transfer and ignores their
  ports instead of re-enumerating them every scan, and reports diagnostics
  through the console. The driver polls for events. `xhci_kbd=0` disables it.
  See [The USB keyboard (xHCI)](#the-usb-keyboard-xhci). Files:
  `osfmk/i386/prism_xhci.c` (new), `osfmk/i386/prism_xhci.h` (new),
  `osfmk/conf/files.x86_64`, `osfmk/kern/startup.c`.
* **`0011-dreamyos-xfs.patch`** adds large image support and fixes private
  mappings of files on the read-only root.
* **`0011a-dreamyos-branding.patch`** updates console messages. The EFI panic
  variable retains its original name to preserve logs across upgrades.
* **`0012-dreamyos-display-tls-tcg.patch`** adds framebuffer access for
  userspace, TLS support and a TCG clock fallback.
* **`0013-dreamyos-threads.patch`** supplies thread lifecycle calls for musl.
* **`0014-dreamyos-input-signals.patch`** adds keyboard controls and signal support.
* **`0015-dreamyos-xfs-tmp.patch`** adds the writable RAM tree and support for larger directories.
* **`0016-dreamyos-damage-wheel.patch`** adds rectangular display updates and wheel input.
* **`0017-dreamyos-pty.patch`** initializes pseudo-terminal settings.
* **`0018-dreamyos-graphics-console.patch`** hands the framebuffer to Weston and restores text mode on exit.
* **`0019-dreamyos-xfs-hardlinks.patch`** adds regular-file hard links in `/tmp` for ICE locking.
* **`0020-dreamyos-tsc-crystal.patch`** uses the Intel CPUID crystal frequency
  when EFI omits it and handles missing or unit TSC ratios.
* **`0021-dreamyos-gop-write-combining.patch`** verifies the PAT entry and GOP
  mapping before enabling write combining and batches contiguous scanlines.
* **`0022-dreamyos-ramdisk-physmap.patch`** validates the root ramdisk range
  and maps it through the x86_64 physical map, including addresses above 4 GiB.
* **`0023-dreamyos-commpage-init.patch`** publishes the commpage pointers after
  initialization so timer interrupts cannot update a partially initialized page.

## Caveats

* **The export/symbol-set phase is relaxed, not passing.** After the kernel is
  linked, XNU runs `check_all_exports` and builds `*.symbolset` files, which
  compare the kernel's exports against Apple's KPI import lists.
  `0003-kextsymboltool-linux.patch` turns the mismatches into a summary line
  (`kextsymboltool: N exported symbol(s) not in import list (ignored)`) instead
  of a fatal error, so the standard `make all` — and therefore `./xnu-build.sh`
  — finishes with exit code 0 and produces the kernel *and* the symbol sets.
  The mismatches are expected: this kernel is not built from Apple's exact
  sources (see the DriverKit point below).
* **DriverKit / user-space drivers are stubbed.** `iig` is closed source; the
  generated RPC glue is replaced by `deps/iig-impl/OSObject.iig.cpp`, in which 43
  user-space-only methods return `kIOReturnUnsupported`. Kernel-internal callers
  still reach the real `_Impl` methods, but a real user-space DriverKit driver
  would not work. Details in `deps/iig-impl/README.md`.
* **`kalloc_type` type information is conservative.** Apple's clang has builtins
  (`__builtin_xnu_type_summary`, `__builtin_xnu_type_signature`, …) that describe
  the pointer/data layout of a type. Stock clang has none, so
  `deps/hostinc/xnu_clang_compat.h` defines them (`XNU_NO_TYPE_BUILTINS=1`) and
  classifies every type as *mixed pointers and data*. The kernel links and runs;
  its `kalloc_type` zones are just less strictly typed than Apple's.
* **Userland is specific to dreamyOS.** PID 1 is the project's own init.
  The default image starts Weston with Mesa software rendering. The small
  `--console` image runs an echo loop for testing serial and keyboard input.
* **`xfs` has no persistent writes.** The RAM tree under `/tmp` is the only
  writable part of the root filesystem. Disk data forks use extents. The
  driver addresses the inode area directly.
* **The USB keyboard driver is bring-up code, not a USB stack.** It polls root
  ports and external hubs (including nested ones), supports several keyboards,
  only the HID boot protocol, and a US keymap; it enables no interrupts and no
  MSI. That is enough to type at `init`'s `/dev/console` on a serial-less board,
  but it is not `IOUSBHostFamily` and does not support storage or other device
  classes. See [The USB keyboard (xHCI)](#the-usb-keyboard-xhci).
* **CPU support is limited.** QEMU's generic AMD CPU model is rejected by
  XNU. Use the Intel CPU defaults in [Booting](#booting) for KVM or TCG.
* **Not signed.** The result is an unsigned DEVELOPMENT kernel. The
  `codesign`/`plutil` shims are no-ops.

## Acknowledgements

The approach follows the **HakiOS** project (`oosexgang/hackios-xnu-kernel`),
which builds XNU on Linux for Apple Silicon; this repository applies the same
ideas to the **Monterey x86_64** release and toolchain.
