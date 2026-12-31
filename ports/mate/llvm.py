"""Stage the native x86_64 musl C and C++ development tools."""
import shutil


def stage(work, root, elf, copy, tree, link):
    for name in ('clang-17', 'clangd'):
        elf('usr/lib/llvm17/bin/'+name, 'usr/bin/'+name)
    for name in ('clang', 'clang++', 'cc', 'c++', 'clang-cpp'):
        link('usr/bin/'+name, 'clang-17')
    tree('usr/lib/llvm17/lib/clang/17/include')
    link('usr/lib/clang/17', '../llvm17/lib/clang/17')
    # Alpine's generic lld links Scudo, which makes Linux system calls
    # directly. Its ELF driver uses the system allocator and supports -flavor.
    for name in ('ld.lld', 'ld64.lld', 'wasm-ld', 'lld-link'):
        elf('usr/bin/'+name)
    for name in ('ld', 'lld'):
        link('usr/bin/'+name, 'ld.lld')

    # Use the same libc headers and startup objects as the running system.
    musl = work/'musl'
    shutil.copytree(musl/'include', root/'usr/include', dirs_exist_ok=True)
    for name in ('Scrt1.o', 'crt1.o', 'crti.o', 'crtn.o', 'libm.a', 'libpthread.a',
                 'librt.a', 'libdl.a', 'libutil.a', 'libresolv.a', 'libcrypt.a', 'libxnet.a',
                 'libssp_nonshared.a'):
        shutil.copy2(musl/'lib'/name, root/'usr/lib'/name)
    link('usr/lib/libc.so', '../../lib/ld-musl-x86_64.so.1')
    tree('usr/include/c++')
    link('usr/lib/libstdc++.so', 'libstdc++.so.6')
    copy('usr/lib/libgcc_s.so')
    for name in ('crtbegin.o', 'crtbeginS.o', 'crtend.o', 'crtendS.o', 'libgcc.a', 'libgcc_eh.a'):
        copy('usr/lib/gcc/x86_64-alpine-linux-musl/13.2.1/'+name)
