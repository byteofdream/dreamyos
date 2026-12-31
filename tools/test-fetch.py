#!/usr/bin/env python3
"""Test desktop downloads using local APK fixtures and real checksum checks."""
from pathlib import Path
import hashlib
import io
import os
import shutil
import subprocess
import tarfile
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[1]


class FetchTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='dreamyos-fetch-')
        self.addCleanup(self.temporary.cleanup)
        self.base = Path(self.temporary.name)
        self.repo = self.base/'checkout with spaces'
        self.work = self.base/'build with spaces'
        self.work.mkdir()
        self.remote = self.base/'remote'
        self.remote.mkdir()
        self.bin = self.base/'bin'
        self.bin.mkdir()
        self.downloads = self.base/'downloads'
        self.environment = dict(os.environ, PATH=str(self.bin)+':'+os.environ['PATH'],
                                FETCH_TEST_REMOTE=str(self.remote),
                                FETCH_TEST_LOG=str(self.downloads))
        for relative in ('ports/cinnamon/fetch.sh', 'ports/mate/fetch.sh',
                         'ports/mate/fetch-headers.sh'):
            self.write(self.repo/relative, (REPO/relative).read_bytes(), 0o755)
        self.write(self.repo/'ports/weston/fetch.sh', b'#!/bin/sh\nexit 0\n', 0o755)
        self.write(self.repo/'ports/weston/packages.sha256', b'fixture base\n')
        self.write(self.work/'sysroot/usr/share/base.txt', b'base sysroot\n')
        common = {f'usr/bin/{name}': b'#!/bin/sh\nexit 0\n' for name in
                  ('Xwayland', 'mate-panel', 'pluma', 'mate-control-center',
                   'kate', 'clangd', 'pylsp', 'dbus-daemon')}
        common['usr/libexec/mate-settings-daemon'] = b'#!/bin/sh\nexit 0\n'
        self.locks = {
            'ports/mate/packages.sha256': ('community/shared-1.apk', common),
            'ports/mate/llvm.sha256': ('main/llvm-1.apk', {'usr/share/llvm': b'llvm'}),
            'ports/mate/pylsp.sha256': ('community/pylsp-1.apk', {'usr/share/pylsp': b'pylsp'}),
            'ports/cinnamon/packages.sha256': ('community/cinnamon-1.apk',
                                              {'usr/bin/cinnamon': b'#!/bin/sh\nexit 0\n'}),
            'ports/cinnamon/kitty.sha256': ('community/kitty-1.apk',
                                           {'usr/bin/kitty': b'#!/bin/sh\nexit 0\n'}),
            'ports/mate/headers.sha256': ('main/headers-1.apk', {
                'usr/include/glib-2.0/gio/gio.h': b'/* fixture */',
                'usr/include/libgtop-2.0/glibtop.h': b'/* fixture */',
                'usr/include/qt6/QtGui/QIcon': b'/* fixture */'}),
        }
        for lock, (package, files) in self.locks.items():
            archive = self.remote/Path(package).name
            with tarfile.open(archive, 'w:gz') as output:
                for name, data in files.items():
                    entry = tarfile.TarInfo(name)
                    entry.size = len(data)
                    entry.mode = 0o755 if '/bin/' in name else 0o644
                    output.addfile(entry, io.BytesIO(data))
            digest = hashlib.sha256(archive.read_bytes()).hexdigest()
            self.write(self.repo/lock, f'{digest}  {package}\n'.encode())
        curl = '''from pathlib import Path
import os
import shutil
import sys
arguments = iter(sys.argv[1:])
destination = None
url = None
for argument in arguments:
    if argument in ('--output', '-o'):
        destination = Path(next(arguments))
    elif argument.startswith('https://'):
        url = argument
    if destination is not None and url is not None:
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(Path(os.environ['FETCH_TEST_REMOTE'])/url.rsplit('/', 1)[-1], destination)
        with open(os.environ['FETCH_TEST_LOG'], 'a') as output:
            output.write(url+'\\n')
        destination = None
        url = None
'''
        self.write(self.bin/'curl', ('#!'+shutil.which('python3')+'\n'+curl).encode(), 0o755)

    @staticmethod
    def write(path, content, mode=0o644):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)
        path.chmod(mode)

    def run_fetch(self, script='ports/cinnamon/fetch.sh'):
        return subprocess.run([str(self.repo/script), str(self.work)],
                              cwd=self.base, env=self.environment, text=True,
                              capture_output=True)

    def assert_success(self, result):
        self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
        self.assertNotIn('FAILED', result.stdout+result.stderr)
        self.assertNotIn('WARNING', result.stdout+result.stderr)

    def cached(self, lock):
        package = self.locks[lock][0]
        if lock.endswith('headers.sha256'):
            prefix = 'mate/header-cache'
        elif lock.endswith('kitty.sha256'):
            prefix = 'cinnamon/kitty-cache'
        elif '/cinnamon/' in lock:
            prefix = 'cinnamon/cache'
        else:
            prefix = 'mate/cache'
        return self.work/prefix/package

    def test_empty_cache_downloads_without_false_errors(self):
        result = self.run_fetch()
        self.assert_success(result)
        self.assertIn('Preparing Cinnamon', result.stdout)
        self.assertIn('Preparing Kitty', result.stdout)
        self.assertNotIn('Downloading Xwayland, MATE', result.stdout)
        self.assertEqual(len(self.downloads.read_text().splitlines()), 5)
        for path in ('usr/bin/cinnamon', 'usr/bin/kitty', 'usr/bin/kate'):
            self.assertTrue((self.work/'cinnamon/sysroot'/path).is_file())

    def test_partial_cache_downloads_only_missing_packages(self):
        lock = 'ports/cinnamon/packages.sha256'
        self.write(self.cached(lock), (self.remote/Path(self.locks[lock][0]).name).read_bytes())
        self.assert_success(self.run_fetch())
        urls = self.downloads.read_text()
        self.assertNotIn('/cinnamon-1.apk', urls)
        self.assertEqual(len(urls.splitlines()), 4)

    def test_corrupt_cache_is_replaced_without_false_errors(self):
        for lock in self.locks:
            if not lock.endswith('headers.sha256'):
                self.write(self.cached(lock), b'broken cache')
        self.assert_success(self.run_fetch())
        for lock in self.locks:
            if not lock.endswith('headers.sha256'):
                self.assertEqual(self.cached(lock).read_bytes(),
                                 (self.remote/Path(self.locks[lock][0]).name).read_bytes())

    def test_repeated_fetch_uses_completed_sysroots(self):
        self.assert_success(self.run_fetch())
        self.downloads.unlink()
        result = self.run_fetch()
        self.assert_success(result)
        self.assertEqual(result.stdout, '')
        self.assertFalse(self.downloads.exists())

    def test_cinnamon_bad_download_fails_checksum(self):
        self.write(self.remote/'cinnamon-1.apk', b'bad download')
        result = self.run_fetch()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('FAILED', result.stdout+result.stderr)
        self.assertFalse(self.cached('ports/cinnamon/packages.sha256').exists())
        self.assertFalse((self.work/'cinnamon/.stamp').exists())

    def test_kitty_bad_download_fails_checksum(self):
        self.write(self.remote/'kitty-1.apk', b'bad download')
        result = self.run_fetch()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('FAILED', result.stdout+result.stderr)
        self.assertFalse(self.cached('ports/cinnamon/kitty.sha256').exists())
        self.assertFalse((self.work/'cinnamon/.stamp').exists())

    def test_shared_bad_download_fails_checksum(self):
        self.write(self.remote/'shared-1.apk', b'bad download')
        result = self.run_fetch()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('FAILED', result.stdout+result.stderr)
        self.assertFalse((self.work/'mate/.stamp').exists())

    def test_empty_header_cache_downloads_without_false_errors(self):
        self.assert_success(self.run_fetch('ports/mate/fetch-headers.sh'))
        self.assertTrue((self.work/'mate/headers/usr/include/qt6/QtGui/QIcon').is_file())

    def test_corrupt_header_cache_is_replaced(self):
        lock = 'ports/mate/headers.sha256'
        self.write(self.cached(lock), b'broken cache')
        self.assert_success(self.run_fetch('ports/mate/fetch-headers.sh'))
        self.assertEqual(self.cached(lock).read_bytes(), (self.remote/'headers-1.apk').read_bytes())

    def test_bad_header_download_fails_checksum(self):
        self.write(self.remote/'headers-1.apk', b'bad download')
        result = self.run_fetch('ports/mate/fetch-headers.sh')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('FAILED', result.stdout+result.stderr)
        self.assertFalse((self.work/'mate/headers/.stamp').exists())


if __name__ == '__main__':
    unittest.main(verbosity=2)
