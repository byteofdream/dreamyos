#!/usr/bin/env bash
# Fetch the Alpine 3.20 x86-64 GNU multicall executable and its ELF closure.
set -euo pipefail
port=$(cd "$(dirname "$0")" && pwd)
work=${1:?usage: fetch.sh WORKDIR}
mkdir -p "$work/coreutils/packages"
cd "$work/coreutils/packages"
lock=$port/packages.sha256
if sha256sum --check --quiet "$lock" >/dev/null 2>&1; then exit 0; fi
base=https://dl-cdn.alpinelinux.org/alpine/v3.20/main/x86_64
tmp=$(mktemp -d .fetch.XXXXXXXX)
trap 'rm -rf -- "$tmp"' EXIT
downloads=()
while read -r hash file; do
    if [[ -f $file ]] && printf '%s  %s\n' "$hash" "$file" | sha256sum -c --quiet; then
        cp "$file" "$tmp/"
    else
        downloads+=(--output "$tmp/$file" "$base/$file")
    fi
done < "$lock"
echo '==> Fetching GNU Coreutils 9.5 and libraries'
curl --fail-early --fail --silent --show-error --location --proto '=https' \
    --retry 3 --parallel --parallel-max 5 "${downloads[@]}"
(cd "$tmp" && sha256sum --check --quiet "$lock")
mv "$tmp"/*.apk .
