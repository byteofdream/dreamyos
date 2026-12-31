#!/bin/bash
# ============================================================================
#  Build XNU (macOS Monterey, xnu-8020.101.4) natively on Linux x86_64.
#
#  XNU is not meant to be built on Linux. It needs, from Apple's world:
#    * a Mach-O cross toolchain (ld64/as/otool/strip/...)   -> theos Linux toolchain
#    * the macOS SDK for the target release                 -> MacOSX12.3.sdk
#    * mig, unifdef and csh (the config system is a csh script)
#    * an "xcrun" and a "clang" that speak Darwin
#  This script puts all of that under deps/, clones the XNU source at the exact
#  release and applies deps/patches/ to it.  When it finishes, a kernel build is
#  one command away:  ./xnu-build.sh -j"$(nproc)"
#
#  Usage:  deps/setup.sh          # everything (idempotent)
#          deps/setup.sh --stage1 # only the toolchain/SDK/host tools
#          deps/setup.sh --tree   # only clone XNU + apply deps/patches/
#          deps/setup.sh --stage2 # only libfirehose_kernel.a (after exporthdrs)
# ============================================================================
set -e -o pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
D=$ROOT/deps
S=$D/src
HB=$D/host/bin
SDK=$D/sdk/MacOSX12.3.sdk
JOBS=${JOBS:-$(nproc)}

# The XNU release being built, and where it comes from.
XNUREPO=https://github.com/apple-oss-distributions/xnu
XNUTAG=xnu-8020.101.4

log() { echo "setup: $*"; }
die() { echo "setup: $*" >&2; exit 1; }

# tools used while building this script's own components (no host/bin on PATH
# there: host/bin/ld is ld64 and must not be picked up by the glibc linker)
CLEAN_PATH=/usr/local/sbin:/usr/local/bin:/usr/bin:/bin

build_log() { # build_log NAME COMMAND [ARGS...]
	local name=$1 output=$D/build/$1.log
	shift
	if "$@" >"$output" 2>&1; then
		return 0
	fi
	tail -n 40 "$output" >&2
	die "$name failed to build (see $output)"
}

build_mig() {
	( cd "$S/bootstrap_cmds" && autoreconf --install && sh ./configure --prefix="$D/host" && make -j"$JOBS" && make install )
}

build_tcsh() {
	local lib found=0
	# tcsh declares the termcap API itself. On Linux a runtime SONAME is
	# sufficient when ncurses-devel's unversioned linker files are absent.
	# Probe the native linker, including user flags, before selecting a library.
	for lib in '' -ltermlib -ltinfo -ltermcap -lcurses -lncurses -lncursesw \
	           -l:libtinfo.so.6 -l:libncursesw.so.6 -l:libncurses.so.6 \
	           -l:libtinfo.so.5 -l:libncursesw.so.5 -l:libncurses.so.5; do
		# CC and the flag variables follow configure's shell-word convention.
		if printf '%s\n' 'extern int tgetent(char *, const char *);' \
		        'int main(void) { return tgetent(0, "dumb"); }' | \
		   ${CC:-cc} ${CPPFLAGS:-} ${CFLAGS:-} -x c - -x none ${LDFLAGS:-} \
		       -o "$D/build/tcsh-termcap-test" $lib ${LIBS:-}; then
			found=1
			break
		fi
	done
	rm -f "$D/build/tcsh-termcap-test"
	if [ "$found" -ne 1 ]; then
		echo 'No usable termcap library found. Install ncurses-devel (Fedora) or libncurses-dev (Debian/Ubuntu).' >&2
		return 1
	fi
	log "tcsh termcap library: ${lib:-provided by the compiler or LIBS}"
	( cd "$S/tcsh" && LIBS="$lib ${LIBS:-}" sh ./configure --prefix="$D/host" && make -j"$JOBS" && cp tcsh "$HB/tcsh" )
}

fetch() { # fetch DIR URL COMMIT
	[ -d "$1" ] && git -C "$1" rev-parse -q --verify HEAD >/dev/null 2>&1 && return 0
	log "fetching $1"
	rm -rf "$1"; git init -q "$1"
	git -C "$1" remote add origin "$2"
	git -C "$1" fetch -q --depth 1 origin "$3" || die "cannot fetch $3"
	git -C "$1" -c advice.detachedHead=false checkout -q FETCH_HEAD
}

