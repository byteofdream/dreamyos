#!/usr/bin/env python3
"""Stage Cinnamon and Xwayland into an existing dreamyOS Weston root."""
import os
import configparser
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import settings
import icons
sys.path.insert(0, str(Path(__file__).resolve().parent.parent/'mate'))
import kate
import llvm
import pylsp

work = Path(sys.argv[1]).resolve()
root = Path(sys.argv[2]).resolve()
src = work/'cinnamon/sysroot'
if root == Path('/') or not (root/'lib/ld-musl-x86_64.so.1').is_file():
    raise SystemExit('cinnamon: expected a prepared dreamyOS root filesystem')
search = [src/p for p in ('usr/lib', 'lib', 'usr/lib/weston', 'usr/lib/pulseaudio',
                          'usr/lib/gvfs', 'usr/lib/libproxy', 'usr/lib/cinnamon', 'usr/lib/muffin')]
seen = {'libc.so', 'libc.musl-x86_64.so.1', 'ld-musl-x86_64.so.1'}


def copy(path, target=None):
    dst = root/(target or path)
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src/path, dst)
    return dst


def tree(path):
    def installed_links(directory, names):
        base = Path(directory)
        target = root/base.relative_to(src)
        return [name for name in names if (base/name).is_symlink() and
                (target/name).is_symlink() and os.readlink(base/name) == os.readlink(target/name)]

    shutil.copytree(src/path, root/path, symlinks=True, dirs_exist_ok=True,
                    ignore=installed_links)


def link(path, dest):
    dst = root/path
    dst.parent.mkdir(parents=True, exist_ok=True)
    if not (dst.exists() or dst.is_symlink()):
        dst.symlink_to(dest)


def alpine(tool, *args, **env):
    # Run only the pinned x86-64 index generators, with Alpine's own musl.
    return subprocess.check_output([src/'lib/ld-musl-x86_64.so.1', '--library-path',
                                    ':'.join(map(str, search)), src/'usr/bin'/tool, *args],
                                   env={'LC_ALL':'C', 'PATH':'/usr/bin:/bin', **env})


def elf(path, target=None):
    # New Alpine moves shared libraries from /lib to /usr/lib. Keep one ABI.
    if str(path).startswith('usr/lib/') and '.so' in Path(path).name:
        (root/'lib'/Path(path).name).unlink(missing_ok=True)
    copy(path, target)
    info = subprocess.check_output(['readelf', '-d', src/path], text=True,
                                   env=dict(os.environ, LC_ALL='C'))
    for name in re.findall(r'\(NEEDED\).*?\[(.*?)\]', info):
        if name in seen:
            continue
        seen.add(name)
        if '/' in name:
            raise ValueError('invalid library name ' + name)
        dep = next((base/name for base in search if (base/name).is_file()), None)
        if not dep:
            raise FileNotFoundError(f'{name} needed by {path}')
        elf(dep.relative_to(src), 'usr/lib/'+name)


def programs(names, prefix='usr/bin'):
    for name in names.split():
        elf(Path(prefix)/name)


(root/'tmp').mkdir(mode=0o1777, exist_ok=True)
(root/'tmp').chmod(0o1777)
programs('Xwayland xkbcomp xauth xprop xdpyinfo xrandr xset')
elf('usr/lib/libweston-12/xwayland.so')
link('var/lib/xkb', '../../tmp')
link('var/tmp', '../tmp')
for name in ('XErrorDB', 'Xcms.txt', 'locale/locale.alias', 'locale/locale.dir', 'locale/compose.dir'):
    copy('usr/share/X11/'+name)
for name in ('C', 'en_US.UTF-8', 'iso8859-1'):
    tree('usr/share/X11/locale/'+name)
# The X server's compiled default font path includes X11/misc on Alpine.
for name in ('cursor.pcf.gz', '6x13-ISO8859-1.pcf.gz', '6x13B-ISO8859-1.pcf.gz', 'fonts.alias'):
    copy('usr/share/fonts/misc/'+name)
alpine('mkfontscale', '-b', '-s', '-l', root/'usr/share/fonts/misc')
link('usr/share/fonts/X11/misc', '../misc')
if '--xwayland' in sys.argv[3:]:
    sys.exit(0)

elf('usr/lib/libcrypto.so.3')
elf('usr/lib/libssl.so.3')
programs('''cinnamon cjs cinnamon-control-center nemo nemo-desktop nemo-connect-server
            nemo-open-with xterm kitty fc-match fc-list dbus-daemon dbus-run-session dbus-launch dbus-send
            dbus-monitor dbus-uuidgen dbus-update-activation-environment
            gsettings gdbus gio dconf dconf-editor mate-system-monitor file''')
