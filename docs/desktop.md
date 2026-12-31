# Desktop

## Session and applications

Cinnamon runs as `dreamy` with UID 1000, using Muffin, Nemo and kitty.
Applications share a rootful Xwayland display and private session and
system D-Bus instances. The default terminal starts `/bin/sh`.

Shared application scripts and package locks still live under `ports/mate`.
The fetch step builds an intermediate sysroot containing MATE packages,
then overlays Cinnamon. The final image selects Cinnamon, Muffin and Nemo
and excludes the MATE panel and session. MATE System Monitor remains a
standalone application.

| Application | Command |
| --- | --- |
| Settings | `cinnamon-settings` |
| File manager | `nemo` |
| Terminal | `kitty` |
| Editor | `kate` |
| System monitor | `mate-system-monitor` |
| Compiler and linker | `clang`, `ld.lld` |
| Language servers | `clangd`, `pylsp` |
| File identification | `file` |

System Monitor obtains process, CPU and memory information through procfs.
Networking and swap statistics reflect the guest's limited platform support.
`file` includes the compiled libmagic database and accepts MIME options.

```sh
file /usr/bin/kate
file /usr/libexec/dreamy-elf/usr/bin/kate
file --mime-type /usr/share/backgrounds/dreamyos/dreamyos-night.png
```

Application launchers appear as Mach-O files. Their packaged payloads can
be inspected under `/usr/libexec/dreamy-elf/`.

## Appearance and scaling

The desktop uses the original dreamyOS Night pixel-art wallpaper, the
upstream dark Cinnamon shell and GTK Adwaita-dark. Mint-Y provides desktop
and GTK icons. Qt 6 uses a dark Fusion palette and Breeze Dark icons, with
GTK integration for fonts and native dialogs. A matching KDE scheme supplies
Kate's palette, and KTextEditor selects a dark editor theme automatically.
Per-user KDE settings can override these defaults.

Text scaling is 125%, font resolution is 120 DPI and the Adwaita cursor is
24 pixels. The session reapplies the GOP resolution after Muffin starts
so Xwayland's larger emulated modes do not shrink the visible interface.

Icon themes retain upstream sizes and aliases. Identical files share
relative symlinks to reduce ramdisk size. The power applet shows an
unknown-battery icon while the power service is unavailable.

The [artwork notes](../ports/mate/artwork/README.md) describe the checked-in
PNGs and generator. Normal OS builds use the PNGs directly.

## Rendering

Weston starts with native llvmpipe CPU features and up to eight physical-core
workers. Init waits for a framebuffer update before starting the desktop.
After a failed startup or a 60-second first-frame timeout, it tries 128-bit
llvmpipe with SSE4.1 and then Pixman. Each attempt gets a fresh connection.
Serial logs identify recovery attempts, which can reduce performance.

Run `dreamy-perf` in the terminal for CPU counts, worker limits and directory
listing timings. It also compares the monotonic clock with the TSC when
CPUID provides a usable frequency.

## Date and time

Open `cinnamon-settings calendar` to set the clock or choose an IANA time
zone. The `dreamy-timedated` service implements the needed timedate1 D-Bus
methods through XNU and authorizes the local desktop user. Running musl
applications and the panel reload the selected timezone file.

The initial timezone is `Etc/UTC`. Timezone state lives in RAM and resets
after reboot. Manual clock changes also update the CMOS RTC, treated as UTC.
Network time synchronization is unavailable and its control is disabled.

## Configuration and persistence

Python 3.15 serves Cinnamon settings. Python 3.12 serves kitty 0.31 and
pylsp. Kitty's initial config is copied to `~/.config/kitty/kitty.conf`
without overwriting an existing user file. Standalone Go kittens are unavailable.

**The home directory `/tmp/home` lives in RAM.** Files, Trash and settings
disappear at shutdown. Screen locking is disabled. Account Details and
controls requiring missing system services have limited functionality.
See [Limitations](limitations.md) for the current boundaries.
