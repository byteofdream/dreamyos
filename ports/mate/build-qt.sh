#!/usr/bin/env bash
# Build against the pinned Qt headers and the guest C++ ABI.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
work=$(cd "$1" && pwd)
root=$(cd "$2" && pwd)
mode=$3
sysroot=$work/cinnamon/sysroot
h=$work/mate/headers/usr/include/qt6
lib=$sysroot/usr/lib
build=$work/cinnamon
includes=(-isystem "$sysroot/usr/include/c++/13.2.1"
    -isystem "$sysroot/usr/include/c++/13.2.1/x86_64-alpine-linux-musl"
    -isystem "$h" -isystem "$h/QtCore" -isystem "$h/QtGui" -isystem "$h/QtWidgets"
    -isystem "$h/QtCore/6.6.3" -isystem "$h/QtCore/6.6.3/QtCore"
    -isystem "$h/QtGui/6.6.3" -isystem "$h/QtGui/6.6.3/QtGui")
case $mode in
    theme)
        "$sysroot/lib/ld-musl-x86_64.so.1" --library-path "$lib:$sysroot/lib" \
            "$lib/qt6/libexec/moc" "$src/../cinnamon/qt-theme.cpp" \
            -I"$h" -I"$h/QtCore" -I"$h/QtGui" -I"$h/QtGui/6.6.3/QtGui" \
            -o "$build/qt-theme.moc"
        flags=(-shared -fPIC -Wl,-z,defs -I"$build")
        source=$src/../cinnamon/qt-theme.cpp
        output=$root/usr/lib/qt6/plugins/platformthemes/libdreamyos.so
        mkdir -p "$(dirname "$output")"
        ;;
    test)
        flags=(-fPIE -pie -fPIC)
        source=$src/test-icons.cpp
        output=$root/usr/bin/qt-icon-test
        ;;
    *) echo "unknown Qt build target $mode" >&2; exit 2 ;;
esac
REALGCC=g++ "$work/musl/bin/musl-gcc" -std=c++17 -O2 -Wall -Wextra -Werror \
    "${flags[@]}" "${includes[@]}" "$source" \
    -L"$lib" -Wl,-rpath-link,"$lib" -Wl,-rpath-link,"$sysroot/lib" \
    -l:libQt6Widgets.so.6 -l:libQt6Gui.so.6 -l:libQt6Core.so.6 \
    -l:libstdc++.so.6 -l:libgcc_s.so.1 -o "$output"