stage1() {
	mkdir -p "$HB" "$S" "$D/sdk" "$D/hostinc" "$D/build" "$SDK/usr/local/lib/kernel" \
	         "$SDK/usr/local/include/kernel/os" "$SDK/usr/local/libexec" "$D/sdk/Platforms/MacOSX.platform"

	# ---- 1. cctools (Mach-O binutils) from the theos Linux toolchain -------------
	if [ ! -x "$D/toolchain/linux/iphone/bin/ld" ]; then
		log "fetching the theos Linux toolchain (cctools + LLVM)"
		curl -sL --fail --retry 3 -o "$D/iOSToolchain.tar.xz" \
			https://github.com/L1ghtmann/llvm-project/releases/latest/download/iOSToolchain-x86_64.tar.xz
		mkdir -p "$D/toolchain"; tar -xJf "$D/iOSToolchain.tar.xz" -C "$D/toolchain"
	fi

	# ---- 2. a clang of the right vintage ----------------------------------------
	# XNU 8020 is from 2021 (Apple clang 13). Modern clang rejects code Apple's
	# accepted (e.g. arrays of over-aligned typedefs in bsd/sys/uio_internal.h).
	if [ ! -x "$D/llvm14/bin/clang" ]; then
		log "fetching clang 14 (the closest to Apple clang 13)"
		curl -sL --fail --retry 3 -o "$D/clang14.tar.xz" \
			'https://github.com/llvm/llvm-project/releases/download/llvmorg-14.0.6/clang%2Bllvm-14.0.6-x86_64-linux-gnu-rhel-8.4.tar.xz'
		mkdir -p "$D/llvm14"; tar -xJf "$D/clang14.tar.xz" -C "$D/llvm14" --strip-components=1
	fi

	# ---- 3. the macOS SDK -------------------------------------------------------
	if [ ! -d "$SDK/usr/include" ]; then
		log "fetching MacOSX12.3.sdk (Xcode 13.3 = macOS Monterey)"
		curl -sL --fail --retry 3 -o "$D/MacOSX12.3.sdk.tar.xz" \
			https://github.com/joseluisq/macosx-sdks/releases/download/12.3/MacOSX12.3.sdk.tar.xz
		tar -xJf "$D/MacOSX12.3.sdk.tar.xz" -C "$D/sdk"
	fi

	# ---- 4. sources of the missing host tools -----------------------------------
	export PATH=$CLEAN_PATH
	fetch "$S/bootstrap_cmds" https://github.com/markmentovai/bootstrap_cmds.git \
		f337e600741638896fb6056ce87c6479f74b89a3     # mig, ported to glibc
	fetch "$S/unifdef"        https://github.com/fanf2/unifdef.git     08d12cd3059fe072929ea001ad9833f5487fd355
	fetch "$S/tcsh"           https://github.com/tcsh-org/tcsh.git     b7db07931546178c4cb2542b5fc850c483628ed5
	fetch "$S/AvailabilityVersions" https://github.com/apple-oss-distributions/AvailabilityVersions.git \
		5d9baee345b3bc72b26c71adc65f94f2d5e9ced2
	fetch "$S/libdispatch"    https://github.com/apple-oss-distributions/libdispatch.git \
		a641558f447659d90ad002ef0ee6f0212273fbfc     # the firehose (os_log) buffer

	# ---- 5. build them ----------------------------------------------------------
	if [ ! -x "$HB/migcom" ]; then
		log "building mig"
		build_log mig build_mig
	fi
	if [ ! -x "$HB/unifdef" ]; then
		log "building unifdef"
		[ -f "$S/unifdef/version.h" ] || printf '"@(#) $Version: unifdef-2.12 $\\n"\n' > "$S/unifdef/version.h"
		cc -std=gnu11 -O2 -w -o "$HB/unifdef" "$S/unifdef/unifdef.c"
	fi
	if [ ! -x "$HB/tcsh" ]; then
		log "building tcsh (XNU's SETUP/config/doconf is a csh script)"
		build_log tcsh build_tcsh
	fi

	# ---- 6. small shims that make the tree believe it is on macOS ---------------
	#       xcrun, xnu-clang, iig, codesign, plutil, sw_vers, install, and links
	#       to the cctools, live in deps/host/bin/ (checked in, not generated).
	for t in ld nm otool strip lipo libtool nmedit ctf_insert codesign_allocate install_name_tool dsymutil as; do
		[ -x "$D/toolchain/linux/iphone/bin/$t" ] && ln -sf "$D/toolchain/linux/iphone/bin/$t" "$HB/$t"
	done
	ln -sf ld "$HB/ld64"; ln -sf tcsh "$HB/csh"
	command -v m4 >/dev/null && ln -sf "$(command -v m4)" "$HB/gm4"

	# ---- 7. the SDK overlay ------------------------------------------------------
	#       things Apple's internal SDK has and the public one lacks
	cp "$S/AvailabilityVersions/availability.pl" "$SDK/usr/local/libexec/availability.pl"
	{ "$HB/unifdef" -DOS_FIREHOSE_SPI=1 -DKERNEL=1 "$S/libdispatch/os/firehose_buffer_private.h" || [ $? -eq 1 ]; } \
		> "$SDK/usr/local/include/kernel/os/firehose_buffer_private.h"
	cp "$S/libdispatch/src/firehose/firehose_types.defs" "$SDK/usr/local/include/kernel/os/firehose_types.defs"
	# The kernel's DriverKit headers are generated by Apple's closed "iig" from the
	# .iig files.  The SDK ships the result twice: DriverKit.framework (userspace
	# flavour: the classes are defined there) and Kernel.framework/Headers/DriverKit
	# (kernel flavour: it defers to <libkern/c++/OSObject.h>).  deps/host/bin/iig
	# hands out the kernel one.  Only <DriverKit/IOLib.h> is missing from both, but
	# OSBoundedPtr.h/OSAllocation.h expect the kernel's IOMalloc/IOFree, so it comes
	# from the tree.  (Everything else under <DriverKit/...> is either generated by
	# iig into EXPORT_HDRS/iokit or resolved through the SDK frameworks.)
	OK=$SDK/usr/local/include/kernel/DriverKit
	rm -rf "$OK"; mkdir -p "$OK"
	ln -sf "$ROOT/xnu-src/iokit/IOKit/IOLib.h" "$OK/IOLib.h"
	log "stage 1 done"
}

