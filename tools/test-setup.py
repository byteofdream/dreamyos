#!/usr/bin/env python3
"""Test cached stage 1 setup in disposable checkouts without network access."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest


SETUP = Path(__file__).resolve().parents[1]/'deps/setup.sh'


class SetupTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='dreamyos-setup-')
        self.addCleanup(self.temporary.cleanup)
        self.base = Path(self.temporary.name)
        self.root = self.base/'checkout with spaces'
        self.write('deps/setup.sh', SETUP.read_text(), executable=True)
        for relative in ('deps/toolchain/linux/iphone/bin/ld',
                         'deps/llvm14/bin/clang', 'deps/host/bin/migcom',
                         'deps/host/bin/unifdef'):
            self.write(relative, '#!/bin/sh\nexit 0\n', executable=True)
        (self.root/'deps/sdk/MacOSX12.3.sdk/usr/include').mkdir(parents=True)
        sources = ('bootstrap_cmds', 'unifdef', 'tcsh',
                   'AvailabilityVersions', 'libdispatch')
        first = self.root/'deps/src'/sources[0]
        first.mkdir(parents=True)
        subprocess.run(['git', 'init', '-q', str(first)], check=True)
        subprocess.run(['git', '-C', str(first), '-c', 'user.name=Setup tests',
                        '-c', 'user.email=setup@example.invalid',
                        '-c', 'commit.gpgsign=false',
                        'commit', '--allow-empty', '-qm', 'fixture'], check=True)
        for name in sources[1:]:
            shutil.copytree(first/'.git', self.root/'deps/src'/name/'.git')
        self.write('deps/src/AvailabilityVersions/availability.pl', '# fixture\n')
        self.write('deps/src/libdispatch/os/firehose_buffer_private.h', '/* fixture */\n')
        self.write('deps/src/libdispatch/src/firehose/firehose_types.defs', '// fixture\n')
        self.write('deps/src/tcsh/configure', '''#!/bin/sh
printf '%s\n' "$LIBS" > "$SETUP_TEST_CONFIG_LIBS"
if [ "$SETUP_TEST_FAILURE" = configure ]; then
    echo 'configure fixture failure' >&2
    exit 42
fi
if [ "$SETUP_TEST_FAILURE" = make ]; then
    printf 'all:\n\techo make fixture failure >&2\n\texit 43\n' > Makefile
else
    printf 'all:\n\tcp /bin/true tcsh\n' > Makefile
fi
''')
        self.compiler = self.base/'probe-cc'
        self.compiler.write_text('''#!/bin/sh
cat >/dev/null
for argument in "$@"; do
    printf '%s\n' "$argument" >> "$SETUP_TEST_PROBES"
    if [ "$argument" = "$SETUP_TEST_ACCEPT_LIB" ]; then
        exit 0
    fi
done
echo 'probe fixture rejection' >&2
exit 1
''')
        self.compiler.chmod(0o755)
        self.config_libs = self.base/'config-libs'
        self.probes = self.base/'probes'

    def write(self, relative, content, executable=False):
        path = self.root/relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
        if executable:
            path.chmod(0o755)

    def run_setup(self, library='-l:libtinfo.so.6', **variables):
        environment = dict(os.environ, CC=str(self.compiler), CPPFLAGS='',
                           CFLAGS='', LDFLAGS='', LIBS='', JOBS='2',
                           SETUP_TEST_CONFIG_LIBS=str(self.config_libs),
                           SETUP_TEST_PROBES=str(self.probes),
                           SETUP_TEST_ACCEPT_LIB=library, SETUP_TEST_FAILURE='')
        environment.update(variables)
        return subprocess.run([str(self.root/'deps/setup.sh'), '--stage1'],
                              cwd=self.base, env=environment, text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    def test_standard_development_library(self):
        result = self.run_setup('-ltinfo')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.config_libs.read_text().strip(), '-ltinfo')
        self.assertNotIn('-l:libtinfo.so.6', self.probes.read_text())

    def test_runtime_libraries_without_development_files(self):
        result = self.run_setup()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.config_libs.read_text().strip(), '-l:libtinfo.so.6')
        self.assertTrue((self.root/'deps/host/bin/tcsh').is_file())
        self.assertEqual(os.readlink(self.root/'deps/host/bin/csh'), 'tcsh')

    def test_alternative_ncurses_runtime(self):
        result = self.run_setup('-l:libncursesw.so.6')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.config_libs.read_text().strip(), '-l:libncursesw.so.6')

    def test_older_runtime(self):
        result = self.run_setup('-l:libtinfo.so.5')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.config_libs.read_text().strip(), '-l:libtinfo.so.5')

    def test_user_library_flags_are_preserved(self):
        result = self.run_setup('-lcustomterm', LIBS='-lcustomterm')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.config_libs.read_text().strip(), '-lcustomterm')

    def test_compiler_and_linker_flags_reach_probe(self):
        result = self.run_setup(CPPFLAGS='-DSETUP_TEST', CFLAGS='-O1 -g',
                                LDFLAGS='-L/fixture')
        self.assertEqual(result.returncode, 0, result.stderr)
        arguments = self.probes.read_text().splitlines()
        for flag in ('-DSETUP_TEST', '-O1', '-g', '-L/fixture'):
            self.assertIn(flag, arguments)

    def test_missing_library_has_actionable_error_and_log(self):
        result = self.run_setup('missing')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Install ncurses-devel', result.stderr)
        self.assertIn(str(self.root/'deps/build/tcsh.log'), result.stderr)
        self.assertFalse((self.root/'deps/host/bin/tcsh').exists())
        self.assertFalse(self.config_libs.exists())

    def test_configure_failure_is_visible_and_saved(self):
        result = self.run_setup(SETUP_TEST_FAILURE='configure')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('configure fixture failure', result.stderr)
        self.assertIn('configure fixture failure',
                      (self.root/'deps/build/tcsh.log').read_text())
        self.assertFalse((self.root/'deps/host/bin/tcsh').exists())

    def test_make_failure_is_visible_and_saved(self):
        result = self.run_setup(SETUP_TEST_FAILURE='make')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('make fixture failure', result.stderr)
        self.assertFalse((self.root/'deps/host/bin/tcsh').exists())

    def test_mig_failure_is_visible_and_saved(self):
        (self.root/'deps/host/bin/migcom').unlink()
        result = self.run_setup()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('configure.ac', result.stderr)
        self.assertIn('mig failed to build', result.stderr)
        self.assertIn('configure.ac', (self.root/'deps/build/mig.log').read_text())

    def test_repeated_setup_skips_installed_tools(self):
        first = self.run_setup()
        self.assertEqual(first.returncode, 0, first.stderr)
        self.probes.unlink()
        second = self.run_setup('missing', SETUP_TEST_FAILURE='configure')
        self.assertEqual(second.returncode, 0, second.stderr)
        self.assertFalse(self.probes.exists())
        self.assertIn('stage 1 done', second.stdout)


class HostUuidTests(unittest.TestCase):
    def test_uuid_generation_without_system_uuid_headers_or_library(self):
        source = '''#include <uuid/uuid.h>
#include <string.h>
int main(void) {
    uuid_t previous = {0}, current;
    _Static_assert(sizeof(uuid_t) == 16, "UUID size");
    for (int i = 0; i < 256; ++i) {
        uuid_generate(current);
        if ((current[6] & 0xf0) != 0x40) return 1;
        if ((current[8] & 0xc0) != 0x80) return 2;
        if (memcmp(current, previous, sizeof(current)) == 0) return 3;
        memcpy(previous, current, sizeof(current));
    }
    return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix='dreamyos-uuid-') as temporary:
            binary = str(Path(temporary)/'uuid-test')
            result = subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra',
                                     '-Werror', '-I'+str(SETUP.parent/'hostinc'),
                                     '-x', 'c', '-', '-o', binary],
                                    input=source, text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            subprocess.run([binary], check=True)


if __name__ == '__main__':
    unittest.main(verbosity=2)