copy('usr/share/misc/magic.mgc')
programs('''cinnamon-background-daemon cinnamon-hotplug-sniffer cinnamon-perf-helper
            cinnamon-session-binary cinnamon-session-check-accelerated
            cinnamon-session-check-accelerated-helper csd-xsettings csd-keyboard
            csd-clipboard csd-media-keys csd-a11y-settings csd-settings-remap
            csd-input-helper dconf-service gio-launch-desktop vte-urlencode-cwd
            at-spi-bus-launcher at-spi2-registryd''', 'usr/libexec')
for area in ('usr/lib/cinnamon', 'usr/lib/muffin', 'usr/lib/cinnamon-control-center-1/panels'):
    if not (src/area).is_dir():
        continue
    for item in (src/area).iterdir():
        if item.name.endswith('.typelib'):
            copy(item.relative_to(src))
        elif '.so' in item.name and item.is_file():
            elf(item.relative_to(src))
for item in (src/'usr/lib').glob('libmuffin*.so*'):
    elf(item.relative_to(src))
# GI dlopens private absolute paths as well as SONAMEs. All aliases must
# resolve to one inode so GLib types are registered once.
private_libs = []
for area in ('usr/lib/cinnamon', 'usr/lib/muffin'):
    private_libs.extend((root/area).glob('*.so*'))
private_libs.extend((root/'usr/lib').glob('libmuffin*.so*'))
for item in private_libs:
    info = subprocess.check_output(['readelf','-d',item],text=True)
    soname = re.search(r'\(SONAME\).*?\[(.*?)\]',info)
    name = soname[1] if soname else item.name
    canonical = root/'usr/lib'/name
    if canonical != item:
        if not canonical.is_file():
            shutil.copy2(item,canonical)
        item.unlink()
        item.symlink_to(os.path.relpath(canonical,item.parent))
# Typelibs open additional libraries lazily through GObject Introspection.
for module in ('libcinnamon-desktop.so.4', 'libcinnamon-menu-3.so.0', 'libcvc.so.0',
               'libxapp.so.1', 'libnm.so.0', 'libnma.so.0', 'libupower-glib.so.3',
               'libgnomekbd.so.8', 'libkeybinder-3.0.so.0', 'libnotify.so.4',
               'libdbusmenu-gtk3.so.4', 'libdbusmenu-glib.so.4',
               'libgsound.so.0', 'libcanberra.so.0', 'libcanberra-gtk3.so.0', 'libibus-1.0.so.5', 'libaccountsservice.so.1'):
    elf('usr/lib/'+module)
tree('usr/lib/girepository-1.0')
tree('usr/lib/cjs')
for item in (root/'usr/lib/girepository-1.0').glob('Mate*'):
    item.unlink()

# Python 3.15 serves Cinnamon. Keep the existing Python 3.12 LSP environment.
for version in ('3.12', '3.15'):
    programs('python'+version)
    tree('usr/lib/python'+version)
    for module in sorted((src/('usr/lib/python'+version)).rglob('*.so')):
        elf(module.relative_to(src))
link('usr/bin/python3', 'python3.15')
link('usr/bin/python', 'python3')
# Kitty embeds Python and loads its terminal engine and GLFW backends lazily.
if (root/'usr/lib/kitty').exists():
    shutil.rmtree(root/'usr/lib/kitty')
for obsolete in ('usr/bin/kitten', 'usr/libexec/dreamy-elf/usr/bin/kitten'):
    (root/obsolete).unlink(missing_ok=True)
tree('usr/lib/kitty')
for module in (src/'usr/lib/kitty').rglob('*.so'):
    elf(module.relative_to(src))
for module in (src/'usr/lib').glob('libglfw*.so*'):
    elf(module.relative_to(src))
(root/'etc/xdg/kitty').mkdir(parents=True, exist_ok=True)
(root/'etc/xdg/kitty/kitty.conf').write_text('''font_family DejaVu Sans Mono
font_size 12.0
linux_display_server x11
shell /bin/sh
shell_integration disabled
confirm_os_window_close 0
''')
for item in (src/'usr/share/terminfo').rglob('xterm-kitty'):
    copy(item.relative_to(src))
