#!/usr/bin/env bash
# Stage Alpine's x86_64 Weston 12 and Mesa 24 packages and the musl sources.
# This is a build sysroot. Do not run apk scripts or modify the host system.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
mkdir -p "${1:?usage: fetch.sh WESTON_BUILD_DIR}"
work=$(cd "$1" && pwd)
lock=$src/packages.sha256
stamp=$work/.weston-packages.sha256
base=alpine-minirootfs-3.20.10-x86_64.tar.gz
mirror=https://dl-cdn.alpinelinux.org/alpine/v3.20

check_tree() {
    local dir=$1 file
    for file in sysroot/lib/ld-musl-x86_64.so.1 sysroot/usr/bin/weston \
            sysroot/usr/lib/libweston-12/{headless-backend,gl-renderer}.so \
            sysroot/usr/lib/weston/{desktop-shell,kiosk-shell}.so \
            sysroot/usr/lib/{libEGL.so.1,libGLESv2.so.2,libLLVM-17.so} \
            sysroot/usr/lib/xorg/modules/dri/swrast_dri.so \
            sysroot/usr/share/fonts/dejavu/DejaVuSans.ttf \
            sysroot/usr/share/X11/xkb/rules/evdev \
            headers/usr/include/libweston-12/libweston/libweston.h \
            headers/usr/bin/wayland-scanner headers/usr/include/wayland-client.h \
            headers/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml \
            musl-1.2.5/configure; do
        [[ -s $dir/$file ]] || { echo "fetch: missing $file" >&2; return 1; }
    done
}
if cmp -s "$lock" "$stamp" && check_tree "$work"; then
    exit 0
fi

tmp=$(mktemp -d "$work/.weston-fetch.XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
# The runtime list covers the ELF dependencies of Weston, its headless/GL
# modules, the shell, llvmpipe and wayland-scanner, plus XKB data and fonts.
# Download only this set, independent of the current APK index and optional
# features like the PipeWire backend. Check every archive before extracting.
downloads=()
while read -r hash path; do
    case "$path" in
        "$base") url="$mirror/releases/x86_64/$base" ;;
        musl-1.2.5.tar.gz) url="https://musl.libc.org/releases/$path" ;;
        sysroot/*/*.apk|headers/*/*.apk)
            repo=${path%/*}
            url="$mirror/${repo##*/}/x86_64/${path##*/}" ;;
        *) echo "fetch: unknown archive $path" >&2; exit 1 ;;
    esac
    downloads+=(--output "$path" "$url")
done < "$lock"
echo '==> Fetching Weston, Mesa llvmpipe, Wayland and musl'
curl --fail-early --fail --silent --show-error --location --proto '=https' \
    --retry 3 --create-dirs --parallel --parallel-max 6 "${downloads[@]}"
sha256sum --check --quiet "$lock"

mkdir -p stage/{sysroot,headers}
tar --no-same-owner -xzf "$base" -C stage/sysroot
tar --no-same-owner -xzf musl-1.2.5.tar.gz -C stage
for part in sysroot headers; do
    for apk in "$part"/*/*.apk; do
        # Leave signature, package metadata and install scripts out of the tree.
        tar --no-same-owner --no-overwrite-dir --warning=no-unknown-keyword \
            --exclude='.*' -xzf "$apk" -C "stage/$part"
    done
done
check_tree stage
cp -a stage/. "$work/"
cp "$lock" "$tmp/stamp"
mv "$tmp/stamp" "$stamp"
