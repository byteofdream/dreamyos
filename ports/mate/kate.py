"""Stage Kate and the Qt/KF6 modules loaded at run time on Xwayland."""
from pathlib import Path
import hashlib
import os
import shutil


def stage(src, root, elf, copy, tree, link):
    for name in ('kate', 'kbuildsycoca6', 'kreadconfig6', 'kwriteconfig6'):
        elf('usr/bin/'+name)
    for name in ('kiod6', 'kioworker', 'kioexec', 'kconf_update'):
        elf('usr/lib/libexec/kf6/'+name)

    # The linker sees neither the Qt platform plugin nor Kate's editor
    # extensions. Resolve each plugin's ELF dependencies just like Kate's.
    plugins = Path('usr/lib/qt6/plugins')
    for name in ('platforms/libqxcb.so', 'platformthemes/libqgtk3.so',
                 'platforminputcontexts/libcomposeplatforminputcontextplugin.so',
                 'kf6/kwindowsystem/KF6WindowSystemX11Plugin.so',
                 'kf6/kio/kio_file.so', 'kf6/kio/kio_trash.so',
                 'kf6/parts/katepart.so', 'kf6/ktranscript.so'):
        elf(plugins/name)
    for group in ('iconengines', 'imageformats', 'kf6/ktexteditor', 'kf6/kiod'):
        modules = sorted((src/plugins/group).glob('*.so'))
        if not modules:
            raise FileNotFoundError(f'Kate requires Qt plugins in {plugins/group}')
        for plugin in modules:
            # The guest ships MATE Terminal and has no embeddable Konsole KPart.
            if plugin.name == 'katekonsoleplugin.so':
                continue
            elf(plugin.relative_to(src))
    for name in ('kateproject', 'katexmltools', 'kf6/licenses'):
        tree('usr/share/'+name)
    copy('usr/share/metainfo/org.kde.kate.appdata.xml')

    # KTextEditor and Kate plugins use KDE-specific action names. Preserve
    # both upstream fallback themes without duplicating their RCC archives.
    known = {}
    for theme in ('breeze', 'breeze-dark'):
        source = src/'usr/share/icons'/theme
        target = root/'usr/share/icons'/theme
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        for item in sorted(source.rglob('*')):
            dest = target/item.relative_to(source)
            if item.is_dir():
                dest.mkdir(parents=True, exist_ok=True)
            elif item.is_file() and item.suffix != '.rcc':
                dest.parent.mkdir(parents=True, exist_ok=True)
                content = item.read_bytes()
                digest = hashlib.sha256(content).digest()
                if digest in known:
                    dest.symlink_to(os.path.relpath(known[digest], dest.parent))
                else:
                    shutil.copy2(item, dest)
                    known[digest] = dest


    # KService uses the unprefixed XDG menu to build its application cache.
    link('etc/xdg/menus/applications.menu', 'mate-applications.menu')

    # Only the editor is integrated into the MATE application menu. The
    # KIO telnet handler and the add-on downloader have no guest backends.
    apps = root/'usr/share/applications'
    for name in ('ktelnetservice6.desktop', 'org.kde.knewstuff-dialog6.desktop'):
        (apps/name).unlink(missing_ok=True)
