#!/usr/bin/env bash
# Shared application/toolchain sysroot for Cinnamon and the legacy MATE port.
# The Cinnamon stage selects the programs installed in the final image.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
mkdir -p "${1:?usage: fetch.sh WORKDIR}"
work=$(cd "$1" && pwd)
"$src/../weston/fetch.sh" "$work"
locks=("$src"/{packages,llvm,pylsp}.sha256)
mkdir -p "$work/mate/cache"
cd "$work/mate"
key=$(cat "$src/../weston/packages.sha256" "${locks[@]}" | sha256sum)
if [[ -f .stamp && $(<.stamp) == "$key" && -s sysroot/usr/bin/Xwayland &&
      -s sysroot/usr/bin/mate-panel && -s sysroot/usr/bin/pluma &&
      -s sysroot/usr/bin/mate-control-center && -s sysroot/usr/bin/kate &&
      -s sysroot/usr/bin/clangd && -s sysroot/usr/bin/pylsp &&
      -s sysroot/usr/libexec/mate-settings-daemon && -s sysroot/usr/bin/dbus-daemon ]]; then
    exit 0
fi
scratch=$(mktemp -d "$work/mate/.stage.XXXXXXXX")
trap 'rm -rf -- "$scratch"' EXIT
if ! (cd cache && sha256sum -c --quiet "${locks[@]}" >/dev/null 2>&1); then
    urls=()
    while read -r hash path; do
        [[ $path =~ ^(main|community)/[[:alnum:]_+.-]+\.apk$ ]] || exit 1
        if [[ -f cache/$path ]] && printf '%s  %s\n' "$hash" "cache/$path" | sha256sum -c --status; then
            continue
        fi
        repo=${path%/*}
        # 3.21 has the Control Center shell in addition to its capplets.
        # Keep libmatekbd.so.4 for the settings daemon alongside ABI 6.
        # Caja 1.28 avoids per-entry GFileInfo errors with GLib 2.80.
        release=v3.20
        case "$path" in
            community/caja-1.28.*|main/libxml2-2.13.*|community/mate-control-center-1.28.*|community/libmatekbd-1.28.*|community/mate-desktop-1.28.*)
                release=v3.21 ;;
        esac
        urls+=(--output "$scratch/$path" "https://dl-cdn.alpinelinux.org/alpine/$release/$repo/x86_64/${path##*/}")
    done < <(cat "${locks[@]}")
    echo '==> Downloading shared desktop applications, Xwayland, GTK, D-Bus, Kate, Qt, LLVM and pylsp'
    curl --fail-early --fail --silent --show-error --location --proto '=https' \
        --retry 3 --create-dirs --parallel --parallel-max 8 "${urls[@]}"
    mkdir -p cache/{main,community}
    for file in "$scratch"/*/*.apk; do mv "$file" "cache/${file#"$scratch/"}"; done
    (cd cache && sha256sum -c --quiet "${locks[@]}")
fi
# Do not run the Alpine install hooks or write to the host's /usr or /etc.
cp -a "$work/sysroot" "$scratch/sysroot"
while read -r hash path; do
    tar --no-same-owner --no-overwrite-dir --warning=no-unknown-keyword \
        --exclude='.*' -xzf "cache/$path" -C "$scratch/sysroot"
done < <(cat "${locks[@]}")
if [[ -d sysroot ]]; then mv sysroot "$scratch/old"; fi
mv "$scratch/sysroot" sysroot
printf '%s\n' "$key" >.stamp
