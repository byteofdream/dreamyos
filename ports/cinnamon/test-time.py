#!/usr/bin/python3
"""Check timedate1, live libc tzfile reloads and Cinnamon's calendar page."""
import gettext
import os
from pathlib import Path
import sys
import time
import gi

gi.require_version('Gtk', '3.0')
gi.require_version('CinnamonDesktop', '3.0')
from gi.repository import Gio, GLib, Gtk, CinnamonDesktop

Gtk.init([])
bus = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)
name = 'org.freedesktop.timedate1'
path = '/org/freedesktop/timedate1'

def call(method, signature, args):
    return bus.call_sync(name, path, name, method, GLib.Variant(signature, args),
                         None, Gio.DBusCallFlags.NONE, 5000, None)

def properties():
    return bus.call_sync(name, path, 'org.freedesktop.DBus.Properties', 'GetAll',
                         GLib.Variant('(s)', (name,)), None,
                         Gio.DBusCallFlags.NONE, 5000, None).unpack()[0]

original = properties()['Timezone']
wallclock = CinnamonDesktop.WallClock()

def check_panel_clock(zone):
    expected = GLib.DateTime.new_now_utc().to_timezone(GLib.TimeZone.new_identifier(zone)).format('%H')
    deadline = time.monotonic() + 3
    context = GLib.MainContext.default()
    while time.monotonic() < deadline:
        context.iteration(False)
        if wallclock.get_clock_for_format('%H') == expected:
            return
        time.sleep(.02)
    raise AssertionError(('panel clock', zone, wallclock.get_clock_for_format('%H'), expected))

try:
    for zone, offset in [('Etc/UTC', 0), ('Europe/Moscow', 10800),
                         ('America/New_York', -18000), ('Asia/Kathmandu', 20700)]:
        call('SetTimezone', '(sb)', (zone, False))
        assert properties()['Timezone'] == zone
        check_panel_clock(zone)
        assert Path('/etc/timezone').read_text().strip() == zone
        time.tzset()
        # January 1, 2026 uses winter time in New York.
        assert time.localtime(1767225600).tm_gmtoff == offset, zone
    for invalid in ('../../etc/passwd', '/etc/passwd', 'Europe/NoSuchCity'):
        try:
            call('SetTimezone', '(sb)', (invalid, False))
        except GLib.Error:
            pass
        else:
            raise AssertionError(invalid)
    assert properties()['Timezone'] == 'Asia/Kathmandu'
    start = time.time()
    mono = time.monotonic()
    call('SetTime', '(xbb)', (int((start + 2) * 1000000), False, False))
    assert abs(time.time() - (start + 2 + time.monotonic() - mono)) < 0.5
    call('SetTime', '(xbb)', (int((start + time.monotonic() - mono) * 1000000), False, False))
    try:
        time.clock_settime(time.CLOCK_REALTIME, time.time())
    except PermissionError:
        pass
    else:
        raise AssertionError('The unprivileged user can set the system clock directly')
    assert not properties()['CanNTP']
finally:
    call('SetTimezone', '(sb)', (original, False))

gettext.install('cinnamon', '/usr/share/locale')
sys.path[:0] = ['/usr/share/cinnamon/cinnamon-settings',
                '/usr/share/cinnamon/cinnamon-settings/modules']
import cs_calendar
module = cs_calendar.Module(Gtk.Box())
module.loaded = False
module.on_module_selected()
deadline = time.monotonic() + 10
context = GLib.MainContext.default()
while not hasattr(module, 'zone') and time.monotonic() < deadline:
    context.iteration(False)
    time.sleep(.02)
assert module.zone == original, getattr(module, 'zone', None)
assert module.tz_selector.get_timezone() == original
for zone in ('Europe/Moscow', 'Etc/UTC', 'America/New_York'):
    module.tz_selector.set_timezone(zone)
    assert module.tz_selector.get_timezone() == zone
assert not module.ntp_switch.get_sensitive()
try:
    # Exercise actual user-selection signals and asynchronous D-Bus callbacks.
    module.tz_selector.region_combo.set_active_id('Europe')
    module.tz_selector.city_combo.set_active_id('Moscow')
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        context.iteration(False)
        if module.zone == 'Europe/Moscow' and properties()['Timezone'] == 'Europe/Moscow':
            break
        time.sleep(.02)
    else:
        raise AssertionError('The region/city UI did not update timedate1')
    assert module.time_chooser.get_time().hour == time.localtime().tm_hour
finally:
    call('SetTimezone', '(sb)', (original, False))

print('cinnamon-test: XNU clock, live timezones, permissions and calendar settings PASS', flush=True)
