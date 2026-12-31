#!/usr/bin/env bash
# Build a dreamyOS UEFI disk and boot XNU under QEMU.
#   ./xnu-boot.sh                 Cinnamon, Xwayland, Weston and Mesa llvmpipe
#   ./xnu-boot.sh --console       small serial echo system, no package downloads
#   ./xnu-boot.sh --test-runtime  exercise the runtime before starting Weston
#   ./xnu-boot.sh --no-run        assemble BUILD/boot/esp.img and stop
#   ./xnu-boot.sh --no-loader     reuse the prebuilt UEFI loader
#
# XNUBOOT_ACCEL=auto selects KVM if accessible, otherwise TCG. For a terminal
# boot set XNUBOOT_DISPLAY=none XNUBOOT_SERIAL=stdio. See docs/build.md for options.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")" && pwd)
cd "$ROOT"
RUN=1
BUILD_LOADER=1
DESKTOP=1
TEST=0
for arg in "$@"; do
    case "$arg" in
        --no-run) RUN=0 ;;
        --no-loader) BUILD_LOADER=0 ;;
        --console) DESKTOP=0 ;;
        --test-runtime) TEST=1 ;;
        -h|--help) sed -n '2,10s/^# \{0,1\}//p' "$ROOT/xnu-boot.sh"; exit 0 ;;
        *) echo "xnu-boot: unknown option $arg" >&2; exit 2 ;;
    esac
done
if (( TEST && !DESKTOP )); then echo '--test-runtime needs the desktop image' >&2; exit 2; fi

KERNEL=${XNU_KERNEL:-$ROOT/xnu-src/BUILD/obj/DEVELOPMENT_X86_64/kernel.development}
LOADER=${XNU_LOADER:-$ROOT/BUILD/loader/xnu-loader.efi}
WORK=${XNUBOOT_WORK:-$ROOT/BUILD/boot}
GRAPHICS=${XNUBOOT_GRAPHICS:-$ROOT/BUILD/graphics}
XNU_CLANG=${XNU_CLANG:-$ROOT/deps/llvm14/bin/clang}
LD64=${LD64:-$ROOT/deps/host/bin/ld64}
ESP=$WORK/esp.img
VARS=$WORK/vars.fd
LOG=$WORK/serial.log

# Portable host tools can be unpacked under BUILD/host without installing RPMs.
HOST=$ROOT/BUILD/host
if [[ -d $HOST/bin ]]; then export PATH="$HOST/bin:$PATH"; fi
if [[ -f $HOST/usr/lib/crt0-efi-x86_64.o ]]; then GNU_EFI_DIR=${GNU_EFI_DIR:-$HOST/usr}; fi
if [[ -z ${OVMF_CODE:-} ]]; then
    for code in "$HOST/usr/share/edk2/ovmf/OVMF_CODE.fd" /usr/share/edk2/x64/OVMF_CODE.4m.fd \
        /usr/share/edk2/ovmf/OVMF_CODE.fd /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd; do
        if [[ -f $code ]]; then OVMF_CODE=$code; break; fi
    done
fi
if [[ -n ${OVMF_CODE:-} ]]; then OVMF_VARS=${OVMF_VARS:-${OVMF_CODE/CODE/VARS}}; fi
need() {
    command -v "$1" >/dev/null 2>&1 || { echo "xnu-boot: missing $1 ($2)" >&2; exit 1; }
}
need mkfs.vfat dosfstools
need mmd mtools
need mcopy mtools
need python3 python
if (( BUILD_LOADER )); then need cmake cmake; fi
if (( DESKTOP )); then
    for tool in readelf nm gcc g++ ar make; do need "$tool" 'GNU build tools'; done
fi
if (( RUN )); then
    need qemu-system-x86_64 qemu
    if [[ ! -f ${OVMF_CODE:-} || ! -f ${OVMF_VARS:-} ]]; then
        echo 'xnu-boot: install OVMF or specify OVMF_CODE and OVMF_VARS' >&2; exit 1
    fi
fi
[[ -f $KERNEL ]] || { echo 'xnu-boot: run ./xnu-build.sh first' >&2; exit 1; }
mkdir -p "$WORK"
python3 tools/make-kc.py "$KERNEL" "$WORK/kernel.kc"

