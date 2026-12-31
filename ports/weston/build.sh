#!/usr/bin/env bash
# Assemble a fresh XFS source directory using a cached graphics toolchain.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
if [[ $# != 2 ]]; then echo "usage: $0 WORKDIR ROOTFS" >&2; exit 2; fi
"$src/fetch.sh" "$1"
echo '==> musl for XNU and the dreamyOS dynamic linker'
"$src/../musl/build.sh" "$1"
"$src/../dyld/build.sh" "$1"
echo '==> Weston framebuffer and input module'
"$src/build-output.sh" "$1"
python3 "$src/stage.py" "$1" "$2"
echo '==> GNU Coreutils and ash'
"$src/../coreutils/build.sh" "$1" "$2"
repo=$(cd "$src/../.." && pwd)
build_launcher() {
    "$repo/deps/llvm14/bin/clang" -target x86_64-apple-macos12.3 -O2 \
        -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -nostdlib -nostdinc \
        -static --ld-path="$repo/deps/host/bin/ld64" -Wl,-Z,-e,_start "$1" -o "$2"
}
build_launcher "$src/../shell/sh.c" "$2/bin/sh"
build_launcher "$src/../musl/exec.c" "$2/usr/libexec/dreamy-musl"
install -m 755 "$1/sysroot/bin/busybox" "$2/usr/libexec/ash"
install -m 644 "$src/../shell/profile" "$2/etc/profile"
install -m 644 "$src/../shell/COPYING" "$2/usr/share/licenses/busybox"
echo '==> Cinnamon desktop on Xwayland'
"$src/../cinnamon/build.sh" "$1" "$2"
