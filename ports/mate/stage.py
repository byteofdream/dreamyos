#!/usr/bin/env python3
"""Stage Alpine MATE and Xwayland into an existing dreamyOS Weston root."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import apps as mate_apps
import kate
import llvm
import pylsp

work = Path(sys.argv[1]).resolve()
root = Path(sys.argv[2]).resolve()
src = work/'mate/sysroot'
if root == Path('/') or not (root/'lib/ld-musl-x86_64.so.1').is_file():
    raise SystemExit('mate: expected a prepared dreamyOS root filesystem')
search = [src/p for p in ('usr/lib', 'lib', 'usr/lib/weston', 'usr/lib/pulseaudio',
                          'usr/lib/gvfs', 'usr/lib/libproxy')]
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
    copy(path, target)
    info = subprocess.check_output(['readelf', '-d', src/path], text=True,
                                   env=dict(os.environ, LC_ALL='C'))
    for name in re.findall(r'\(NEEDED\).*?\[(.*?)\]', info):
        if name in seen:
            continue
        seen.add(name)
        if '/' in name:
            raise ValueError('invalid library name ' + name)
        if any((root/base/name).is_file() for base in ('lib', 'usr/lib')):
            continue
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

# Caja needs libxml2 2.13. Replace the older copy pulled in by Mesa's LLVM.
elf('usr/lib/libxml2.so.2')
programs('''mate-session mate-panel marco caja mate-terminal pluma mate-about
            mate-color-select mate-desktop-item-edit mate-session-save
            mate-session-properties mate-session-inhibit caja-connect-server
            caja-file-management-properties caja-autorun-software marco-message
            dbus-daemon dbus-run-session dbus-launch dbus-send dbus-monitor
            dbus-uuidgen dbus-update-activation-environment gsettings gdbus gio dconf dconf-editor''')
programs('''mate-control-center mate-about-me mate-appearance-properties mate-at-properties
            mate-default-applications-properties mate-display-properties mate-font-viewer
            mate-keybinding-properties mate-keyboard-properties mate-mouse-properties
            mate-network-properties mate-system-info mate-thumbnail-font mate-time-admin
            mate-window-properties marco-theme-viewer''')
programs('mate-display-properties-install-systemwide', 'usr/sbin')
copy('usr/share/thumbnailers/mate-font-viewer.thumbnailer')

# The main menu editor and the local desktop guide use GTK through PyGObject.
programs('python3.12')
link('usr/bin/python3', 'python3.12')
link('usr/bin/python', 'python3')
tree('usr/lib/python3.12')
for module in sorted((src/'usr/lib/python3.12').rglob('*.so')):
    elf(module.relative_to(src))
for name in ('GLib', 'Gio', 'GObject', 'GModule', 'GdkPixbuf', 'MateMenu'):
    copy(f'usr/lib/girepository-1.0/{name}-2.0.typelib')
for name in ('Gdk-3.0', 'GdkX11-3.0', 'Gtk-3.0', 'Atk-1.0', 'Pango-1.0', 'PangoCairo-1.0',
             'HarfBuzz-0.0', 'cairo-1.0', 'xlib-2.0', 'freetype2-2.0',
             'Eom-1.0', 'Peas-1.0', 'PeasGtk-1.0'):
    copy(f'usr/lib/girepository-1.0/{name}.typelib')
mozo = copy('usr/bin/mozo')
mozo.write_text('#!/usr/bin/python3 -B\n' + mozo.read_text().split('\n', 1)[1])
programs('''clock-applet fish-applet notification-area-applet wnck-applet
            mate-settings-daemon mate-session-check-accelerated
            mate-session-check-accelerated-gl-helper mate-session-check-accelerated-gles-helper
            msd-locate-pointer dconf-service gio-launch-desktop vte-urlencode-cwd
            at-spi-bus-launcher at-spi2-registryd''', 'usr/libexec')
programs('gvfsd gvfsd-computer gvfsd-trash gvfsd-metadata gvfsd-recent', 'usr/libexec/gvfs')
for mount in ('computer', 'trash', 'recent'):
    copy('usr/share/gvfs/mounts/'+mount+'.mount')
copy('usr/bin/mate-wm')
for path in ('usr/lib/mate-settings-daemon', 'usr/lib/pluma/plugins', 'usr/lib/gio/modules'):
    for module in sorted((src/path).glob('*.so')):
        # The ramdisk has no system D-Bus or Linux device monitors.
        if module.name == 'libgioremote-volume-monitor.so':
            continue
        elf(module.relative_to(src))
        if 'pluma' in path:
            copy(Path(path)/(module.stem[3:]+'.plugin'))
    for plugin in sorted((src/path).glob('*.mate-settings-plugin')):
        copy(plugin.relative_to(src))
elf('usr/lib/libmatemixer/libmatemixer-null.so')
alpine('gio-querymodules', root/'usr/lib/gio/modules')

for name in ('applications', 'caja', 'dbus-1', 'icu', 'libmate-desktop', 'marco',
             'mate', 'mate-about', 'mate-panel', 'mate-session-manager',
             'mate-settings-daemon', 'pixmaps', 'pluma', 'gtksourceview-4', 'mozo',
             'mate-control-center', 'mate-time-admin', 'desktop-directories',
             'help/C/mate-user-guide', 'backgrounds/mate', 'mate-background-properties'):
    tree('usr/share/'+name)
for item in (src/'usr/share/mate/desktop-directories').glob('*.directory'):
    link('usr/share/desktop-directories/'+item.name, '../mate/desktop-directories/'+item.name)
for theme in sorted((src/'usr/share/themes').iterdir()):
    for name in ('gtk-2.0', 'gtk-3.0', 'metacity-1', 'index.theme', 'COPYING'):
        item = theme/name
        if item.is_dir():
            tree(item.relative_to(src))
        elif item.is_file():
            copy(item.relative_to(src))

# Xwayland provides one fullscreen surface. Let Weston handle compositing
# and make Caja own the desktop without opening a file browser at login.
for program, before, after in (
        ('marco', 'Exec=marco', 'Exec=marco --no-composite'),
        ('mate-user-guide', 'Exec=yelp help:mate-user-guide', 'Exec=mate-user-guide'),
        ('caja', 'Exec=/usr/bin/caja', 'Exec=/usr/bin/caja --no-default-window --force-desktop')):
    entry = root/'usr/share/applications'/(program+'.desktop')
    lines = entry.read_text().splitlines()
    lines[lines.index(before)] = after
    entry.write_text('\n'.join(lines)+'\n')

for entry in ('dbus-1/services/org.gtk.vfs.MTPVolumeMonitor.service',
              'dbus-1/services/org.gtk.vfs.UDisks2VolumeMonitor.service'):
    (root/'usr/share'/entry).unlink(missing_ok=True)

# The full wallpaper catalogs above include localized names and artists.
license_dir = root/'usr/share/licenses/mate-backgrounds'
license_dir.mkdir(parents=True, exist_ok=True)
shutil.copy2(Path(__file__).with_name('COPYING.backgrounds'), license_dir/'COPYING')
(license_dir/'AUTHORS').write_text('''Stripes.png
Copyright © 2010 Jakub Steiner <jimmac@novell.com>
GPL-2.0-or-later
https://github.com/mate-desktop/mate-backgrounds/tree/v1.26.0
''', encoding='utf-8')
for name in ('Locations.xml', 'locations.dtd'):
    copy('usr/share/libmateweather/'+name)

# Install the project's original wallpaper alongside the MATE catalog.
wallpaper = root/'usr/share/backgrounds/dreamyos/dreamyos-night.png'
wallpaper.parent.mkdir(parents=True, exist_ok=True)
shutil.copy2(Path(__file__).with_name('artwork')/'dreamyos-night-3840x2160.png', wallpaper)
(root/'usr/share/mate-background-properties/dreamyos.xml').write_text('''<?xml version="1.0"?>
<!DOCTYPE wallpapers SYSTEM "mate-wp-list.dtd">
<wallpapers>
  <wallpaper deleted="false">
    <name>dreamyOS Night</name>
    <filename>/usr/share/backgrounds/dreamyos/dreamyos-night.png</filename>
    <options>zoom</options>
    <pcolor>#090d19</pcolor>
    <scolor>#090d19</scolor>
    <shade_type>solid</shade_type>
  </wallpaper>
</wallpapers>
''')
artwork_info = root/'usr/share/doc/dreamyos-wallpaper'
artwork_info.mkdir(parents=True, exist_ok=True)
shutil.copy2(Path(__file__).with_name('artwork')/'README.md', artwork_info/'README.md')
for name in ('dbus-1', 'xdg/menus', 'xdg/autostart'):
    tree('etc/'+name)
kate.stage(src, root, elf, copy, tree, link)
llvm.stage(work, root, elf, copy, tree, link)
pylsp.stage(src, root, elf, copy, tree, link)
mate_apps.stage(src, root, elf, copy, tree, link)
# Keep the desktop user's home on the writable part of the ramdisk.
for filename, record in (('passwd', 'dreamy:x:1000:1000:dreamy:/tmp/home:/bin/sh'),
                         ('group', 'dreamy:x:1000:')):
    path = root/'etc'/filename
    if record not in path.read_text().splitlines():
        with path.open('a') as out:
            print(record, file=out)

# update-mime-database identifies content types. GIO needs a separate index
# of their handlers, normally built by the desktop-file-utils package hook.
apps = root/'usr/share/applications'
handlers = {}
for entry in sorted(apps.glob('*.desktop')):
    for line in entry.read_text().splitlines():
        if line.startswith('MimeType='):
            for mime_type in filter(None, line.split('=', 1)[1].split(';')):
                handlers.setdefault(mime_type, []).append(entry.name)
folder = 'caja-folder-handler.desktop'
if folder not in handlers.get('inode/directory', ()):
    raise SystemExit('mate: missing Caja directory handler')
for scheme in ('computer', 'trash', 'recent'):
    handlers['x-scheme-handler/'+scheme] = [folder]
defaults = {}
for mime_type, entries in handlers.items():
    # Keep folder navigation in Caja and plain text in Pluma. Kate also
    # advertises both, and remains available in the Open With submenu.
    for preferred in (folder, 'pluma.desktop', 'eom.desktop', 'atril.desktop', 'engrampa.desktop'):
        if preferred in entries:
            defaults[mime_type] = preferred
            break
(apps/'mimeinfo.cache').write_text('[MIME Cache]\n' + ''.join(
    key+'='+';'.join(value)+';\n' for key, value in sorted(handlers.items())))
(root/'etc/xdg/mimeapps.list').write_text('[Default Applications]\n' + ''.join(
    key+'='+value+';\n' for key, value in sorted(defaults.items())))

# D-Bus needs a guest identity even in sessions without a system bus.
if not (root/'etc/machine-id').exists():
    (root/'etc/machine-id').write_text(os.urandom(16).hex()+'\n')
link('var/lib/dbus/machine-id', '../../../etc/machine-id')

# Build the same indexes as the Alpine package triggers. Never use the
# host's /usr/share data or ship host paths in the module caches.
schemas = 'usr/share/glib-2.0/schemas'
(root/schemas).mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=work/'mate') as tmp:
    config = Path(tmp)/'schemas'
    shutil.copytree(src/schemas, config)
    # Caja owns the desktop for the lifetime of the session. Avoid a second
    # background writer replacing its X pixmap during the startup crossfade.
    (config/'99-dreamyos.gschema.override').write_text("""[org.mate.background]
