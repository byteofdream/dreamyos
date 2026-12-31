"""Apply small portability fixes to Cinnamon's Python settings launcher."""
from pathlib import Path


def stage(root):
    path = root/'usr/share/cinnamon/cinnamon-settings/cinnamon-settings.py'
    text = path.read_text()
    before = '''        for module in map(__import__, to_import):
            try:
                mod = module.Module(self.content_box)'''
    after = '''        for module_name in to_import:
            try:
                module = __import__(module_name)
                mod = module.Module(self.content_box)'''
    if before not in text:
        raise RuntimeError('Cinnamon settings module loader changed upstream')
    text = text.replace(before, after).replace(
        'print(f"failed to load python module {module}", file=sys.stderr)',
        'print(f"cinnamon-settings: unavailable module {module_name}", file=sys.stderr)')
    path.write_text(text)

    # The region/city selector works without the optional TimezoneMap library.
    path = root/'usr/share/cinnamon/cinnamon-settings/modules/cs_calendar.py'
    text = path.read_text().replace("gi.require_version('TimezoneMap', '1.0')\nfrom gi.repository import TimezoneMap\n", '')
    before = '''            widget = SettingsWidget()
            self.tz_map = TimezoneMap.TimezoneMap.new()
            self.tz_map.set_size_request(-1, 205)
            widget.pack_start(self.tz_map, True, True, 0)
            settings.add_row(widget)
'''
    if before not in text:
        raise RuntimeError('Cinnamon calendar page changed upstream')
    text = text.replace(before, '')
    for line in ("            self.tz_map.set_sensitive(False)\n",
                 "            self.tz_map.set_timezone(self.zone)\n",
                 "            self.tz_map.connect('location-changed', self.on_map_location_changed)\n"):
        text = text.replace(line, '')
    text = text.replace('''    def on_map_location_changed(self, *args):
        self.set_timezone(self.tz_map.get_location().props.zone)

''', '')
    text = text.replace('''            self.tz_selector.set_timezone(self.zone)

        self.proxy_handler.set_timezone''', '''            self.tz_selector.set_timezone(self.zone)
            self.date_chooser.update_date()
            self.time_chooser.update_time()

        self.proxy_handler.set_timezone''')
    text = text.replace('''        return str(self._proxy.get_cached_property('Timezone')).lstrip('\\'').rstrip('\\'')''',
                        '''        value = self._proxy.get_cached_property('Timezone')
        return value.unpack() if value is not None else None''')
    text = text.replace('''        super(TimeZoneSelector, self).__init__()
''', '''        super(TimeZoneSelector, self).__init__()
        self._updating = False
        self.timezone = "Etc/UTC"
''')
    text = text.replace('''        REGION_NAMES = {
''', '''        REGION_NAMES = {
            "Etc": _("UTC and fixed offsets"),
''')
    start = text.index('    def set_timezone(self, timezone):', text.index('class TimeZoneSelector'))
    text = text[:start]+'''    def set_timezone(self, timezone):
        if timezone in ("UTC", "Universal", "GMT"):
            timezone = "Etc/UTC"
        region, city = timezone.split('/', maxsplit=1)
        if region not in self.region_map:
            return
        self._updating = True
        try:
            self.timezone = timezone
            self.region_combo.set_active_id(region)
            self.city_combo.set_model(self.region_map[region])
            self.city_combo.set_active_id(city)
        finally:
            self._updating = False

    def on_region_changed(self, *args):
        if self._updating:
            return
        region = self.region_combo.get_active_id()
        if region not in self.region_map:
            return
        self.city_combo.set_model(self.region_map[region])
        self.city_combo.set_active(0)

    def on_city_changed(self, *args):
        if self._updating:
            return
        region = self.region_combo.get_active_id()
        city = self.city_combo.get_active_id()
        if region is None or city is None:
            return
        self.timezone = region + '/' + city
        self.emit('timezone-changed', self.timezone)

    def get_timezone(self):
        return self.timezone
'''
    path.write_text(text)


    # The power proxy is absent until a platform power backend is available.
    # Keep a truthful unknown-battery icon and a visible settings launcher.
    path = root/'usr/share/cinnamon/applets/power@cinnamon.org/applet.js'
    text = path.read_text()
    before = "        this.panel_icon_name = ''; // remember the panel icon name (so we only set it when it actually changes)"
    after = before + "\n" + '''        this.set_applet_icon_symbolic_name("xsi-battery-missing");
        this.set_applet_tooltip(_("Power Settings"));'''
    if before not in text:
        raise RuntimeError('Cinnamon power applet initialization changed upstream')
    text = text.replace(before, after)
    before = '''        this.menu.addSettingsAction(_("Power Settings"), 'power');'''
    after = '''        const powerSettings = new PopupMenu.PopupIconMenuItem(
            _("Power Settings"), "xsi-battery-symbolic", St.IconType.SYMBOLIC);
        powerSettings.connect('activate', () => {
            imports.misc.util.spawnCommandLine("cinnamon-settings power");
        });
        this.menu.addMenuItem(powerSettings);'''
    if before not in text:
        raise RuntimeError('Cinnamon power settings menu changed upstream')
    path.write_text(text.replace(before, after))
