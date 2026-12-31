#!/bin/sh
# Exercise the same XDG registry and GVfs session bus that Caja receives.
set -eu
export LC_ALL=C
trap 'echo "mate-test: failed checking $location" >&2' EXIT
location=defaults
[ "$(gsettings get org.mate.background picture-filename)" = "'/usr/share/backgrounds/dreamyos/dreamyos-night.png'" ]
[ "$(gsettings get org.mate.interface gtk-theme)" = "'Menta'" ]
test ! -e /usr/share/themes/dreamyOS-Night
echo 'mate-test: stock theme defaults OK'
location=file-monitor
file-monitor-test
location=procfs-gtop
procfs-gtop-test
# Each gsettings invocation is a fresh client. A process-local settings
# backend would discard the write before the next reader starts.
location=dconf
gsettings set org.mate.pluma insert-spaces true
[ "$(gsettings get org.mate.pluma insert-spaces)" = true ]
gsettings reset org.mate.pluma insert-spaces
[ "$(gsettings get org.mate.pluma insert-spaces)" = false ]
echo 'mate-test: shared GSettings write, read and reset OK'
for location in mate-control-center mate-appearance-properties mate-keyboard-properties \
                mate-display-properties mate-mouse-properties mate-system-monitor mate-screenshot \
                mate-calc mate-user-guide dconf-editor mozo kate; do
    test -x "/usr/bin/$location"
done
location=mozo
python3 -B -c 'from Mozo.MainWindow import MainWindow'
location=mate-calc-cmd
case "$(printf '2+3\n' | mate-calc-cmd)" in
    *'5'*) ;;
    *) exit 1 ;;
esac
for location in atril eom engrampa kate; do
    LC_ALL=C.UTF-8 "$location" --version
done
echo 'mate-test: Mozo, calculator, Atril, EOM, Engrampa and Kate OK'
for location in inode/directory x-scheme-handler/computer x-scheme-handler/trash; do
    case "$(gio mime "$location")" in
        "Default application for "*": caja-folder-handler.desktop"*) ;;
        *) exit 1 ;;
    esac
done
for location in "file://$HOME" "file://$HOME/Desktop" computer:/// trash:///; do
    attributes=$(gio info -a standard::content-type "$location")
    case "$attributes" in
        *'standard::content-type: inode/directory'*) ;;
        *) exit 1 ;;
    esac
done
location=computer:///
case "$(gio list "$location")" in
    *root.link*) ;;
    *) exit 1 ;;
esac
for location in / /dev; do
    case "$location:$(gio list "$location")" in
        /:*dev*|/dev:*null*) ;;
        *) exit 1 ;;
    esac
done
location=clang
# Exercise both the default linker and explicit LLD selection. The resulting
# musl PIEs must be executable directly, with the original arguments intact.
(
    cd "$HOME"
    printf '%s\n' '#include <stdio.h>' 'int main(int argc, char **argv) { return argc != 2 || puts(argv[1]) < 0; }' > hello.c
    clang -fstack-protector-all hello.c -o hello
    [ "$(./hello "hello C")" = 'hello C' ]
    printf '%s\n' '#include <iostream>' 'int main() { std::cout << "hello C++" << std::endl; }' > hello.cpp
    clang++ -fuse-ld=lld hello.cpp -o hello-cpp
    [ "$(./hello-cpp)" = 'hello C++' ]
    rm hello.c hello.cpp hello hello-cpp
)
echo 'mate-test: Clang, LLD and direct C/C++ execution OK'
location=LSP
python3 -B /usr/share/mate/test-lsp.py
location=dreamy-perf
dreamy-perf
trap - EXIT
echo 'mate-test: Caja, Home, Desktop, Computer and Trash OK'

# Only the desktop driver requests a GUI test. Leave a manual --test-runtime
# session alone if the request never arrives.
tries=0
while [ ! -d "$HOME/katetest" ]; do
    [ "$tries" -lt 300 ] || exit 0
    tries=$((tries + 1))
    sleep 1
done
location=Kate
trap 'echo "mate-test: failed checking $location" >&2' EXIT
for ext in txt py c cpp; do
    document=$HOME/katetest/edit.$ext
    case "$ext" in
        txt) echo original ;;
        py) echo 'print("hello")' ;;
        *) echo 'int main(void) {return 0;}' ;;
    esac > "$document"
    echo "mate-test: Kate opening $ext"
    LC_ALL=C.UTF-8 kate -b -n "$document" &
    editor=$!
    # Reopen the path after each save. Kate can replace the underlying inode.
    for expected in saved savedreturn; do
        location="Kate writing $ext $expected"
        until [ "$(cat "$document")" = "$expected" ]; do
            if ! kill -0 "$editor" 2>/dev/null; then
                status=0
                wait "$editor" || status=$?
                echo "mate-test: Kate exited early with status $status" >&2
                exit 1
            fi
            sleep 0.25
        done
        echo "mate-test: Kate $ext readback [$expected] OK"
    done
    location="Kate exit $ext"
    wait "$editor"
    echo "mate-test: Kate $ext exited cleanly"
done
trap - EXIT
