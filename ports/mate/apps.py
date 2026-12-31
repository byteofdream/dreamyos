"""Install the MATE applications, applet servers and their runtime data."""


def stage(src, root, elf, copy, tree, link):
    for name in '''atril atril-previewer atril-thumbnailer caja-sendto engrampa eom
                   gucharmap mate-calc mate-calc-cmd mate-cpufreq-selector
                   mate-dictionary mate-disk-image-mounter mate-disk-usage-analyzer
                   mate-notification-properties mate-power-manager mate-power-preferences
                   mate-power-statistics mate-screensaver mate-screensaver-command
                   mate-screensaver-preferences mate-screenshot mate-search-tool
                   mate-system-log mate-system-monitor mate-volume-control
                   mate-volume-control-status-icon'''.split():
        elf('usr/bin/' + name)
    elf('usr/sbin/mate-power-backlight-helper')
    link('usr/bin/mate-calculator', 'mate-calc')
    link('usr/bin/mate-panel-screenshot', 'mate-screenshot')

    # D-Bus starts each panel applet and the notification daemon on demand.
    for name in '''accessx-status-applet atrild battstat-applet command-applet
                   engrampa-server mate-brightness-applet mate-charpick-applet
                   mate-cpufreq-applet mate-dictionary-applet mate-drivemount-applet
                   mate-geyes-applet mate-indicator-applet mate-indicator-applet-appmenu
                   mate-indicator-applet-complete mate-inhibit-applet mate-multiload-applet
                   mate-netspeed-applet mate-notification-applet mate-notification-daemon
                   mate-screensaver-dialog mate-screensaver-gl-helper mate-sensors-applet
                   mate-volume-control-applet mateweather-applet polkit-mate-authentication-agent-1
                   timer-applet trashapplet mate-screensaver/floaters mate-screensaver/popsquares
                   mate-screensaver/slideshow mate-system-monitor/msm-kill mate-system-monitor/msm-renice
                   webkit2gtk-4.1/WebKitNetworkProcess webkit2gtk-4.1/WebKitWebProcess'''.split():
        elf('usr/libexec/' + name)
    for name in ('atril/3/backends', 'caja/extensions-2.0', 'caja-sendto/plugins', 'eom/plugins',
                 'mate-notification-daemon/engines', 'mate-sensors-applet/plugins',
                 'webkit2gtk-4.1/injected-bundle'):
        for entry in sorted((src/'usr/lib'/name).iterdir()):
            if entry.suffix == '.so':
                elf(entry.relative_to(src))
            elif entry.suffix in ('.plugin', '.atril-backend'):
                copy(entry.relative_to(src))
    for name in ('atril', 'backgrounds/cosmos', 'caja-extensions', 'engrampa', 'eom',
                 'mate-applets', 'mate-dict', 'mate-dictionary', 'mate-media',
                 'mate-power-manager', 'mate-screensaver', 'mate-sensors-applet', 'sounds/mate'):
        tree('usr/share/' + name)
    for group in ('actions', 'devices', 'status'):
        tree('usr/share/icons/hicolor/24x24/' + group)
    copy('usr/share/thumbnailers/atril.thumbnailer')
    copy('usr/libexec/engrampa/isoinfo.sh')

    # Engrampa delegates compression to external programs. Keep Mach-O
    # launchers in /usr/bin even for tools Alpine normally puts in /bin.
    for name in ('tar', 'gzip', 'grep'):
        elf('bin/' + name, 'usr/bin/' + name)
        link('bin/' + name, '../usr/bin/' + name)
    for name in 'find xargs zip unzip zipinfo bzip2 bunzip2 xz zstd 7zz'.split():
        elf('usr/bin/' + name)
    for name, target in (('7z', '7zz'), ('unxz', 'xz'), ('xzcat', 'xz'), ('lzma', 'xz'),
                         ('unlzma', 'xz'), ('unzstd', 'zstd'), ('zstdcat', 'zstd')):
        link('usr/bin/' + name, target)
    copy('bin/gunzip')

    # No system D-Bus, PAM login or audio driver on the RAM desktop. The
    # settings remain accessible without launching these agents on login.
    for name in ('mate-power-manager', 'mate-screensaver', 'mate-volume-control-status-icon',
                 'polkit-mate-authentication-agent-1'):
        (root/'etc/xdg/autostart'/(name + '.desktop')).unlink(missing_ok=True)
    for name in ('org.mate.PowerManager', 'org.mate.ScreenSaver'):
        (root/'usr/share/dbus-1/services'/(name + '.service')).unlink(missing_ok=True)
    # TeX Live provides libkpathsea for Atril, but xdvi itself isn't installed.
    (root/'usr/share/applications/xdvi.desktop').unlink(missing_ok=True)
