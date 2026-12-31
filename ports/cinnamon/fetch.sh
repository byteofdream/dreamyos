#!/usr/bin/env bash
# Pinned Cinnamon binaries. The application/toolchain cache stays shared.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
work=$(cd "$1" && pwd)
"$src/../mate/fetch.sh" "$work"
mkdir -p "$work/cinnamon/cache"
key=$(cat "$src/packages.sha256" "$src/kitty.sha256" "$src/../mate/"{packages,llvm,pylsp}.sha256 | sha256sum)
if [[ -f $work/cinnamon/.stamp && $(<"$work/cinnamon/.stamp") == "$key" &&
      -x $work/cinnamon/sysroot/usr/bin/cinnamon ]]; then exit 0; fi
echo '==> Preparing Cinnamon and its runtime libraries'
while read -r hash path; do
    file=$work/cinnamon/cache/$path
    if [[ ! -f $file ]] || ! printf '%s  %s\n' "$hash" "$file" | sha256sum -c --status; then
        mkdir -p "$(dirname "$file")"
        repo_dir=$(dirname "$path")
        package=$(basename "$path")
        curl --fail --silent --show-error --location --proto '=https' --retry 3 \
            "https://dl-cdn.alpinelinux.org/alpine/edge/$repo_dir/x86_64/$package" -o "$file.tmp"
        printf '%s  %s\n' "$hash" "$file.tmp" | sha256sum -c --quiet
        mv "$file.tmp" "$file"
    fi
done < "$src/packages.sha256"
# Kitty's Python 3.12 build runs its terminal and Python kittens on the
# existing musl port. Standalone Go kittens require a separate runtime port.
mkdir -p "$work/cinnamon/kitty-cache"
echo '==> Preparing Kitty and its Python runtime'
while read -r hash path; do
    file=$work/cinnamon/kitty-cache/$path
    if [[ ! -f $file ]] || ! printf '%s  %s\n' "$hash" "$file" | sha256sum -c --status; then
        mkdir -p "$(dirname "$file")"
        repo_dir=$(dirname "$path")
        package=$(basename "$path")
        curl --fail --silent --show-error --location --proto '=https' --retry 3 \
            "https://dl-cdn.alpinelinux.org/alpine/v3.20/$repo_dir/x86_64/$package" -o "$file.tmp"
        printf '%s  %s\n' "$hash" "$file.tmp" | sha256sum -c --quiet
        mv "$file.tmp" "$file"
    fi
done < "$src/kitty.sha256"
scratch=$(mktemp -d "$work/cinnamon/.stage.XXXXXXXX")
trap 'rm -rf -- "$scratch"' EXIT
cp -a --reflink=auto "$work/mate/sysroot" "$scratch/sysroot"
while read -r hash path; do
    tar --no-same-owner --no-overwrite-dir --warning=no-unknown-keyword \
        --exclude='.*' -xzf "$work/cinnamon/cache/$path" -C "$scratch/sysroot"
done < "$src/packages.sha256"
while read -r hash path; do
    tar --no-same-owner --no-overwrite-dir --warning=no-unknown-keyword \
        --exclude='.*' -xzf "$work/cinnamon/kitty-cache/$path" -C "$scratch/sysroot"
done < "$src/kitty.sha256"
if [[ -d $work/cinnamon/sysroot ]]; then mv "$work/cinnamon/sysroot" "$scratch/old"; fi
mv "$scratch/sysroot" "$work/cinnamon/sysroot"
printf '%s\n' "$key" > "$work/cinnamon/.stamp"