picture-filename='/usr/share/backgrounds/dreamyos/dreamyos-night.png'
picture-options='zoom'
primary-color='#090d19'
secondary-color='#090d19'
color-shading-type='solid'
background-fade=false
[org.mate.SettingsDaemon.plugins.background]
active=false
[org.mate.SettingsDaemon.plugins.xrdb]
active=false
[org.mate.caja.preferences]
show-directory-item-counts='never'
[org.mate.search-tool]
disable-quick-search=true
[org.mate.screensaver]
idle-activation-enabled=false
lock-enabled=false
[org.mate.lockdown]
disable-lock-screen=true
[org.mate.terminal.profile]
use-theme-colors=false
background-color='#0B1323'
foreground-color='#D8DDEC'
background-type='solid'
[org.mate.pluma]
color-scheme='classic'
[org.mate.Marco.general]
theme='Menta'
[org.mate.session]
default-session=['mate-settings-daemon', 'mate-terminal']
required-components-list=['windowmanager', 'panel', 'filemanager']
gnome-compat-startup=[]
[org.mate.interface]
icon-theme='mate'
gtk-theme='Menta'
[org.gnome.desktop.interface]
icon-theme='mate'
gtk-theme='Menta'
color-scheme='prefer-dark'
""")
    alpine('glib-compile-schemas', '--strict', '--targetdir', root/schemas, config)
    mime = Path(tmp)/'mime'
    shutil.copytree(src/'usr/share/mime/packages', mime/'packages')
    alpine('update-mime-database', mime, XDG_DATA_HOME=tmp)
    # Qt and KService also look up the generated per-type XML files.
    shutil.copytree(mime, root/'usr/share/mime', dirs_exist_ok=True,
                    ignore=shutil.ignore_patterns('packages'))

pixbuf = 'usr/lib/gdk-pixbuf-2.0/2.10.0'
loaders = sorted((src/pixbuf/'loaders').glob('*.so'))
for module in loaders:
    elf(module.relative_to(src))
cache = alpine('gdk-pixbuf-query-loaders', *loaders).replace(os.fsencode(src), b'')
if b'libpixbufloader-svg.so' not in cache:
    raise SystemExit('mate: SVG loader unavailable')
(root/pixbuf/'loaders.cache').write_bytes(cache)
(root/'etc/gtk-3.0').mkdir(exist_ok=True)
(root/'etc/gtk-3.0/settings.ini').write_text('''[Settings]
gtk-theme-name=Menta
gtk-application-prefer-dark-theme=true
gtk-icon-theme-name=mate
gtk-cursor-theme-name=mate
gtk-font-name=DejaVu Sans 10
''')
(root/'etc/gtk-2.0').mkdir(exist_ok=True)
(root/'etc/gtk-2.0/gtkrc').write_text('''gtk-theme-name="Menta"
gtk-icon-theme-name="mate"
gtk-cursor-theme-name="mate"
gtk-font-name="DejaVu Sans 10"
''')

for face in ('DejaVuSans', 'DejaVuSansMono', 'DejaVuSerif'):
    for style in ('', '-Bold'):
        copy('usr/share/fonts/dejavu/'+face+style+'.ttf')
copy('etc/fonts/fonts.conf')
for path in sorted((src/'etc/fonts/conf.d').glob('*.conf')):
    # Some Alpine links are absolute. Resolve them inside the sysroot.
    source = Path(os.readlink(path).lstrip('/')) if path.is_symlink() and os.readlink(path).startswith('/') else path.relative_to(src)
    copy(source, 'etc/fonts/conf.d/'+path.name)

# One complete set of panel-size MATE icons, plus larger desktop icons and
# the installed applications. Retain Menta's inherited theme hierarchy.
for theme in ('mate', 'mate-black', 'menta', 'hicolor', 'Adwaita'):
    copy('usr/share/icons/'+theme+'/index.theme')
for theme in ('mate', 'menta'):
    for folder in ('24x24', '48x48/places', '48x48/devices', '48x48/apps'):
        tree('usr/share/icons/'+theme+'/'+folder)
for folder in ('hicolor/24x24/apps', 'hicolor/48x48/apps', 'hicolor/scalable/apps',
               'hicolor/scalable/actions', 'Adwaita/16x16', 'Adwaita/symbolic'):
    tree('usr/share/icons/'+folder)
for name in ('left_ptr', 'xterm', 'hand1', 'hand2', 'fleur', 'crosshair', 'watch',
             'top_side', 'right_side', 'left_side', 'bottom_side', 'top_left_corner',
             'top_right_corner', 'bottom_left_corner', 'bottom_right_corner'):
    copy('usr/share/icons/mate/cursors/'+name)
    copy('usr/share/icons/mate-black/cursors/'+name)
link('usr/share/icons/default', 'mate')
for theme in ('mate', 'menta', 'hicolor', 'Adwaita'):
    icons = root/'usr/share/icons'/theme
    alpine('gtk-update-icon-cache', '-qif', icons)
    alpine('gtk-update-icon-cache', '-v', icons)
copy_dest = root/'usr/share/licenses/mate'
copy_dest.mkdir(parents=True, exist_ok=True)
shutil.copy2(Path(__file__).with_name('packages.sha256'), copy_dest/'packages.sha256')
