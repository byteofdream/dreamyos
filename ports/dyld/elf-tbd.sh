#!/bin/bash
# Publish C symbols from a guest ELF library to Mach-O's link editor.
set -euo pipefail
if [[ $# != 2 || $2 != /* || $2 == *[!a-zA-Z0-9_+./-]* ]]; then
    echo "usage: $0 ELF_FILE /absolute/guest/install-name" >&2
    exit 2
fi
export LC_ALL=C
nm -D --defined-only -- "$1" | awk -v path="$2" '
    function emit(name) {
        if (count++) printf ",\n               "
        printf "%s", name
    }
    BEGIN {
        print "--- !tapi-tbd-v3"
        print "archs: [ x86_64 ]"
        print "platform: macosx"
        print "install-name: " path
        print "exports:"
        print "  - archs: [ x86_64 ]"
        printf "    symbols: [ "
        if (path == "/usr/lib/libmusl.dylib") {
            emit("dyld_stub_binder")
            emit("__tlv_bootstrap")
        }
    }
    $3 ~ /^[a-zA-Z_][a-zA-Z_0-9]*$/ { emit("_" $3) }
    END {
        if (!count) exit 1
        print " ]\n..."
    }
'