# XNU loads this freestanding Mach-O as /sbin/launchd in both configurations.
flags=()
if (( DESKTOP )); then
    flags+=(-DDREAMY_WESTON)
    if (( TEST )); then flags+=(-DDREAMY_TEST_RUNTIME); fi
fi
"$XNU_CLANG" -target x86_64-apple-macos12.3 -nostdlib -static -O1 \
    -fno-stack-protector -fno-builtin -fno-pic -Wl,-Z,-e,_start --ld-path="$LD64" \
    "${flags[@]}" -o "$WORK/init" tools/init.c
if (( DESKTOP )); then
    rootfs=$(mktemp -d "$WORK/root.XXXXXXXX")
    trap 'rm -rf -- "$rootfs"' EXIT
    chmod 755 "$rootfs"
    ports/weston/build.sh "$GRAPHICS" "$rootfs"
    ports/dyld/dreamy-cc "$GRAPHICS" -O2 -Wall -Wextra tools/dreamy-perf.c -o "$rootfs/usr/bin/dreamy-perf"
    if (( TEST )); then
        ports/dyld/dreamy-cc "$GRAPHICS" -O2 -Wall -Wextra ports/procfs/test.c -o "$rootfs/usr/bin/procfs-test"
        headers=$GRAPHICS/mate/headers
        desktop_lib=$GRAPHICS/cinnamon/sysroot/usr/lib
        "$GRAPHICS/musl/bin/musl-gcc" -std=c11 -fPIE -pie -O2 -Wall -Wextra -Werror \
            -I"$headers/usr/include/glib-2.0" -I"$headers/usr/lib/glib-2.0/include" \
            ports/mate/test-file-monitor.c -L"$desktop_lib" \
            -Wl,-rpath-link,"$desktop_lib" -Wl,-rpath-link,"$GRAPHICS/cinnamon/sysroot/lib" \
            -l:libgio-2.0.so.0 -l:libgobject-2.0.so.0 -l:libglib-2.0.so.0 \
            -o "$rootfs/usr/bin/file-monitor-test"
        bash ports/mate/build-qt.sh "$GRAPHICS" "$rootfs" test
        python3 ports/mate/wrap.py "$rootfs" "$GRAPHICS/cinnamon/launch"
        install -Dm644 ports/cinnamon/test.sh "$rootfs/usr/share/cinnamon/test.sh"
        install -Dm644 ports/cinnamon/test-desktop.py "$rootfs/usr/share/cinnamon/test-desktop.py"
        install -Dm644 ports/cinnamon/test-time.py "$rootfs/usr/share/cinnamon/test-time.py"
        install -Dm644 ports/cinnamon/test-file.py "$rootfs/usr/share/cinnamon/test-file.py"
        ports/dyld/dreamy-cc "$GRAPHICS" -O2 -Wall -Wextra ports/musl/test.c -o "$rootfs/usr/bin/musl-test"
        ports/dyld/dreamy-cc "$GRAPHICS" -O2 -Wall -Wextra ports/musl/test-pty.c -o "$rootfs/usr/bin/pty-test"
        ports/dyld/dreamy-cc "$GRAPHICS" -O2 -Wall -Wextra ports/musl/test-threads.c -o "$rootfs/usr/bin/threads-test"
    fi
    cp "$WORK/init" "$rootfs/sbin/launchd"
    root_size=${XNUFS_SIZE_MB:-928}
    python3 tools/mkxfs.py -l "${XNUFS_LABEL:-dreamyOS}" -s "$root_size" "$WORK/ramdisk.img" "$rootfs"
    rm -rf -- "$rootfs"
    trap - EXIT
    esp_size=${XNUBOOT_ESP_SIZE:-$((root_size + 64))}
else
    python3 tools/mkxfs.py -l "${XNUFS_LABEL:-dreamyOS}" -s "${XNUFS_SIZE_MB:-16}" \
        --init "$WORK/init" "$WORK/ramdisk.img"
    esp_size=${XNUBOOT_ESP_SIZE:-128}
fi

