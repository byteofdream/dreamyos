#!/usr/bin/env bash
# Pinned headers for the GIO module, Qt platform theme and integration tests.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
work=$(cd "$1" && pwd)/mate
mkdir -p "$work/header-cache"
key=$(sha256sum "$src/headers.sha256")
if [[ -f $work/headers/.stamp && $(<"$work/headers/.stamp") == "$key" &&
      -f $work/headers/usr/include/glib-2.0/gio/gio.h &&
      -f $work/headers/usr/include/libgtop-2.0/glibtop.h &&
      -f $work/headers/usr/include/qt6/QtGui/QIcon ]]; then exit 0; fi
while read -r hash path; do
    file=$work/header-cache/$path
    mkdir -p "$(dirname "$file")"
    if [[ ! -f $file ]] || ! printf '%s  %s\n' "$hash" "$file" | sha256sum -c --status; then
        curl --fail --silent --show-error --location --proto '=https' --retry 3 \
            "https://dl-cdn.alpinelinux.org/alpine/v3.20/${path%/*}/x86_64/${path##*/}" -o "$file.tmp"
        printf '%s  %s\n' "$hash" "$file.tmp" | sha256sum -c --quiet
        mv "$file.tmp" "$file"
    fi
    mkdir -p "$work/headers"
    tar --no-same-owner --no-overwrite-dir --warning=no-unknown-keyword \
        --exclude='.*' -xzf "$file" -C "$work/headers"
done < "$src/headers.sha256"
printf '%s\n' "$key" > "$work/headers/.stamp"
