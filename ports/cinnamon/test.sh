#!/bin/sh
# Guest integration checks for the Cinnamon session.
set -eu
export LC_ALL=C.UTF-8
location=desktop
trap 'echo "cinnamon-test: failed checking $location" >&2' EXIT
export GI_TYPELIB_PATH=/usr/lib/cinnamon:/usr/lib/muffin:/usr/lib/girepository-1.0
gdbus wait --session --timeout=30 org.Cinnamon
sleep 2
python3 -B /usr/share/cinnamon/test-desktop.py
location=time
python3 -B /usr/share/cinnamon/test-time.py
location=defaults
[ "$(gsettings get org.cinnamon.desktop.background picture-uri)" = "'file:///usr/share/backgrounds/dreamyos/dreamyos-night.png'" ]
[ "$(gsettings get org.cinnamon.desktop.interface gtk-theme)" = "'Adwaita-dark'" ]
test -r /usr/share/backgrounds/dreamyos/dreamyos-night.png
test ! -e /usr/share/themes/dreamyOS-Night
test -r /etc/xdg/kdeglobals
test -r /usr/share/color-schemes/dreamyos-dark.colors
test ! -e "$HOME/.config/gtk-3.0/gtk.css"
test ! -x /usr/bin/mate-panel
test ! -x /usr/bin/mate-session
echo 'cinnamon-test: dark themes and dreamyOS wallpaper PASS'
location=file-monitor
file-monitor-test
location=file
python3 -B /usr/share/cinnamon/test-file.py
location=CJS
cjs -c 'const St=imports.gi.St; const C=imports.gi.Clutter; print(St.BoxLayout, C.Actor); let n=0; for(let i=0;i<100000;i++)n+=i; if(n!==4999950000)throw Error("JIT arithmetic"); print("cinnamon-test: CJS and GI PASS");'
location=Python
python3 -B -c 'import gi, psutil, setproctitle, PIL, xapp; gi.require_version("Gtk", "3.0"); from gi.repository import Gtk, Gio; print("cinnamon-test: Python settings dependencies PASS")'
location=settings
cinnamon-settings --help
location=kitty
kitty --version
kitty +runpy 'import sys, pygments; from kitty.constants import config_dir; from kitty.config import load_config; assert sys.version_info[:2] == (3,12); assert config_dir == "/tmp/home/.config/kitty"; assert load_config(config_dir + "/kitty.conf").font_size == 12.0; print("cinnamon-test: kitty configuration and Python runtime PASS")'
location=handlers
case "$(gio mime inode/directory)" in
    *nemo.desktop*) ;;
    *) exit 1 ;;
esac
for location in cinnamon cinnamon-session cinnamon-settings cinnamon-control-center nemo kitty mate-system-monitor kate clang clangd ld.lld pylsp; do
    test -x "/usr/bin/$location"
done
location=Kate
kate --version
location=Qt
qt-icon-test
location=LLVM
clang --version
clangd --version
location=pylsp
pylsp --version
trap - EXIT
echo 'cinnamon-test: PASS'
