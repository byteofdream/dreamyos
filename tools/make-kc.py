#!/usr/bin/env python3
"""Convert a standalone XNU kernel Mach-O into a minimal fileset kernel
collection (KC) that a UEFI booter can hand to XNU.

Why this exists
---------------
On x86_64, `xnu-build.sh` produces `kernel.development`, a bare `MH_EXECUTE`
Mach-O.  That is not what macOS actually boots: the booter loads a *kernel
collection*, a `MH_FILESET` Mach-O whose load commands carry one
`LC_FILESET_ENTRY` per component (the kernel itself plus every prelinked kext).

XNU notices the difference:

    PE_get_primary_kc_format()  ->  MH_FILESET ? KCFormatFileset : KCFormatDynamic

and `kalloc_type_view_parse()` (osfmk/kern/kalloc.c) panics for
`KCFormatDynamic`:

    kalloc_type_view_parse: couldn't parse kalloc_type_view structs
    for kc_format = 2

So a bare kernel cannot boot; it has to be wrapped in a fileset container.
Apple's `kcgen`/`kmutil` do this on macOS only, which is why this tool exists.

What it does
------------
It wraps the kernel *in place*: the existing `LC_SEGMENT_64` commands keep
describing the same segments, `filetype` becomes `MH_FILESET`, the
`MH_DYLIB_IN_CACHE` flag is set (XNU's `kernel_mach_header_is_fileset()` and
xnu-loader both key off it), and a single `LC_FILESET_ENTRY` is appended that
points back at the kernel's own Mach-O header.  Nothing moves: the new command
is written into the alignment padding that already sits between the end of the
load commands and the first section's file data.

The result is a collection with exactly one entry, the kernel, which is all a
build without prelinked kexts can have.
"""

import argparse
import struct
import sys

MH_MAGIC_64 = 0xFEEDFACF
MH_EXECUTE = 0x2
MH_FILESET = 0xC
MH_DYLIB_IN_CACHE = 0x80000000

LC_SEGMENT_64 = 0x19
LC_FILESET_ENTRY = 0x35 | 0x80000000  # LC_REQ_DYLD

MACH_HEADER_64 = struct.Struct("<IiiIIIII")
SEGMENT_COMMAND_64 = struct.Struct("<II16sQQQQiiII")
SECTION_64 = struct.Struct("<16s16sQQIIIIIIII")
LOAD_COMMAND = struct.Struct("<II")
FILESET_ENTRY_COMMAND = struct.Struct("<IIQQII")  # + entry_id string


def align(value, alignment):
    return (value + alignment - 1) & ~(alignment - 1)


def parse(data):
    """Return (header fields, list of (cmd, cmdsize, file_offset))."""
    if len(data) < MACH_HEADER_64.size:
        raise SystemExit("file is too small to be a Mach-O")

    (magic, cputype, cpusubtype, filetype, ncmds,
     sizeofcmds, flags, reserved) = MACH_HEADER_64.unpack_from(data, 0)

    if magic != MH_MAGIC_64:
        raise SystemExit("not a 64-bit Mach-O (magic 0x%08x)" % magic)

    commands = []
    offset = MACH_HEADER_64.size
    for index in range(ncmds):
        cmd, cmdsize = LOAD_COMMAND.unpack_from(data, offset)
        if cmdsize < LOAD_COMMAND.size:
            raise SystemExit("load command %d has an impossible size" % index)
        commands.append((cmd, cmdsize, offset))
        offset += cmdsize

    if offset != MACH_HEADER_64.size + sizeofcmds:
        raise SystemExit(
            "sizeofcmds (%d) does not match the sum of the load commands (%d)"
            % (sizeofcmds, offset - MACH_HEADER_64.size))

    header = {
        "cputype": cputype,
        "cpusubtype": cpusubtype,
        "filetype": filetype,
        "ncmds": ncmds,
        "sizeofcmds": sizeofcmds,
        "flags": flags,
        "reserved": reserved,
    }
    return header, commands, offset


