#!/bin/bash
# Build the Mach-O loader, its musl PIE stage, and the guest integration test.
set -euo pipefail
port=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$port/../.." && pwd)
work=$(cd "${1:-$repo/BUILD/graphics}" && pwd)
build=$work/dyld
root=$work/dyld-root/usr
mkdir -p "$build" "$root/lib" "$root/bin"

# Provide ld64's required libSystem SDK interface without any Apple binaries.
# Its install name identifies the already loaded musl in the second stage.
"$port/elf-tbd.sh" "$work/musl/lib/libc.so" /usr/lib/libmusl.dylib > "$build/libSystem.tbd"
ln -sf libSystem.tbd "$build/libmusl.tbd"

"$repo/deps/llvm14/bin/clang" -target x86_64-apple-macos12.3 -O2 -fpie \
    -ffreestanding -fno-stack-protector -fno-builtin -Wall -Wextra \
    -c "$port/start.c" -o "$build/start.o"
"$repo/deps/host/bin/ld64" -arch x86_64 -platform_version macos 12.3 12.3 \
    -Z -dylinker -e _start -o "$root/lib/dyld" "$build/start.o"
"$port/dreamy-cc" "$work" -O2 -Wall -Wextra -shared -Wl,-no_warn_inits \
    -Wl,-install_name,/usr/lib/libdreamy.dylib "$port/testlib.c" -o "$root/lib/libdreamy.dylib"
"$port/dreamy-cc" "$work" -O2 -Wall -Wextra -shared -Wl,-no_warn_inits \
    -Wl,-install_name,/usr/lib/libplugin.dylib "$port/plugin.c" \
    -L"$root/lib" -ldreamy -o "$root/lib/libplugin.dylib"
"$port/dreamy-cc" "$work" -O2 -Wall -Wextra "$port/test.c" \
    -L"$root/lib" -ldreamy -o "$root/bin/dyld-test"
"$work/musl/bin/musl-gcc" -std=c11 -O2 -Wall -Wextra -fPIE -pie \
    -idirafter "$repo/deps/sdk/MacOSX12.3.sdk/usr/include" -o "$root/lib/dyld-musl" \
    "$port/dyld.c" "$port/tlv.s"
