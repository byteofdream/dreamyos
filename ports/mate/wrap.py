"""Install Mach-O entry points for the Alpine dynamically linked binaries."""
from pathlib import Path
import sys

root = Path(sys.argv[1])
stub = Path(sys.argv[2]).read_bytes()
marker = b'/usr/libexec/dreamy-elf/@PROGRAM@'.ljust(256, b'\0')
assert stub.count(marker) == 1
for area in ('usr/bin', 'usr/sbin', 'usr/libexec', 'usr/libexec/gvfs',
             'usr/libexec/mate-screensaver', 'usr/libexec/mate-system-monitor', 'usr/libexec/webkit2gtk-4.1',
             'usr/lib/libexec/kf6', 'usr/libexec/cinnamon', 'usr/lib/xapp', 'usr/lib/mate-panel', 'usr/lib/mate-settings-daemon'):
    for target in sorted((root/area).glob('*')):
        if target.is_symlink() or not target.is_file() or not target.stat().st_mode & 0o111:
            continue
        if target.name in ('weston', 'ash') or target.suffix == '.so':
            continue
        with target.open('rb') as f:
            if f.read(4) != b'\x7fELF':
                continue
        path = Path('usr/libexec/dreamy-elf') / target.relative_to(root)
        (root/path).parent.mkdir(parents=True, exist_ok=True)
        payload = ('/'+str(path)).encode()
        assert len(payload)<256
        target.rename(root/path)
        entry = stub
        target.write_bytes(entry.replace(marker,payload.ljust(256,b'\0')))
        target.chmod(0o755)
