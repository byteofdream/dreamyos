"""Stage complete upstream icon themes with content-deduplicated aliases."""
import hashlib
import os
from pathlib import Path
import shutil


def stage(src, root, alpine):
    # Retain every size and icon name, including HiDPI and legacy GTK names.
    # Relative symlinks avoid duplicating the many upstream bitmap aliases.
    for theme in ('hicolor', 'Adwaita', 'Mint-Y'):
        origin = src/'usr/share/icons'/theme
        target = root/'usr/share/icons'/theme
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        files = {}
        for item in sorted(origin.rglob('*')):
            relative = item.relative_to(origin)
            dest = target/relative
            if item.is_dir():
                dest.mkdir(parents=True, exist_ok=True)
            elif item.is_file() and item.name != 'icon-theme.cache':
                dest.parent.mkdir(parents=True, exist_ok=True)
                data = item.read_bytes()
                digest = hashlib.sha256(data).digest()
                existing = files.get(digest)
                if existing is None:
                    shutil.copy2(item, dest)
                    files[digest] = dest
                else:
                    dest.symlink_to(os.path.relpath(existing, dest.parent))
        if theme == 'hicolor':
            # XApp's webcam chooser requests this alias in current Cinnamon.
            camera = src/'usr/share/icons/Adwaita/scalable/devices/camera-photo-symbolic.svg'
            if not camera.exists():
                camera = next((src/'usr/share/icons/Adwaita').rglob('camera-photo-symbolic.svg'))
            dest = target/'scalable/actions/xsi-camera-photo-symbolic.svg'
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(camera, dest)
        # Cinnamon's older settings pages also request GTK stock aliases.
        if theme == 'Mint-Y':
            index = target/'index.theme'
            index.write_text(index.read_text().replace('Inherits=Adwaita,gnome,hicolor',
                                                       'Inherits=Adwaita,breeze-dark,hicolor'))
            for name, original in {'reload': 'view-refresh',
                                   'cinnamon-settings-notifications-test': 'preferences-system-notifications'}.items():
                candidate = next(iter(target.rglob(original+'.png')), None)
                if candidate:
                    alias = candidate.with_name(name+'.png')
                    if not alias.exists():
                        alias.symlink_to(os.path.relpath(candidate, alias.parent))
        alpine('gtk-update-icon-cache', '-qif', target)
    for theme in ('breeze', 'breeze-dark'):
        alpine('gtk-update-icon-cache', '-qif', root/'usr/share/icons'/theme)
