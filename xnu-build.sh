#!/bin/bash
# Build XNU (macOS Monterey / xnu-8020.101.4) on Linux, x86_64. Extra make args pass through.
source "$(dirname "${BASH_SOURCE[0]}")/xnu-env.sh"
# Keep the in-tree VFS implementation in sync with the port sources.
mkdir -p "$XNU_SRC/bsd/procfs"
for file in procfs.h vfs.c data.c process.c; do
  cmp -s "$XNU_ROOT/ports/procfs/$file" "$XNU_SRC/bsd/procfs/$file" || \
    cp "$XNU_ROOT/ports/procfs/$file" "$XNU_SRC/bsd/procfs/$file" || exit 1
done
cd "$XNU_SRC" || exit 1
HOSTCC="/usr/bin/clang -include $XNUDEPS/hostinc/hostcompat.h -I$XNUDEPS/hostinc -Wno-unused-command-line-argument -Wno-error=implicit-function-declaration"

# Host dependencies can also be unpacked into deps/build/usr on machines
# without package installation privileges. Keep them off the target's path.
HOST_USR=$XNUDEPS/build/usr
if [[ -f $HOST_USR/include/uuid/uuid.h ]]; then
  HOSTCC+=" -idirafter $HOST_USR/include"
fi
if [[ -d $HOST_USR/share/bison ]]; then
  export BISON_PKGDATADIR=${BISON_PKGDATADIR:-$HOST_USR/share/bison}
fi
if [[ -x $XNUDEPS/host/bin/gm4 ]]; then
  export M4=${M4:-$XNUDEPS/host/bin/gm4}
fi
exec make \
  SDKROOT=macosx ARCH_CONFIGS=X86_64 MACHINE_CONFIGS=NONE KERNEL_CONFIGS=DEVELOPMENT \
  BUILD_WERROR=0 BUILD_LTO=0 DO_CTFMERGE=0 \
  HOST_CC="$HOSTCC" HOST_FLEX=flex HOST_BISON=bison HOST_GM4="${M4:-m4}" \
  CC=xnu-clang CXX=xnu-clang++ LOGCOLORS=n \
  "$@"