if (( BUILD_LOADER )); then
    echo '==> UEFI loader'
    cmake -S xnu-loader -B "$ROOT/BUILD/loader" -DARCH=x86_64 -DGNU_EFI_DIR="${GNU_EFI_DIR:-/usr}" >/dev/null
    cmake --build "$ROOT/BUILD/loader" >/dev/null
fi
[[ -f $LOADER ]] || { echo "xnu-boot: $LOADER not found" >&2; exit 1; }
echo "==> ESP  $ESP"
truncate -s 0 "$ESP"
truncate -s "${esp_size}M" "$ESP"
mkfs.vfat -F 32 -n DREAMYOS "$ESP" >/dev/null
mmd -i "$ESP" ::/EFI ::/EFI/BOOT
mcopy -i "$ESP" "$LOADER" ::/EFI/BOOT/BOOTX64.EFI
mcopy -i "$ESP" "$WORK/kernel.kc" ::/EFI/BOOT/kernel
mcopy -i "$ESP" "$WORK/ramdisk.img" ::/ramdisk.img
if (( !RUN )); then exit 0; fi
cp "$OVMF_VARS" "$VARS"

ACCEL=${XNUBOOT_ACCEL:-auto}
if [[ $ACCEL == auto ]]; then
    if [[ -r /dev/kvm && -w /dev/kvm ]]; then ACCEL=kvm; else ACCEL=tcg; fi
fi
if [[ $ACCEL == tcg ]]; then
    CPU=${XNUBOOT_CPU:-Skylake-Client,-hle,-rtm,-pcid,-tsc-deadline,-invpcid,-xsavec}
    SMP=${XNUBOOT_SMP:-1}
else
    CPU=${XNUBOOT_CPU:-Skylake-Client,tsc-frequency=3000000000}
    SMP=${XNUBOOT_SMP:-2}
fi
USB_OPT=()
keyboard=${XNUBOOT_USB_KBD:-$DESKTOP}
mouse=${XNUBOOT_USB_MOUSE:-$DESKTOP}
if [[ $keyboard == 1 || $mouse == 1 ]]; then
    USB_OPT+=(-device qemu-xhci,id=xhci)
    if [[ $keyboard == 1 ]]; then
        if [[ ${XNUBOOT_USB_HUB:-0} == 1 ]]; then
            USB_OPT+=(-device usb-hub,bus=xhci.0,port=1 -device usb-kbd,bus=xhci.0,port=1.2)
        else
            USB_OPT+=(-device usb-kbd,bus=xhci.0)
        fi
    fi
    if [[ $mouse == 1 ]]; then USB_OPT+=(-device usb-mouse,bus=xhci.0); fi
fi
DISPLAY_MODE=${XNUBOOT_DISPLAY:-gtk}
if [[ $DISPLAY_MODE == gtk ]]; then DISPLAY_MODE=gtk,show-tabs=on; fi
case "${XNUBOOT_SERIAL:-vc}" in
    vc) serial=(-chardev "vc,id=serial0,logfile=$LOG" -serial chardev:serial0) ;;
    stdio) serial=(-chardev "stdio,id=serial0,logfile=$LOG,signal=off" -serial chardev:serial0) ;;
    file) serial=(-serial "file:$LOG") ;;
    *) echo 'xnu-boot: use XNUBOOT_SERIAL=vc, stdio or file' >&2; exit 2 ;;
esac
monitor=()
if [[ -n ${XNUBOOT_MONITOR:-} ]]; then monitor=(-monitor "$XNUBOOT_MONITOR"); fi
echo "==> QEMU ($ACCEL)  $LOG"
: > "$LOG"
exec qemu-system-x86_64 -name dreamyOS -machine q35 -m "${XNUBOOT_MEM:-3072}" \
    -accel "$ACCEL" -cpu "$CPU" -smp "$SMP" -net none -no-reboot \
    -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" \
    -drive if=pflash,format=raw,file="$VARS" \
    -drive file="$ESP",format=raw,if=virtio,readonly=on \
    -display "$DISPLAY_MODE" "${serial[@]}" "${monitor[@]}" "${USB_OPT[@]}"
