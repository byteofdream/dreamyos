#!/usr/bin/env bash
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$src/../.." && pwd)
work=$(cd "$1" && pwd)
root=$(cd "$2" && pwd)
"$src/fetch.sh" "$work"
"$src/fetch-headers.sh" "$work"
python3 "$src/stage.py" "$work" "$root"
h=$work/mate/headers
lib=$work/mate/sysroot/usr/lib
"$work/musl/bin/musl-gcc" -std=c11 -O2 -fPIC -shared -Wall -Wextra -Werror \
    -I"$h/usr/include/glib-2.0" -I"$h/usr/lib/glib-2.0/include" \
    "$src/file-monitor.c" -L"$lib" -Wl,-rpath-link,"$lib" \
    -Wl,-rpath-link,"$work/mate/sysroot/lib" \
    -l:libgio-2.0.so.0 -l:libgobject-2.0.so.0 -l:libglib-2.0.so.0 \
    -Wl,-z,defs -o "$root/usr/lib/gio/modules/libdreamy-file-monitor.so"
# Generate the cross-built module's cache with the pinned native Alpine loader.
"$work/mate/sysroot/lib/ld-musl-x86_64.so.1" --library-path "$lib:$work/mate/sysroot/lib" \
    "$work/mate/sysroot/usr/bin/gio-querymodules" "$root/usr/lib/gio/modules"
install -m755 "$src/guide.py" "$root/usr/bin/mate-user-guide"
"$repo/deps/llvm14/bin/clang" -target x86_64-apple-macos12.3 -O2 \
    -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -nostdlib -nostdinc \
    -static --ld-path="$repo/deps/host/bin/ld64" -Wl,-Z,-e,_start \
    "$src/launch.c" -o "$work/mate/launch"
python3 "$src/wrap.py" "$root" "$work/mate/launch"
"$src/../dyld/dreamy-cc" "$work" -std=c11 -Wall -Wextra -O2 "$src/session.c" -o "$root/usr/bin/dreamy-session"