for name in ('cinnamon-session', 'cinnamon-session-cinnamon', 'cinnamon-settings',
             'cinnamon-launcher', 'cinnamon-menu-editor', 'cinnamon-desktop-editor',
             'cinnamon-keyboard-display', 'cinnamon-looking-glass', 'xlet-settings',
             'xlet-about-dialog', 'cinnamon-slideshow', 'cinnamon-screensaver-command'):
    if (src/'usr/bin'/name).exists():
        copy('usr/bin/'+name)

programs('gvfsd gvfsd-computer gvfsd-trash gvfsd-metadata gvfsd-recent', 'usr/libexec/gvfs')
for mount in ('computer', 'trash', 'recent'):
    copy('usr/share/gvfs/mounts/'+mount+'.mount')
for module in sorted((src/'usr/lib/gio/modules').glob('*.so')):
    if module.name == 'libgioremote-volume-monitor.so':
        continue
    elf(module.relative_to(src))
alpine('gio-querymodules', root/'usr/lib/gio/modules')

for area in ('cinnamon', 'cinnamon-session', 'cinnamon-control-center',
             'cinnamon-settings-daemon-3.0', 'cjs-1.0', 'nemo', 'xapp',
             'libgnomekbd', 'libnma', 'desktop-directories', 'dbus-1',
             'xml/iso-codes', 'icu', 'pixmaps', 'thumbnailers', 'X11/app-defaults', 'defaults/at-spi2', 'libwacom'):
    if (src/'usr/share'/area).is_dir():
        tree('usr/share/'+area)
for item in (root/'usr/share/desktop-directories').glob('mate-*'):
    item.unlink()
for area in ('dbus-1', 'xdg/menus'):
    tree('etc/'+area)
for item in (root/'etc/xdg/menus').glob('mate-*'):
    item.unlink()
for item in (root/'usr/share/dbus-1/services').glob('*'):
    if any(s in item.name.lower() for s in ('mate', 'caja', 'udisks', 'mtpvolumemonitor')):
        item.unlink()
apps = root/'usr/share/applications'
apps.mkdir(parents=True, exist_ok=True)
for pattern in ('cinnamon*.desktop', 'nemo*.desktop', 'org.kde.kate.desktop',
                'xterm.desktop', 'kitty*.desktop', 'dconf-editor.desktop', 'mate-system-monitor.desktop'):
    for item in (src/'usr/share/applications').glob(pattern):
        copy(item.relative_to(src))
monitor_entry = apps/'mate-system-monitor.desktop'
monitor_entry.write_text(monitor_entry.read_text().replace('OnlyShowIn=MATE;\n', ''))
for helper in ('msm-kill', 'msm-renice'):
    elf('usr/libexec/mate-system-monitor/'+helper)
if (root/'usr/share/zoneinfo').exists():
    shutil.rmtree(root/'usr/share/zoneinfo')
tree('usr/share/zoneinfo')
for name in ('localtime', 'timezone'):
    (root/'etc'/name).unlink(missing_ok=True)
    link('etc/'+name, '../tmp/dreamyos-time/'+name)
# Run the native shell as a managed session component, without Linux process
# policing from cinnamon-launcher/cinnamon-killer-daemon.
entry = apps/'cinnamon.desktop'
entry.write_text(entry.read_text().replace('Exec=/usr/bin/cinnamon-launcher', 'Exec=/usr/bin/cinnamon'))
(root/'usr/share/cinnamon-session/sessions/cinnamon.session').write_text('''[Cinnamon Session]
Name=Cinnamon
RequiredComponents=cinnamon;cinnamon-settings-daemon-xsettings;cinnamon-settings-daemon-keyboard;cinnamon-settings-daemon-clipboard;nemo-autostart;
DesktopName=X-Cinnamon
''')
(root/'etc/xdg/autostart').mkdir(exist_ok=True)
for name in ('xsettings', 'keyboard', 'clipboard', 'media-keys', 'a11y-settings', 'settings-remap'):
    copy('etc/xdg/autostart/cinnamon-settings-daemon-'+name+'.desktop')

