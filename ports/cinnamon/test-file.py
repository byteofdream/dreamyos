#!/usr/bin/python3
"""Exercise the installed file CLI and its default compiled magic database."""
from pathlib import Path
import gzip
import subprocess
import tempfile


def identify(*arguments, data=None):
    return subprocess.check_output(['/usr/bin/file', *map(str, arguments)],
                                   input=data, env={'LC_ALL': 'C', 'PATH': '/bin:/usr/bin'},
                                   text=True).strip()


with tempfile.TemporaryDirectory(prefix='file-test-') as directory:
    root = Path(directory)
    text = root/'text'
    text.write_text('dreamyOS file identification\n', encoding='ascii')
    utf8 = root/'utf8'
    utf8.write_text('dreamyOS привет\n', encoding='utf-8')
    empty = root/'empty'
    empty.touch()
    script = root/'script'
    script.write_text('#!/bin/sh\necho dreamyOS\n')
    compressed = root/'compressed'
    compressed.write_bytes(gzip.compress(text.read_bytes()))
    link = root/'link'
    link.symlink_to(text.name)
    cases = [
        (text, 'ASCII text'), (utf8, 'Unicode text'), (empty, 'empty'),
        (script, 'shell script'), (compressed, 'gzip compressed data'),
        (root, 'directory'), (link, 'symbolic link'),
        ('/usr/share/backgrounds/dreamyos/dreamyos-night.png', 'PNG image data'),
        ('/usr/bin/file', 'Mach-O 64-bit x86_64'),
        ('/usr/libexec/dreamy-elf/usr/bin/file', 'ELF 64-bit LSB'),
        ('/usr/lib/libmagic.so.1', 'ELF 64-bit LSB'),
    ]
    for path, expected in cases:
        actual = identify('-b', path)
        assert expected in actual, (str(path), expected, actual)
    assert identify('-bL', link) == identify('-b', text)
    assert identify('-b', '--mime-type', text) == 'text/plain'
    assert identify('-b', '--mime-encoding', utf8) == 'utf-8'
    assert identify('-b', '--mime-type', '/usr/share/backgrounds/dreamyos/dreamyos-night.png') == 'image/png'
    assert identify('-b', '-', data='dreamyOS from standard input\n') == 'ASCII text'
    missing = subprocess.run(['/usr/bin/file', '-E', '-b', str(root/'missing')],
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    assert missing.returncode != 0, missing.stdout
    version = identify('--version')
    assert 'file-5.45' in version, version
    print('file-test: ELF, Mach-O, PNG, text, UTF-8, shell, gzip, links, MIME, stdin and errors PASS', flush=True)