def kernel_base_vmaddr(data, commands):
    """vmaddr of the Mach-O header: the first segment command's vmaddr.

    ld64 lays the header at the start of `__TEXT`, and XNU's
    i386_slide_and_rebase_image() asserts that the first load command is an
    LC_SEGMENT_64 whose vmaddr *is* the header address.
    """
    if not commands or commands[0][0] != LC_SEGMENT_64:
        raise SystemExit("the first load command is not LC_SEGMENT_64")

    # <II16sQQQQiiII>: cmd, cmdsize, segname, vmaddr, ...
    vmaddr = SEGMENT_COMMAND_64.unpack_from(data, commands[0][2])[3]
    return vmaddr


def first_content_offset(data, commands):
    """Lowest file offset actually occupied by section content."""
    lowest = None
    for cmd, _cmdsize, offset in commands:
        if cmd != LC_SEGMENT_64:
            continue
        fields = SEGMENT_COMMAND_64.unpack_from(data, offset)
        nsects = fields[9]
        section_offset = offset + SEGMENT_COMMAND_64.size
        for _ in range(nsects):
            section = SECTION_64.unpack_from(data, section_offset)
            size = section[3]
            file_offset = section[4]
            if size != 0 and (lowest is None or file_offset < lowest):
                lowest = file_offset
            section_offset += SECTION_64.size
    return lowest


def build_fileset_entry(entry_id, vmaddr, fileoff):
    name = entry_id.encode("ascii") + b"\x00"
    cmdsize = align(FILESET_ENTRY_COMMAND.size + len(name), 8)
    command = FILESET_ENTRY_COMMAND.pack(
        LC_FILESET_ENTRY,   # cmd
        cmdsize,            # cmdsize (includes the entry_id string)
        vmaddr,             # vmaddr of the embedded Mach-O header
        fileoff,            # file offset of the embedded Mach-O header
        FILESET_ENTRY_COMMAND.size,  # entry_id: string offset from this command
        0,                  # reserved
    )
    return command + name + b"\x00" * (cmdsize - FILESET_ENTRY_COMMAND.size - len(name))


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("input", help="kernel Mach-O (MH_EXECUTE)")
    parser.add_argument("output", help="fileset kernel collection to write")
    parser.add_argument("--entry-id", default="com.apple.kernel",
                        help="fileset entry id (default: com.apple.kernel)")
    args = parser.parse_args()

    with open(args.input, "rb") as source:
        data = bytearray(source.read())

    header, commands, commands_end = parse(data)

    if header["filetype"] == MH_FILESET:
        raise SystemExit("input is already a fileset kernel collection")
    if header["filetype"] != MH_EXECUTE:
        raise SystemExit("input is not MH_EXECUTE (filetype %d)" % header["filetype"])

    vmaddr = kernel_base_vmaddr(data, commands)
    entry = build_fileset_entry(args.entry_id, vmaddr, 0)

    content = first_content_offset(data, commands)
    if content is None:
        raise SystemExit("no segment carries file content")
    if commands_end + len(entry) > content:
        raise SystemExit(
            "no room for LC_FILESET_ENTRY: load commands end at %#x, "
            "the first section starts at %#x" % (commands_end, content))

    data[commands_end:commands_end + len(entry)] = entry

    MACH_HEADER_64.pack_into(
        data, 0,
        MH_MAGIC_64,
        header["cputype"],
        header["cpusubtype"],
        MH_FILESET,
        header["ncmds"] + 1,
        header["sizeofcmds"] + len(entry),
        header["flags"] | MH_DYLIB_IN_CACHE,
        header["reserved"],
    )

    with open(args.output, "wb") as target:
        target.write(data)

    print("%s -> %s" % (args.input, args.output))
    print("  filetype    MH_EXECUTE -> MH_FILESET")
    print("  flags       %#x -> %#x (MH_DYLIB_IN_CACHE)" % (
        header["flags"], header["flags"] | MH_DYLIB_IN_CACHE))
    print("  ncmds       %d -> %d" % (header["ncmds"], header["ncmds"] + 1))
    print("  appended    LC_FILESET_ENTRY \"%s\" vmaddr=%#x fileoff=0 (%d bytes)"
          % (args.entry_id, vmaddr, len(entry)))


if __name__ == "__main__":
    sys.exit(main())