# Keep the original dreamyOS wallpaper. All UI styling comes from upstream.
wallpaper = root/'usr/share/backgrounds/dreamyos/dreamyos-night.png'
wallpaper.parent.mkdir(parents=True, exist_ok=True)
shutil.copy2(Path(__file__).resolve().parent.parent/'mate/artwork/dreamyos-night-3840x2160.png', wallpaper)
catalog = root/'usr/share/cinnamon-background-properties/dreamyos.xml'
catalog.parent.mkdir(parents=True, exist_ok=True)
catalog.write_text('''<?xml version="1.0"?>
<wallpapers><wallpaper deleted="false">
<name>dreamyOS Night</name>
<filename>/usr/share/backgrounds/dreamyos/dreamyos-night.png</filename>
<options>zoom</options><pcolor>#090d19</pcolor><scolor>#090d19</scolor>
<shade_type>solid</shade_type></wallpaper></wallpapers>
''')
info = root/'usr/share/doc/dreamyos-wallpaper'
info.mkdir(parents=True, exist_ok=True)
shutil.copy2(Path(__file__).resolve().parent.parent/'mate/artwork/README.md', info/'README.md')

settings.stage(root)
kate.stage(src, root, elf, copy, tree, link)
(root/'etc/xdg/menus/applications.menu').unlink(missing_ok=True)
link('etc/xdg/menus/applications.menu', 'cinnamon-applications.menu')
llvm.stage(work, root, elf, copy, tree, link)
pylsp.stage(src, root, elf, copy, tree, link)
p = root/'usr/bin/pylsp'
p.write_text(p.read_text().replace('#!/usr/bin/python3 -B', '#!/usr/bin/python3.12 -B'))
for filename, record in (('passwd', 'dreamy:x:1000:1000:dreamy:/tmp/home:/bin/sh'),
                         ('group', 'dreamy:x:1000:')):
    path = root/'etc'/filename
    if record not in path.read_text().splitlines():
        with path.open('a') as out:
            print(record, file=out)

handlers = {}
for entry in sorted(apps.glob('*.desktop')):
    for line in entry.read_text().splitlines():
        if line.startswith('MimeType='):
            for mime in filter(None, line.split('=',1)[1].split(';')):
                handlers.setdefault(mime, []).append(entry.name)
(apps/'mimeinfo.cache').write_text('[MIME Cache]\n'+''.join(
    mime+'='+';'.join(names)+';\n' for mime,names in sorted(handlers.items())))
(root/'etc/xdg/mimeapps.list').write_text('''[Default Applications]
inode/directory=nemo.desktop;
x-scheme-handler/computer=nemo.desktop;
x-scheme-handler/trash=nemo.desktop;
text/plain=org.kde.kate.desktop;
text/x-python=org.kde.kate.desktop;
text/x-csrc=org.kde.kate.desktop;
text/x-c++src=org.kde.kate.desktop;
''')
if not (root/'etc/machine-id').exists():
    (root/'etc/machine-id').write_text(os.urandom(16).hex()+'\n')
link('var/lib/dbus/machine-id', '../../../etc/machine-id')
(root/'etc/shells').write_text('/bin/sh\n/bin/ash\n')

schemas = 'usr/share/glib-2.0/schemas'
(root/schemas).mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=work/'cinnamon') as tmp:
    config=Path(tmp)/'schemas'
    config.mkdir()
    for item in (src/schemas).iterdir():
        if item.suffix in ('.xml', '.override') and (item.name.startswith('org.mate.system-monitor.') or not any(n in item.name.lower() for n in ('mate','pluma','marco','caja'))):
            shutil.copy2(item, config/item.name)
    (config/'99-dreamyos.gschema.override').write_text('''[org.cinnamon.desktop.background]
picture-uri='file:///usr/share/backgrounds/dreamyos/dreamyos-night.png'
picture-options='zoom'
primary-color='#090d19'
secondary-color='#090d19'
color-shading-type='solid'
[org.cinnamon.desktop.interface]
gtk-theme='Adwaita-dark'
clock-use-24h=true
clock-show-date=true
icon-theme='Mint-Y'
cursor-theme='Adwaita'
cursor-size=24
scaling-factor=1
text-scaling-factor=1.25
font-name='DejaVu Sans 11'
[org.cinnamon.desktop.wm.preferences]
theme='Adwaita-dark'
titlebar-font='DejaVu Sans Bold 11'
[org.cinnamon.settings-daemon.plugins.xsettings]
overrides={'Xft/DPI': <122880>}
[org.gnome.desktop.interface]
gtk-theme='Adwaita-dark'
color-scheme='prefer-dark'
icon-theme='Mint-Y'
cursor-theme='Adwaita'
cursor-size=24
font-name='DejaVu Sans 11'
text-scaling-factor=1.25
[org.cinnamon.desktop.default-applications.terminal]
exec='kitty'
exec-arg='--'
[org.cinnamon]
enable-nm-agent=false
enable-polkit-agent=false
enable-ssh-agent=false
panels-height=['1:44']
favorite-apps=['nemo.desktop', 'kitty.desktop', 'org.kde.kate.desktop', 'cinnamon-settings.desktop']
[org.mate.system-monitor]
current-tab=2
view-as=0
[org.nemo.preferences]
show-directory-item-counts='never'
[org.cinnamon.desktop.screensaver]
lock-enabled=false
[org.cinnamon.desktop.lockdown]
disable-lock-screen=true
''')
    alpine('glib-compile-schemas','--strict','--targetdir',root/schemas,config)
    mime=Path(tmp)/'mime'
    shutil.copytree(src/'usr/share/mime/packages',mime/'packages')
    alpine('update-mime-database',mime,XDG_DATA_HOME=tmp)
    shutil.copytree(mime,root/'usr/share/mime',dirs_exist_ok=True,ignore=shutil.ignore_patterns('packages'))

