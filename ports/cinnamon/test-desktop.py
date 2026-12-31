#!/usr/bin/python3
"""Guest checks for desktop geometry, scaling, image loaders and icon data."""
import os
import re
from pathlib import Path
import gi

gi.require_version('Gtk', '3.0')
from gi.repository import Gtk, Gdk, GdkPixbuf, Gio, GLib

Gtk.init([])
screen = Gdk.Screen.get_default()
expected = tuple(map(int, os.environ['DREAMY_SCREEN_SIZE'].split('x')))
actual = (screen.get_width(), screen.get_height())
assert actual == expected, (actual, expected)
settings = Gtk.Settings.get_default()
assert settings.get_property('gtk-xft-dpi') == 120 * 1024
assert settings.get_property('gtk-cursor-theme-size') == 24
assert settings.get_property('gtk-cursor-theme-name') == 'Adwaita'
assert settings.get_property('gtk-icon-theme-name') == 'Mint-Y'
assert settings.get_property('gtk-theme-name') == 'Adwaita-dark'
window = Gtk.Window()
found, background = window.get_style_context().lookup_color('theme_bg_color')
assert found and max(background.red, background.green, background.blue) < .3, background.to_string()
window.destroy()
names = {'folder', 'user-home', 'user-desktop', 'user-trash', 'computer',
         'cs-backgrounds', 'cs-themes', 'cs-mouse', 'cs-display', 'cs-date-time',
         'utilities-terminal', 'utilities-system-monitor', 'kitty', 'nemo', 'kate',
         'view-refresh', 'document-open', 'document-save', 'edit-copy', 'edit-paste',
         'audio-volume-high-symbolic', 'network-wired-symbolic'}
names.update({'cs-power', 'battery', 'xsi-battery-symbolic', 'xsi-battery-missing-symbolic'})
for desktop in Path('/usr/share/applications').glob('*.desktop'):
    names.update(re.findall(r'^Icon=(.+)$', desktop.read_text(), re.M))
for module in Path('/usr/share/cinnamon/cinnamon-settings/modules').glob('*.py'):
    names.update(re.findall(r'SidePage\([^\n]*?"(cs-[\w-]+)"', module.read_text()))
count = 0
for name in sorted(names):
    if name.startswith('/'):
        assert Path(name).is_file(), name
        continue
    for size in (16, 24, 32, 48, 64, 96, 128):
        icon = Gtk.IconTheme.get_default().lookup_icon(name, size, Gtk.IconLookupFlags.FORCE_SIZE)
        assert icon is not None, (name, size)
        pixbuf = icon.load_icon()
        assert (pixbuf.get_width(), pixbuf.get_height()) == (size, size), (name, size)
        count += 1
symbolic = set()
for directory in ('/usr/share/cinnamon', '/usr/lib/python3.15/site-packages/xapp'):
    for module in Path(directory).rglob('*'):
        if module.suffix in ('.py', '.js', '.json'):
            symbolic.update(re.findall(r'''['"](xsi-[a-zA-Z0-9_-]+)['"]''', module.read_text()))
for name in sorted(symbolic):
    if name.endswith('-'):
        continue
    for size in (16, 24, 32):
        icon = Gtk.IconTheme.get_default().lookup_icon(name, size,
                Gtk.IconLookupFlags.FORCE_SYMBOLIC | Gtk.IconLookupFlags.FORCE_SIZE)
        assert icon is not None, name
        pixbuf = icon.load_icon()
        assert (pixbuf.get_width(), pixbuf.get_height()) == (size, size), (name, size)
        count += 1
print('cinnamon-test: loaded %d application, settings and toolbar icon variants' % count, flush=True)
wallpaper = '/usr/share/backgrounds/dreamyos/dreamyos-night.png'
assert Path(wallpaper).is_file()
pixbuf = GdkPixbuf.Pixbuf.new_from_file_at_scale(wallpaper, 320, 180, False)
assert (pixbuf.get_width(), pixbuf.get_height()) == (320, 180)
connection = Gio.bus_get_sync(Gio.BusType.SESSION, None)
reply = connection.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus',
                             'org.freedesktop.DBus', 'NameHasOwner',
                             GLib.Variant('(s)', ('org.Cinnamon.Background',)),
                             None, Gio.DBusCallFlags.NONE, 5000, None)
assert reply.unpack() == (True,)
print('cinnamon-test: physical resolution, scaling, cursor, icons and wallpaper PASS', flush=True)
