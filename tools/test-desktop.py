#!/usr/bin/env python3
"""Boot dreamyOS under TCG and verify composition and USB input on the VGA scanout."""
import argparse
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import tempfile
import time

from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parents[1]
WORK = (ROOT / os.environ.get('XNUBOOT_WORK', 'BUILD/desktop-test')).resolve()
SERIAL = WORK / 'serial.log'
LOG = WORK / 'desktop-test.log'


def monitor(vm, command):
    vm.stdin.write((command + '\n').encode())
    vm.stdin.flush()


def check(vm):
    if vm.poll() is not None:
        raise RuntimeError(f'boot process exited with status {vm.returncode}')
    log = SERIAL.read_text(errors='replace') if SERIAL.exists() else ''
    failure = re.search(r'panic\(cpu |dreamyOS: (?:Weston wait|Weston startup|Weston first frame'
                        r'|retrying Weston|desktop wait|serial console echo ready)'
                        r'|mate-test: failed|Error relocating |The program .+ received an X Window System error'
                        r'|qt\.qpa\.plugin: Could not find|Traceback \(most recent call last\)'
                        r'|GFileInfo created without standard::(?:sort-order|symlink-target)', log)
    if failure:
        raise RuntimeError(log[failure.start():].splitlines()[0])
    return log


def wait_for_weston(vm, timeout):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        log = check(vm)
        frame = re.search(r'dreamyOS: Weston presenting (\d+)x(\d+) via llvmpipe on XNU', log)
        if frame:
            if ('dreamyOS: mount /proc status 0' not in log
                    or 'procfs-test: PASS' not in log
                    or 'procfs-test: wait status 0' not in log):
                raise RuntimeError('kernel procfs integration test failed')
            print('PASS  kernel procfs live CPU, memory, process data and file ABI', flush=True)
            if ('dyld-test: dreamyOS Mach-O + musl OK' not in log
                    or 'dyld-test: dlopen Mach-O + ELF OK' not in log
                    or 'dyld-test: wait status 0' not in log):
                raise RuntimeError('Mach-O dynamic linker self-test failed')
            print('PASS  Mach-O dynamic linker and dylib constructors', flush=True)
            if ('musl-test: IPC, events, signals, execve and directories OK' not in log
                    or 'musl-test: wait status 0' not in log):
                raise RuntimeError('musl XNU integration test failed')
            print('PASS  musl IPC, events, signals, execve and directories', flush=True)
            if ('threads-test: pthreads, mutex, condvars, keys and errno TLS OK' not in log
                    or 'threads-test: wait status 0' not in log):
                raise RuntimeError('musl pthread test failed')
            print('PASS  pthread creation, synchronization and TLS', flush=True)
            if ('pty-test: forkpty, controlling terminal and shell OK' not in log
                    or 'pty-test: wait status 0' not in log
                    or 'GNU Coreutils writable /tmp passed' not in log
                    or 'shell-test: wait status 0' not in log):
                raise RuntimeError('PTY or GNU Coreutils self-test failed')
            print('PASS  PTY, shell, GNU Coreutils and writable /tmp', flush=True)
            if 'GL vendor: Mesa' not in log or 'GL renderer: llvmpipe' not in log:
                raise RuntimeError('Mesa llvmpipe was not reported by Weston')
            print(frame[0], flush=True)
            return tuple(map(int, frame.groups()))
        time.sleep(.5)
    raise RuntimeError('timed out waiting for Weston to present a frame')


def screendump(vm, path):
    # HMP creates the file before the last scanline is available.
    path.unlink(missing_ok=True)
    monitor(vm, 'screendump ' + json.dumps(os.path.relpath(path, ROOT), ensure_ascii=False))
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        time.sleep(.05)
        try:
            with Image.open(path) as image:
                return image.convert('RGB')
        except OSError:
            check(vm)
    raise RuntimeError('QEMU did not write a complete screendump')


