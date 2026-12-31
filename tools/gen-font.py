#!/usr/bin/env python3
"""Generate xnu-loader/src/font8x16.c from a PSF2 console font.

The loader runs out of output channels the moment ExitBootServices() succeeds:
ConOut belongs to boot services, and a board may have no serial port at all.
The on-screen progress strip (src/gopfb.c) therefore needs its own bitmap font
to say *what* stage a handoff stopped at.

Usage:
    tools/gen-font.py /usr/share/kbd/consolefonts/Cyr_a8x16.psfu.gz
"""
import gzip
import struct
import sys

FIRST, LAST = 32, 127  # printable ASCII


def load(path):
    data = open(path, "rb").read()
    if data[:2] == b"\x1f\x8b":
        data = gzip.decompress(data)
    magic, version, hdrsz, flags, length, charsz, height, width = \
        struct.unpack_from("<8I", data, 0)
    if magic != 0x864AB572:
        raise SystemExit("%s: not a PSF2 font" % path)
    if (width, height, charsz) != (8, 16, 16):
        raise SystemExit("%s: expected 8x16, got %dx%d/%d" % (path, width, height, charsz))
    return data, hdrsz, length, charsz


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    data, hdrsz, length, charsz = load(sys.argv[1])

    lines = [
        "/*",
        " * 8x16 bitmap font for the on-screen progress strip, ASCII 32..126.",
        " *",
        ' * Generated from the console font "%s" (PSF2, public' % sys.argv[1].rsplit("/", 1)[-1],
        " * bitmap font) by tools/gen-font.py, one glyph per 16 bytes, MSB of byte 0",
        " * is the top-left pixel.  Only the strip uses it (gopfb.c) - the loader has",
        " * no text output once ExitBootServices has killed ConOut, so this is the",
        " * only way to say *what* stage a serial-less board stopped at.",
        " */",
        "",
        '#include "font8x16.h"',
        "",
        "const UINT8 g_font8x16[FONT8X16_GLYPHS][FONT8X16_BYTES] = {",
    ]
    for ch in range(FIRST, LAST):
        off = hdrsz + ch * charsz
        glyph = data[off:off + 16] if ch < length else b"\x00" * 16
        label = chr(ch).replace("\\", "\\\\").replace("'", "\\'")
        lines.append("\t{ %s }, /* '%s' */" %
                     (", ".join("0x%02x" % b for b in glyph), label))
    lines.append("};")

    with open("xnu-loader/src/font8x16.c", "w") as fh:
        fh.write("\n".join(lines) + "\n")
    print("wrote xnu-loader/src/font8x16.c (%d glyphs)" % (LAST - FIRST))


if __name__ == "__main__":
    main()