pixbuf = 'usr/lib/gdk-pixbuf-2.0/2.10.0'
loaders = sorted((src/pixbuf/'loaders').glob('*.so'))
for module in loaders:
    elf(module.relative_to(src))
cache=alpine('gdk-pixbuf-query-loaders',*loaders).replace(os.fsencode(src),b'')
(root/pixbuf/'loaders.cache').write_bytes(cache)
(root/'etc/gtk-3.0').mkdir(exist_ok=True)
(root/'etc/gtk-3.0/settings.ini').write_text('''[Settings]
gtk-theme-name=Adwaita-dark
gtk-application-prefer-dark-theme=true
gtk-icon-theme-name=Mint-Y
gtk-cursor-theme-name=Adwaita
gtk-cursor-theme-size=24
gtk-font-name=DejaVu Sans 11
gtk-xft-dpi=122880
''')
# Expose GTK's bundled dark resource under the configured theme name.
# Alpine's GTK package omits the gnome-themes-extra alias directory.
dark = root/'usr/share/themes/Adwaita-dark/gtk-3.0'
dark.mkdir(parents=True, exist_ok=True)
for filename in ('gtk.css', 'gtk-dark.css'):
    (dark/filename).write_text('@import url("resource:///org/gtk/libgtk/theme/Adwaita/gtk-contained-dark.css");\n')
(root/'usr/share/themes/Adwaita-dark/index.theme').write_text('\n'.join([
    '[Desktop Entry]', 'Name=Adwaita-dark', 'Type=X-GNOME-Metatheme',
    '[X-GNOME-Metatheme]', 'GtkTheme=Adwaita-dark', 'MetacityTheme=Adwaita-dark',
    'IconTheme=Mint-Y', 'CursorTheme=Adwaita', '']))
# Native GTK 3 and Cinnamon ship their stock CSS in their own resources.
for face in ('DejaVuSans','DejaVuSansMono','DejaVuSerif'):
    for style in ('','-Bold'):
        copy('usr/share/fonts/dejavu/'+face+style+'.ttf')
copy('etc/fonts/fonts.conf')
for path in sorted((src/'etc/fonts/conf.d').glob('*.conf')):
    source=Path(os.readlink(path).lstrip('/')) if path.is_symlink() and os.readlink(path).startswith('/') else path.relative_to(src)
    copy(source,'etc/fonts/conf.d/'+path.name)
icons.stage(src, root, alpine)
# The Cinnamon image uses Mint-Y and Adwaita for the monitor too.
if (root/'usr/share/icons/mate').exists():
    shutil.rmtree(root/'usr/share/icons/mate')
(root/'usr/share/icons/default').unlink(missing_ok=True)
link('usr/share/icons/default', 'Adwaita')
licenses=root/'usr/share/licenses/cinnamon'
licenses.mkdir(parents=True,exist_ok=True)
for lock in ('packages.sha256', 'kitty.sha256'):
    shutil.copy2(Path(__file__).with_name(lock),licenses/lock)

# Only the single local desktop user may access this private system bus.
(root/'etc/dbus-1/dreamyos-system.conf').write_text('''<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN" "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>system</type><listen>unix:path=/tmp/runtime/system-bus</listen>
<auth>EXTERNAL</auth><policy context="default"><allow user="root"/><allow user="dreamy"/></policy>
<policy user="dreamy"><allow own="*"/><deny own="org.freedesktop.timedate1"/><allow send_destination="*"/><allow receive_sender="*"/></policy>
<policy user="root"><allow own="*"/><allow send_destination="*"/><allow receive_sender="*"/></policy></busconfig>
''')
