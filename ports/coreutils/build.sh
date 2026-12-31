#!/usr/bin/env bash
# Stage GNU Coreutils without running Alpine install scripts on the host.
set -euo pipefail
port=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$port/../.." && pwd)
mkdir -p "${1:?usage: build.sh WORKDIR ROOTFS}" "${2:?usage: build.sh WORKDIR ROOTFS}"
work=$(cd "$1" && pwd)
root=$(cd "$2" && pwd)
[[ $root != / ]] || { echo 'Refusing to install into host /' >&2; exit 1; }
"$port/fetch.sh" "$work"
archive=$work/coreutils/packages
stage=$(mktemp -d "$work/coreutils/.stage.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
while read -r hash file; do
    tar --no-same-owner --no-overwrite-dir --warning=no-unknown-keyword \
        --exclude='.*' -xzf "$archive/$file" -C "$stage"
done < "$port/packages.sha256"

mkdir -p "$root"/{bin,etc,lib,usr/bin,usr/lib,usr/libexec/coreutils,usr/share/licenses/coreutils}
"$repo/deps/llvm14/bin/clang" -target x86_64-apple-macos12.3 -std=c99 -O2 \
    -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -nostdlib -nostdinc \
    -static --ld-path="$repo/deps/host/bin/ld64" -Wl,-Z,-e,_start \
    "$port/launch.c" -o "$root/bin/coreutils"
install -m 755 "$stage"/usr/bin/{coreutils,env,fmt,sha512sum} \
    "$stage/usr/libexec/coreutils/libstdbuf.so" "$root/usr/libexec/coreutils/"
for lib in libacl.so.1 libattr.so.1 libcrypto.so.3 libskarnet.so.2.14 libutmps.so.0.1; do
    install -m 755 "$stage/lib/$lib" "$root/lib/$lib"
done
install -m 755 "$stage/usr/lib/libgmp.so.10" "$root/usr/lib/libgmp.so.10"
for exe in "$stage"/{bin,usr/bin}/*; do
    name=${exe##*/}
    [[ $name == coreutils ]] || ln -sfn coreutils "$root/bin/$name"
done
ln -sfn ../../bin/env "$root/usr/bin/env"
install -m 644 "$port/COPYING" "$port/packages.sha256" "$root/usr/share/licenses/coreutils/"
install -Dm 644 "$port/test.sh" "$root/usr/share/coreutils/test.sh"
[[ -e $root/etc/passwd ]] || printf 'root:x:0:0:root:/root:/bin/sh\n' > "$root/etc/passwd"
[[ -e $root/etc/group ]] || printf 'root:x:0:\n' > "$root/etc/group"
[[ -e $root/etc/hostname ]] || printf 'dreamyos\n' > "$root/etc/hostname"
# This image boots from the XFS ramdisk and mounts devfs on /dev. df reads
# this list and obtains capacity from the live statfs64 syscall for each path.
[[ -e $root/etc/mtab ]] || printf '/dev/md0 / xfs ro 0 0\ndevfs /dev devfs rw 0 0\n' > "$root/etc/mtab"
