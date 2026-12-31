#!/usr/bin/env python3
"""Exercise xnu-clean.sh in disposable repositories, leaving the real tree alone."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[1]/'xnu-clean.sh'
HOST_TOOLS = '''as bison codesign_allocate csh ctf_insert dsymutil flex gm4
install_name_tool ld ld64 libtool lipo mig migcom nm nmedit otool strip tcsh unifdef'''.split()


class CleanTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='dreamyos-clean-')
        self.addCleanup(self.temporary.cleanup)
        self.base = Path(self.temporary.name)
        self.root = self.base/'checkout with spaces'
        self.root.mkdir()
        self.script = self.root/'xnu-clean.sh'
        shutil.copy2(SCRIPT, self.script)
        self.script.chmod(0o755)
        self.kept = [
            'deps/setup.sh', 'deps/gen-iig-stubs.py',
            'deps/patches/0001-linux.patch', 'deps/hostinc/hostcompat.h',
            'deps/iig-impl/OSObject.iig.cpp', 'xnu-build.sh', 'xnu-boot.sh',
            'xnu-env.sh', 'README.md', '.gitignore', '.git/config',
            'docs/maintenance.md', 'tools/utility.py',
            'ports/cinnamon/build.sh', 'ports/mate/packages.sha256',
            'ports/mate/artwork/wallpaper.png',
            'xnu-loader/src/main.c', 'xnu-loader/CMakeLists.txt',
            'xnu-loader/LICENSE', 'xnu-loader/LICENSE.DreamyByte-Labs',
            'xnu-loader/.git/config', 'xnu-loader/default.nix',
            'xnu-loader/flake.lock', 'xnu-loader/CMakeUserPresets.json',
            'notes/keep.txt', '.stratum/settings.json',
        ]
        self.kept += ['deps/host/bin/'+name for name in
                      ('xcrun', 'xnu-clang', 'xnu-clang++', 'iig', 'codesign',
                       'install', 'plutil', 'sw_vers', 'custom-source-script')]
        for path in self.kept:
            self.write(path, 'source '+path+'\n')
        self.generated = [
            'BUILD/boot/esp.img', 'BUILD/host/usr/bin/tool',
            'BUILD/graphics/cache/package.apk', 'xnu-src/.git/config',
            'xnu-src/local-edit.c', 'deps/toolchain/bin/ld',
            'deps/llvm14/bin/clang', 'deps/sdk/include/header.h',
            'deps/src/tool/source.c', 'deps/build/log.txt',
            'deps/iOSToolchain.tar.xz', 'deps/clang14.tar.xz',
            'deps/MacOSX12.3.sdk.tar.xz', 'deps/future-download.tar.xz',
            'deps/host/share/man/man1/mig.1', 'deps/host/lib/example.a',
            'deps/host/include/generated.h', 'deps/host/libexec/tool',
            'deps/__pycache__/generator.pyc',
            'ports/src/downloaded/source.c', 'ports/build/out/program',
            'ports/cinnamon/__pycache__/stage.pyc', 'tools/utility.pyo',
            'xnu-loader/build/xnu-loader.efi',
            'xnu-loader/cmake-build-debug/CMakeCache.txt',
            'xnu-loader/CMakeFiles/objects.o', 'xnu-loader/CMakeCache.txt',
            'xnu-loader/cmake_install.cmake', 'xnu-loader/Makefile',
            'xnu-loader/compile_commands.json', 'xnu-loader/esp/BOOTX64.EFI',
            'xnu-loader/OVMF_VARS.fd', 'xnu-loader/boot.img',
            'xnu-loader/volume.ext4', 'xnu-loader/xnu-loader.efi',
            'xnu-loader/xnu-loader.so',
        ] + ['deps/host/bin/'+name for name in HOST_TOOLS]
        for path in self.generated:
            self.write(path, 'generated '+path+'\n')

    def write(self, relative, content):
        path = self.root/relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)

    def run_clean(self, *arguments, **variables):
        return subprocess.run([str(self.script), *arguments], cwd=self.base,
                              env=dict(os.environ, **variables), text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    def snapshot(self):
        result = {}
        for path in self.root.rglob('*'):
            name = str(path.relative_to(self.root))
            if path.is_symlink():
                result[name] = ('link', os.readlink(path))
            elif path.is_file():
                result[name] = ('file', path.read_bytes())
            else:
                result[name] = ('directory',)
        return result

    def test_removes_generated_files_and_preserves_sources(self):
        result = self.run_clean()
        self.assertEqual(result.returncode, 0, result.stderr)
        for relative in self.generated:
            self.assertFalse((self.root/relative).exists(), relative)
        for relative in self.kept:
            self.assertEqual((self.root/relative).read_text(), 'source '+relative+'\n')
        self.assertTrue(self.script.exists())

    def test_dry_run_changes_nothing(self):
        before = self.snapshot()
        result = self.run_clean('--dry-run')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('Would remove BUILD', result.stdout)
        self.assertIn('deps/llvm14', result.stdout)
        self.assertIn('nothing deleted', result.stdout)
        self.assertEqual(before, self.snapshot())

    def test_short_dry_run(self):
        before = self.snapshot()
        self.assertEqual(self.run_clean('-n').returncode, 0)
        self.assertEqual(before, self.snapshot())

    def test_help_changes_nothing(self):
        before = self.snapshot()
        result = self.run_clean('--help')
        self.assertEqual(result.returncode, 0)
        self.assertIn('Local edits', result.stdout)
        self.assertEqual(before, self.snapshot())

    def test_unknown_option_changes_nothing(self):
        before = self.snapshot()
        self.assertEqual(self.run_clean('--unknown').returncode, 2)
        self.assertEqual(before, self.snapshot())

    def test_missing_checkout_marker_changes_nothing(self):
        (self.root/'deps/setup.sh').unlink()
        before = self.snapshot()
        self.assertNotEqual(self.run_clean().returncode, 0)
        self.assertEqual(before, self.snapshot())

    def test_repeated_cleanup_is_harmless(self):
        self.assertEqual(self.run_clean().returncode, 0)
        before = self.snapshot()
        result = self.run_clean()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('removed 0 paths', result.stdout)
        self.assertEqual(before, self.snapshot())

    def test_target_symlinks_only_unlink_the_link(self):
        outside = self.base/'external data'
        outside.mkdir()
        marker = outside/'keep.txt'
        marker.write_text('outside')
        for relative in ('BUILD', 'deps/llvm14'):
            target = self.root/relative
            shutil.rmtree(target)
            target.symlink_to(outside, target_is_directory=True)
        (self.root/'xnu-loader/result').symlink_to(outside, target_is_directory=True)
        (self.root/'xnu-loader/result-debug').symlink_to(self.base/'missing')
        self.assertEqual(self.run_clean().returncode, 0)
        self.assertEqual(marker.read_text(), 'outside')
        for relative in ('BUILD', 'deps/llvm14', 'xnu-loader/result', 'xnu-loader/result-debug'):
            self.assertFalse((self.root/relative).is_symlink(), relative)

    def test_symlinked_parent_refused_before_any_deletion(self):
        moved = self.base/'external deps'
        (self.root/'deps').rename(moved)
        (self.root/'deps').symlink_to(moved, target_is_directory=True)
        before = self.snapshot()
        result = self.run_clean()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('symlinked parent', result.stderr)
        self.assertTrue((self.root/'BUILD/boot/esp.img').exists())
        self.assertTrue((moved/'llvm14/bin/clang').exists())
        self.assertEqual(before, self.snapshot())

    def test_symlinked_host_bin_refused_before_any_deletion(self):
        moved = self.base/'external bin'
        (self.root/'deps/host/bin').rename(moved)
        (self.root/'deps/host/bin').symlink_to(moved, target_is_directory=True)
        result = self.run_clean()
        self.assertNotEqual(result.returncode, 0)
        self.assertTrue((moved/'migcom').exists())
        self.assertTrue((self.root/'BUILD/boot/esp.img').exists())

    def test_nested_symlinks_are_not_followed(self):
        outside = self.base/'external cache'
        outside.mkdir()
        marker = outside/'keep.txt'
        marker.write_text('outside')
        (self.root/'BUILD/cache-link').symlink_to(outside, target_is_directory=True)
        (self.root/'ports/external-source').symlink_to(outside, target_is_directory=True)
        self.assertEqual(self.run_clean().returncode, 0)
        self.assertEqual(marker.read_text(), 'outside')
        self.assertTrue((self.root/'ports/external-source').is_symlink())

    def test_external_environment_locations_are_preserved(self):
        outside = self.base/'custom-output'
        outside.mkdir()
        marker = outside/'keep.txt'
        marker.write_text('custom')
        result = self.run_clean(XNU_SRC=str(outside), XNUBOOT_WORK=str(outside),
                                XNUBOOT_GRAPHICS=str(outside), XNUDEPS=str(outside))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(marker.read_text(), 'custom')

    def test_custom_locations_inside_build_are_removed(self):
        output = self.root/'BUILD/custom-output'
        self.write('BUILD/custom-output/file', 'generated')
        result = self.run_clean(XNUBOOT_WORK=str(output), XNUBOOT_GRAPHICS=str(output))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(output.exists())


if __name__ == '__main__':
    unittest.main(verbosity=2)
