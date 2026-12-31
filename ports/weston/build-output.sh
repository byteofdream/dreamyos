#!/usr/bin/env bash
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
w=$(cd "$1" && pwd)
h=$w/headers/usr/include
lib=$w/sysroot/usr/lib
"$w/musl/bin/musl-gcc" -std=c11 -O2 -fPIC -shared -Wall -Werror=implicit-function-declaration \
    -I"$h" -I"$h/libweston-12" -I"$h/pixman-1" -L"$lib" -L"$w/sysroot/lib" \
    "$src/output.c" -l:libweston-12.so.0 -l:libwayland-server.so.0 -l:libGLESv2.so.2 \
    -l:libpixman-1.so.0 -Wl,-z,defs -o "$w/dreamy.so"