tree() {
	# XNU at the exact release, with deps/patches/ applied.  fetch() is a no-op
	# once the tree exists; the patch step is a no-op once a patch is applied.
	fetch "$ROOT/xnu-src" "$XNUREPO" "$XNUTAG"
	# Later changes can edit files added by an earlier patch. Check the
	# applied prefix as one stream so git reverses dependent hunks in memory.
	local patches=("$D"/patches/*.patch) applied p
	for ((applied=${#patches[@]}; applied>0; applied--)); do
		if cat "${patches[@]:0:applied}" | git -C "$ROOT/xnu-src" apply --reverse --check - >/dev/null 2>&1; then
			log "$applied XNU patches already applied"
			break
		fi
	done
	for p in "${patches[@]:applied}"; do
		if git -C "$ROOT/xnu-src" apply --reverse --check "$p" >/dev/null 2>&1; then
			log "xnu patch already applied: $(basename "$p")"
		elif git -C "$ROOT/xnu-src" apply --check "$p" >/dev/null 2>&1; then
			git -C "$ROOT/xnu-src" apply "$p" || die "cannot apply $(basename "$p")"
			log "xnu patch applied: $(basename "$p")"
		else
			die "xnu patch does not apply (tree modified?): $(basename "$p")"
		fi
	done
	log "xnu tree ready at $(git -C "$ROOT/xnu-src" rev-parse --short HEAD)"
}

exporthdrs() {
	# XNU generates EXPORT_HDRS/ as a build target; libfirehose_kernel.a is compiled
	# against those headers, so it has to run before stage 2.
	log "generating EXPORT_HDRS (xnu-build.sh exporthdrs)"
	"$ROOT/xnu-build.sh" exporthdrs >"$D/build/exporthdrs.log" 2>&1 || {
		tail -n 20 "$D/build/exporthdrs.log" >&2
		die "exporthdrs failed (see $D/build/exporthdrs.log)"
	}
}

stage2() {
	# libfirehose_kernel.a: open source, but not part of XNU (Apple links it from
	# its internal SDK). Compiled against the kernel headers, so exporthdrs first.
	[ -d "$ROOT/xnu-src/makedefs" ] || die "no kernel tree in $ROOT/xnu-src"
	[ -f "$SDK/usr/local/lib/kernel/libfirehose_kernel.a" ] && { log "stage 2: nothing to do"; return 0; }
	local E=$ROOT/xnu-src/BUILD/obj/EXPORT_HDRS X=$ROOT/xnu-src
	[ -d "$E/osfmk" ] || die "run '$ROOT/xnu-build.sh exporthdrs' first"
	log "building libfirehose_kernel.a"
	mkdir -p "$D/build/firehose"
	XNU_SDK_VERSION=12.3 XNU_CLANG=$D/llvm14/bin/clang "$HB/xnu-clang" -arch x86_64 -c -Os -mkernel -nostdinc -fno-builtin \
		-DKERNEL=1 -DKERNEL_PRIVATE=1 -DXNU_KERNEL_PRIVATE=0 -DPRIVATE=1 -D__DARWIN_64_BIT_INO_T=1 \
		-DDISPATCH_USE_DTRACE=0 -DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1 \
		-DOS_ATOMIC_CONFIG_STARVATION_FREE_ONLY=0 -DOS_FIREHOSE_SPI=1 \
		-I"$S/libdispatch" -I"$S/libdispatch/src" -I"$S/libdispatch/src/firehose" \
		-I"$E/san" -I"$E" -I"$E/osfmk" -I"$E/bsd" -I"$E/libkern" -I"$E/pexpert" -I"$E/iokit" -I"$E/security" \
		-I"$X/libkern/firehose" -I"$E/libkern/os" -I"$X/EXTERNAL_HEADERS" \
		-I"$SDK/usr/local/include/kernel" \
		-o "$D/build/firehose/firehose_buffer.o" "$S/libdispatch/src/firehose/firehose_buffer.c"
	"$HB/libtool" -static -o "$SDK/usr/local/lib/kernel/libfirehose_kernel.a" "$D/build/firehose/firehose_buffer.o"
	log "stage 2 done"
}

case "${1:-}" in
--stage1) stage1 ;;
--tree)   tree ;;
--stage2) stage2 ;;
"") stage1
	tree
	[ -d "$ROOT/xnu-src/BUILD/obj/EXPORT_HDRS/osfmk" ] || exporthdrs
	stage2 ;;
*) sed -n '2,18p' "$HERE/setup.sh"; exit 1 ;;
esac
