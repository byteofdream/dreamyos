#!/usr/bin/env python3
"""Install the ELF dependency closure, dynamic modules and XKB data into XFS."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

work = Path(sys.argv[1]).resolve()
root = Path(sys.argv[2]).resolve()
sysroot = work / 'sysroot'
for name in ('dev', 'proc', 'sbin', 'lib', 'usr/bin', 'usr/lib', 'etc', 'root', 'tmp', 'run/user/0'):
    (root/name).mkdir(parents=True, exist_ok=True)
(root/'tmp').chmod(0o1777)
(root/'run/user/0').chmod(0o700)
(root/'etc/motd').write_text('Welcome to dreamyOS\n')
(root/'README.xfs').write_text('dreamyOS XNU root\n')
(root/'etc/os-release').write_text('NAME=dreamyOS\nID=dreamyos\nPRETTY_NAME="dreamyOS on XNU"\n')
shutil.copy2(work/'musl/lib/libc.so', root/'lib/ld-musl-x86_64.so.1')
shutil.copytree(sysroot/'usr/share/X11/xkb', root/'usr/share/X11/xkb', symlinks=True, dirs_exist_ok=True)

installed = {'libc.so','libc.musl-x86_64.so.1','ld-musl-x86_64.so.1'}
search = [sysroot/p for p in ('usr/lib', 'lib','usr/lib/weston')]

def install(src, destination):
    target = root/destination
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, target)
    info = subprocess.check_output(['readelf', '-d', src], env=dict(os.environ, LC_ALL='C'), text=True)
    for name in re.findall(r'\(NEEDED\).*?\[(.*?)\]', info):
        if name in installed:
            continue
        installed.add(name)
        if '/' in name:
            raise ValueError('invalid library name ' + name)
        dep = next((directory/name for directory in search if (directory/name).is_file()), None)
        if not dep:
            raise FileNotFoundError(f'{name} needed by {src}')
        install(dep, 'usr/lib/'+name)

for path in ('usr/bin/weston', 'usr/lib/libweston-12/headless-backend.so',
             'usr/lib/libweston-12/gl-renderer.so', 'usr/lib/weston/kiosk-shell.so',
             'usr/lib/libEGL.so.1','usr/lib/libGLESv2.so.2'):
    install(sysroot/path, path)
install(sysroot/'usr/lib/xorg/modules/dri/swrast_dri.so', 'usr/lib/dri/swrast_dri.so')
install(sysroot/'usr/lib/libwayland-client.so.0', 'usr/lib/libwayland-client.so.0')
install(work/'dreamy.so', 'usr/lib/weston/dreamy.so')
shutil.copytree(work/'dyld-root', root, dirs_exist_ok=True)
licenses = root/'usr/share/licenses'
licenses.mkdir(parents=True, exist_ok=True)
shutil.copy2(work/'musl-1.2.5/COPYRIGHT', licenses/'musl')
