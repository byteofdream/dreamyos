#!/bin/bash
# Build an x86-64 musl sysroot without modifying the unpacked upstream sources.
set -euo pipefail
port=$(cd "$(dirname "$0")" && pwd)
work=$(cd "$1" && pwd)
src=$work/musl-xnu
out=$work/musl-obj
mkdir -p "$out"
if [[ ! -d $src ]]; then cp -a "$work/musl-1.2.5" "$src"; fi
update() { cmp -s "$1" "$2" || cp "$1" "$2"; }
update "$port/syscall_arch.h" "$src/arch/x86_64/syscall_arch.h"
# The XNU ptmx port supplies the public PTY calls and ttyname_r together.
update "$port/pty.c" "$src/src/misc/pty.c"
for file in misc/openpty.c unistd/ttyname_r.c; do
    if [[ -f $src/src/$file ]]; then mv "$src/src/$file" "$src/src/$file.disabled"; fi
done
for a in __set_thread_area __unmapself syscall_cp clone; do update "$port/$a.s" "$src/src/thread/x86_64/$a.s"; done
for a in pthread_getattr_np pthread_getname_np pthread_setname_np pthread_mutexattr_setprotocol; do
    update "$port/$a.c" "$src/src/thread/$a.c"
done
if [[ -f $src/src/process/x86_64/vfork.s ]]; then
    mv "$src/src/process/x86_64/vfork.s" "$src/src/process/x86_64/vfork.s.disabled"
fi
# Regenerate edits against the pinned original, including incremental builds.
# The musl exit path walks its own robust list. A process-shared robust
# mutex would additionally require kernel cleanup on abrupt process death.
edit_thread() {
    sed "$2" "$work/musl-1.2.5/src/thread/$1.c" > "$out/$1.tmp"
    update "$out/$1.tmp" "$src/src/thread/$1.c"
}
edit_thread pthread_mutexattr_setrobust '/if (robust) {/,/^	}/c\	if (robust) { a->__attr |= 4; return 0; }'
edit_thread pthread_mutex_init '/if (a) m->_m_type/i\	if (a && (a->__attr & 132)==132) return ENOTSUP;'
edit_thread pthread_create '/if (!libc.can_do_threads) return ENOSYS;/a\	if (attrp && !c11 && attrp->_a_sched && (attrp->_a_policy || attrp->_a_prio)) return ENOTSUP;'
# XNU has no CLONE_VM|CLONE_VFORK. The original musl child logic
# still handles file actions, masks and the exec error channel after fork.
sed '/char stack\[1024+PATH_MAX\];/d; /pid = __clone(child,/,/CLONE_VM|CLONE_VFORK|SIGCHLD, \&args);/c\	pid = __syscall(SYS_fork); if (!pid) child(\&args);' \
    "$work/musl-1.2.5/src/process/posix_spawn.c" > "$out/posix_spawn.tmp"
update "$out/posix_spawn.tmp" "$src/src/process/posix_spawn.c"
python3 "$port/timezone.py" "$work/musl-1.2.5/src/time/__tz.c" "$out/timezone.tmp"
update "$out/timezone.tmp" "$src/src/time/__tz.c"
update "$port/syscall.c" "$src/src/misc/dreamy.c"
cd "$out"
if [[ ! -f config.mak ]]; then
    "$src/configure" --prefix="$work/musl" --syslibdir=/lib --enable-wrapper=gcc \
        CPPFLAGS="-I$port -I$port/../weston" > configure.log
fi
for hdr in "$port"/*.h "$port"/threads.c "$port"/resource.c "$port"/tty.c "$port"/coreutils.c "$port"/dir.c "$port"/events.c "$port"/signals.c "$port"/sysvipc.c "$port/../weston/ipc.c" "$port/../weston/display.h"; do
    if [[ $hdr -nt obj/src/misc/dreamy.lo ]]; then touch "$src/src/misc/dreamy.c"; fi
done
make -j"${JOBS:-8}" >build.log
make LDSO_PATHNAME="$work/musl/lib/ld-musl-x86_64.so.1" install-libs install-headers install-tools >install.log
# Clang's Alpine target expects the local stack protector entry point here.
gcc -std=c11 -fPIC -ffreestanding -fno-stack-protector -O2 -c "$port/ssp_nonshared.c" -o ssp_nonshared.o
ar rcs "$work/musl/lib/libssp_nonshared.a" ssp_nonshared.o