def type_text(vm, text):
    keys = {' ': 'spc', '/': 'slash', '\n': 'ret'}
    for char in text:
        monitor(vm, f'sendkey {keys.get(char, char)} 100')
        time.sleep(.23)


def type_line(vm, line):
    type_text(vm, line + '\n')


def exercise(vm, path, size, timeout):
    width, height = size
    x, y = width // 2, height // 2
    with Image.open(ROOT / 'ports/mate/artwork/dreamyos-night-3840x2160.png') as source:
        # Match MATE's centered zoom fit, including non-16:9 scanouts.
        scale = max(width / source.width, height / source.height)
        scaled = source.convert('RGB').resize(
            (round(source.width * scale), round(source.height * scale)), Image.Resampling.LANCZOS)
        left, top = (scaled.width - width) // 2, (scaled.height - height) // 2
        wallpaper = scaled.crop((left, top, left + width, top + height))

    def wait_for(label, ready, seconds=30):
        deadline = time.monotonic() + seconds
        while True:
            log = check(vm)
            image = screendump(vm, path)
            if image.size == size and ready(image, log):
                print(f'PASS  {label}', flush=True)
                return image
            if time.monotonic() >= deadline:
                image.save(WORK / 'desktop-failure.png')
                raise RuntimeError(f'timed out waiting for {label}')
            time.sleep(.6)

    def desktop(image, log):
        # Check the dreamyOS wallpaper away from icons and
        # windows, both dark panels, and MATE Terminal's dark canvas.
        probes = [(x, height // 10, wallpaper.getpixel((x, height // 10))),
                  (x, 9 * height // 10, wallpaper.getpixel((x, 9 * height // 10))),
                  (x, 8, (16, 24, 42)), (x, height - 8, (16, 24, 42)),
                  (x + 60, y + 30, (11, 19, 35))]
        return ('mate: Xwayland ready' in log and 'mate: started mate-session' in log
                and 'rectangular framebuffer updates enabled' in log
                and 'mate-test: Caja, Home, Desktop, Computer and Trash OK' in log
                and 'mate-test: dark theme defaults OK' in log
                and image.crop((width - 130, 4, width - 8, 22)).convert('L').getextrema()[1] > 180
                and image.crop((35, 48, 140, 105)).convert('L').getextrema()[1] > 180
                and all(f"Successfully activated service 'org.mate.panel.applet.{name}Factory'" in log
                        for name in ('ClockApplet', 'NotificationAreaApplet', 'Wncklet'))
                and all(max(abs(a - b) for a, b in zip(image.getpixel((u, v)), color)) < 22
                        for u, v, color in probes))

    home = wait_for('MATE panels, dreamyOS Night and dark terminal over Xwayland', desktop, timeout)
    print('PASS  Caja directory handler and GVfs locations', flush=True)
    log = check(vm)
    for result in ('Clang, LLD and direct C/C++ execution OK',
                   'pylsp completion OK', 'clangd completion OK'):
        if 'mate-test: ' + result not in log:
            raise RuntimeError(f'missing test result for {result}')
        print(f'PASS  {result}', flush=True)
    active = re.search(r'dreamyOS: active CPUs (\d+)', log)
    workers = re.search(r'dreamyOS: llvmpipe workers (\d+)', log)
    if (not active or not workers or not 1 <= int(workers[1]) <= min(8, int(active[1]))
            or f'dreamy-perf: {active[1]} CPUs online, LP_NUM_THREADS={workers[1]}' not in log):
        raise RuntimeError('inconsistent CPU count or llvmpipe settings in MATE')
    print(f'PASS  {active[1]} CPUs online, {workers[1]} llvmpipe workers configured', flush=True)
    home.save(WORK / 'terminal.png')
    # Focus the terminal. This click alone used to draw the boot log on the
    # left of the screen even if the terminal was already focused.
    monitor(vm, 'mouse_button 1')
    time.sleep(.65)
    monitor(vm, 'mouse_button 0')
    time.sleep(1)
    type_line(vm, 'seq 14')

    def output_visible(image, log):
        # GNU seq prints a left-aligned column of numbers on blank rows.
        box = (x - 327, y - 85, x - 298, y + 128)
        pixels = image.crop(box).convert('L')
        return sum(pixels.histogram()[160:]) > 100

    sent = wait_for('USB keyboard, MATE Terminal and GNU seq', output_visible)
    area = (width // 10, 48, width // 4, height - 48)
    if ImageChops.difference(home.crop(area), sent.crop(area)).getbbox():
        sent.save(WORK / 'desktop-failure.png')
        raise RuntimeError('focus click changed the wallpaper behind the terminal')

    # The fourth row of device icons is below the last entry in /. Check
    # its labels and the item count in the status bar below the terminal.
    status = (x - 240, y + 264, x - 10, y + 287)

    def devices_visible(image, log):
        bar = image.crop(status).convert('L').histogram()
        labels = image.crop((x - 222, y + 133, x + 370, y + 201)).convert('L').histogram()
        return (sum(bar[:120]) > 3000 and sum(bar[180:]) > 200
                and sum(labels[:120]) > 25000 and sum(labels[180:]) > 200)

    type_line(vm, 'gio open /dev')
    devices = wait_for('Caja renders /dev without per-entry GIO errors', devices_visible, 60)
    devices.save(WORK / 'dev.png')
    monitor(vm, 'sendkey ctrl-w 120')
    wait_for('Caja closes and returns to the terminal',
             lambda image, log: image.crop(status).convert('L').getextrema()[1] < 190
             and output_visible(image, log))

    def kate_visible(image, log):
        # Kate initially uses 60% of the desktop, then can restore its
        # 640x480 session geometry. Check the gutter and first line in both.
        for left, top in ((width // 5, height // 5), (x - 320, y - 250)):
            line = image.crop((left + 75, top + 123, left + 175, top + 164))
            if (8 < min(image.getpixel((left + 34, y))) < 90
                    and sum(line.convert('L').histogram()[150:]) > 65):
                return True
        return False

    def server_prompt(image, log):
        # The first launch of each server requires consent. Locate the red
        # No icon and the adjacent green Yes icon in Kate's centered dialog.
        def icons(left, channel):
            box = image.crop((x + left, y + 20, x + left + 90, y + 80))
            return sum(a > b + 30 for a, b in zip(box.getchannel(channel).tobytes(),
                                                   box.getchannel('B').tobytes()))
        return icons(40, 'R') > 30 and icons(125, 'G') > 15

    type_line(vm, 'mkdir /tmp/home/katetest')
    for ext in ('txt', 'py', 'c', 'cpp'):
        if ext in ('py', 'c'):
            wait_for(f'Kate asks to start the .{ext} language server',
                     lambda image, log: f'mate-test: Kate opening {ext}' in log
                     and server_prompt(image, log), 90)
            monitor(vm, 'sendkey ret 120')
        wait_for(f'Kate opens the existing .{ext} file',
                 lambda image, log: f'mate-test: Kate opening {ext}' in log
                 and not server_prompt(image, log) and kate_visible(image, log), 90)
        monitor(vm, 'sendkey ctrl-a 120')
        time.sleep(.3)
        # Typing a word triggers KTextEditor's JavaScript engine. Keep the
        # window open through the delayed completion and a second edit.
        for text, expected in [('saved', 'saved'), ('return', 'savedreturn')]:
            type_text(vm, text)
            time.sleep(1)
            monitor(vm, 'sendkey ctrl-s 120')
            time.sleep(.3)
            saved = wait_for(f'Kate saves {expected!r} in .{ext} with independent readback',
                             lambda image, log: f'mate-test: Kate {ext} readback [{expected}] OK' in log
                             and kate_visible(image, log), 60)
        saved.save(WORK / ('kate.png' if ext == 'txt' else f'kate-{ext}.png'))
        monitor(vm, 'sendkey ctrl-q 120')
        wait_for(f'Kate closes .{ext} cleanly',
                 lambda image, log: f'mate-test: Kate {ext} exited cleanly' in log, 60)
    wait_for('Kate returns to the terminal',
             lambda image, log: not kate_visible(image, log) and output_visible(image, log))
    type_line(vm, 'exit')
    monitor(vm, f'mouse_move {width // 4} {height // 5}')
    wait_for('terminal exits and exposes the wallpaper',
             lambda image, log: all(
                 max(abs(a - b) for a, b in zip(image.getpixel((u, y)), wallpaper.getpixel((u, y)))) < 12
                 for u in (x - 60, x, x + 60)))
    time.sleep(1)
    base = screendump(vm, path)
    base.save(WORK / 'dreamyOS.png')
    # Each press must still reach the serial log. A previous xHCI fallback
    # redrew changed character cells from the whole boot history on the GOP.
    # Compare every pixel except the panels, including while the button is down.
    area = (0, 40, width, height - 40)
    reference = base.crop(area)
    marker = 'xhci: mouse button 0x01 at '
    initial = check(vm).count(marker)
    for click in range(1, 9):
        monitor(vm, 'mouse_button 1')
        deadline = time.monotonic() + 5
        while check(vm).count(marker) < initial + click:
            if time.monotonic() >= deadline:
                raise RuntimeError(f'USB click {click} missing from serial log')
            time.sleep(.05)
        for pressed in (True, False):
            if not pressed:
                monitor(vm, 'mouse_button 0')
            time.sleep(.15)
            frame = screendump(vm, path)
            changed = ImageChops.difference(reference, frame.crop(area)).getbbox()
            if changed:
                frame.save(WORK / 'desktop-failure.png')
                raise RuntimeError(f'click {click} changed desktop pixels in {changed}')
    print('PASS  8 clicks logged on serial, no desktop pixel changes in 16 captures', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--timeout', type=int, default=300, help='boot timeout in seconds')
    parser.add_argument('--no-loader', action='store_true', help='reuse the existing EFI loader')
    args = parser.parse_args()
    WORK.mkdir(parents=True, exist_ok=True)
    SERIAL.unlink(missing_ok=True)
    (WORK / 'desktop-failure.png').unlink(missing_ok=True)
    env = dict(os.environ, XNUBOOT_WORK=str(WORK), XNUBOOT_ACCEL='tcg', XNUBOOT_DISPLAY='none',
               XNUBOOT_MONITOR='stdio', XNUBOOT_SERIAL='file', XNUBOOT_USB_KBD='1',
               XNUBOOT_USB_MOUSE='1', XNUBOOT_USB_HUB='0')
    cmd = [ROOT / 'xnu-boot.sh', '--test-runtime']
    if args.no_loader:
        cmd.append('--no-loader')
    with LOG.open('wb') as log, tempfile.TemporaryDirectory(dir=WORK) as tmp:
        vm = subprocess.Popen(cmd, cwd=ROOT, env=env, start_new_session=True,
                              stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT)
        try:
            size = wait_for_weston(vm, args.timeout)
            exercise(vm, Path(tmp) / 'screen.ppm', size, args.timeout)
        finally:
            if vm.poll() is None:
                try:
                    monitor(vm, 'quit')
                    vm.wait(timeout=3)
                except (BrokenPipeError, subprocess.TimeoutExpired):
                    os.killpg(vm.pid, signal.SIGKILL)
                    vm.wait()
    print(f'Screenshot saved to {WORK / "dreamyOS.png"}')


if __name__ == '__main__':
    try:
        main()
    except (OSError, RuntimeError) as error:
        sys.exit(f'FAIL  {error}\nSee {SERIAL} and {LOG}')
