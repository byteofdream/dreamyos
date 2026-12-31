#!/usr/bin/env bash
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$src/../.." && pwd)
work=$(cd "$1" && pwd)
root=$(cd "$2" && pwd)
"$src/fetch.sh" "$work"
"$src/../mate/fetch-headers.sh" "$work"
python3 "$src/stage.py" "$work" "$root"
python3 "$src/qt-colors.py" "$root"
bash "$src/../mate/build-qt.sh" "$work" "$root" theme
h=$work/mate/headers
lib=$work/cinnamon/sysroot/usr/lib
"$work/musl/bin/musl-gcc" -std=c11 -O2 -fPIC -shared -Wall -Wextra -Werror \
    -I"$h/usr/include/glib-2.0" -I"$h/usr/lib/glib-2.0/include" \
    "$src/../mate/file-monitor.c" -L"$lib" -Wl,-rpath-link,"$lib" \
    -Wl,-rpath-link,"$work/cinnamon/sysroot/lib" \
    -l:libgio-2.0.so.0 -l:libgobject-2.0.so.0 -l:libglib-2.0.so.0 \
    -Wl,-z,defs -o "$root/usr/lib/gio/modules/libdreamy-file-monitor.so"
"$work/cinnamon/sysroot/lib/ld-musl-x86_64.so.1" --library-path "$lib:$work/cinnamon/sysroot/lib:$lib/gvfs:$lib/libproxy" \
    "$work/cinnamon/sysroot/usr/bin/gio-querymodules" "$root/usr/lib/gio/modules"
"$work/musl/bin/musl-gcc" -std=c11 -O2 -fPIE -pie -Wall -Wextra -Werror \
    -I"$h/usr/include/glib-2.0" -I"$h/usr/lib/glib-2.0/include" \
    "$src/timedated.c" -L"$lib" -Wl,-rpath-link,"$lib" \
    -Wl,-rpath-link,"$work/cinnamon/sysroot/lib" \
    -l:libgio-2.0.so.0 -l:libgobject-2.0.so.0 -l:libglib-2.0.so.0 \
    -o "$root/usr/libexec/dreamy-timedated"
"$repo/deps/llvm14/bin/clang" -target x86_64-apple-macos12.3 -O2 \
    -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -nostdlib -nostdinc \
    -static --ld-path="$repo/deps/host/bin/ld64" -Wl,-Z,-e,_start \
    "$src/../mate/launch.c" -o "$work/cinnamon/launch"
python3 "$src/../mate/wrap.py" "$root" "$work/cinnamon/launch"
"$src/../dyld/dreamy-cc" "$work" -std=c11 -Wall -Wextra -O2 "$src/session.c" -o "$root/usr/bin/dreamy-session"
