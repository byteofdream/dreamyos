#!/usr/bin/env python3
# Copyright (c) 2026 The prismxnu authors.
#
# mkxfs.py - build an XNU File System ("xfs") image.
#
# The on-disk format is the one implemented by xnu-src/bsd/xfs/xfs.h: an
# XFS-inspired, big-endian layout with a CRC32c-protected superblock, one
# allocation group header pair (AGF free-space index, AGI inode index), a
# free-space btree leaf, an inode btree, 256-byte inodes with extent-based
# data forks, and shortform/block-format directories.
#
#   mkxfs.py [-l LABEL] [-s SIZE_MB] [--init PATH] IMAGE [SRCDIR]
#
# With no SRCDIR a small bring-up root is synthesised.  --init installs PATH as
# the synthesised root's /sbin/launchd (mode 0755), which is how the dreamyOS
# bring-up init (tools/init.c) gets to be pid 1.

import os
import stat
import struct
import sys
import time

BLOCK = 4096
SECTOR = 512
INODE_SIZE = 256
INOPB = BLOCK // INODE_SIZE          # 16
INOPBLOG = 4
MIN_AGBLOCKS = 1024                  # 4 MiB, the original volume geometry
INODE_START = 6                      # first agblock of the inode area
INOBT_LEAF_CAPACITY = (BLOCK - 20) // 16
INOBT_ROOT_CAPACITY = (BLOCK - 20) // 8

SB_MAGIC = 0x58465342                # 'XFSB'
AGF_MAGIC = 0x58414746               # 'XAGF'
AGI_MAGIC = 0x58414749               # 'XAGI'
BNOBT_MAGIC = 0x41425442             # 'ABTB'
INOBT_MAGIC = 0x49414254             # 'IABT'
DINODE_MAGIC = 0x494E5546            # 'INUF'
SF_MAGIC = 0x58444933                # 'XDI3'
DBLOCK_MAGIC = 0x58444233            # 'XDB3'

FMT_LOCAL = 1
FMT_EXTENTS = 2

FT_REG = 1
FT_DIR = 2
FT_LNK = 7

S_IFDIR = 0o040000
S_IFREG = 0o100000
S_IFLNK = 0o120000

INODE_CORE = 56                      # sizeof(struct xfs_dinode) up to di_data
SF_HDR = 8                           # sizeof(struct xfs_dir2_sf_hdr)
SF_ENT = 12                          # sizeof(struct xfs_dir2_sf_entry) core
DB_HDR = 8                           # sizeof(struct xfs_dir2_data_hdr)
DB_ENT = 12                          # sizeof(struct xfs_dir2_data_entry) core

CRC_POLY = 0x82F63B78


def crc_entry(value):
    for _ in range(8):
        value = (value >> 1) ^ (CRC_POLY & -(value & 1))
    return value


CRC_TABLE = tuple(crc_entry(i) for i in range(256))


def crc32c(data, crc=0):
    crc = (~crc) & 0xFFFFFFFF
    for b in data:
        crc = CRC_TABLE[(crc ^ b) & 0xFF] ^ (crc >> 8)
    return (~crc) & 0xFFFFFFFF


def enc_extent(startblock, startoff, blockcount):
    """Pack an extent the way struct xfs_bmbt_rec + the XFS_BMBT_* macros do."""
    assert startblock < (1 << 55)
    assert blockcount < (1 << 21)
    l1 = ((startoff & 0x7FFFFFFFFFF) << 21) | (blockcount & 0x1FFFFF)
    l0 = (startblock << 9) | ((startoff >> 43) & 0x1FF)
    return struct.pack(">QQ", l0 & 0xFFFFFFFFFFFFFFFF, l1 & 0xFFFFFFFFFFFFFFFF)


def dec_extent(buf):
    l0, l1 = struct.unpack(">QQ", buf)
    return (l0 >> 9,
            ((l0 & 0x1FF) << 43) | (l1 >> 21),
            l1 & 0x1FFFFF)


class Node:
    __slots__ = ("name", "kind", "mode", "data", "source", "children", "ino",
                 "size", "extents", "local", "parent_ino", "local_data",
                 "blocks_data")

    def __init__(self, name, kind):
        self.name = name
        self.kind = kind          # 'dir' | 'file' | 'link'
        self.mode = 0o755 if kind == 'dir' else 0o644
        self.data = b""
        self.source = None
        self.children = []
        self.ino = 0
        self.size = 0
        self.extents = []         # [(startblock, startoff, blockcount)]
        self.local = False


def build_tree(root, init_path=None):
    if root is None:
        r = Node("/", "dir")
        dev = Node("dev", "dir")
        sbin = Node("sbin", "dir")
        etc = Node("etc", "dir")
        launchd = Node("launchd", "file")
        if init_path is not None:
            with open(init_path, "rb") as f:
                launchd.data = f.read()
            launchd.mode = 0o755
        else:
            launchd.data = (
                b"#!/xfs\n"
                b"This is the dreamyOS bring-up root.\n"
                b"This image has no init. Pass --init PATH to install one.\n")
        motd = Node("motd", "file")
        motd.data = b"Welcome to dreamyOS.\n"
        readme = Node("README.xfs", "file")
        readme.data = (
            b"mkxfs.py built this image.  Its superblock says 'XFSB', every\n"
            b"metadata block carries a CRC32c, and files are extents.\n")
        sbin.children = [launchd]
        etc.children = [motd]
        r.children = [dev, sbin, etc, readme]
        return r

    def walk(path, name):
        st = os.lstat(path)
        if stat.S_ISDIR(st.st_mode):
            n = Node(name, "dir")
            n.mode = st.st_mode & 0o7777
            for c in sorted(os.listdir(path)):
                n.children.append(walk(os.path.join(path, c), c))
            return n
        if stat.S_ISLNK(st.st_mode):
            n = Node(name, "link")
            n.data = os.readlink(path).encode()
            return n
        if not stat.S_ISREG(st.st_mode):
            raise SystemExit("mkxfs: unsupported file type: %s" % path)
        n = Node(name, "file")
        n.mode = st.st_mode & 0o7777
        n.source = path
        n.size = st.st_size
        return n

    return walk(root, "/")


def assign_inodes(root):
    """Assign inode numbers breadth-first in AG0's inode area."""
    order = [root]
    for i, n in enumerate(order):
        n.ino = (INODE_START << INOPBLOG) + i
        for child in n.children:
            child.parent_ino = n.ino
        order.extend(n.children)
    root.parent_ino = root.ino
    return order


def sizeof_dir_local(n):
    need = SF_HDR
    need += SF_ENT + 1
    need += SF_ENT + 2
    for c in n.children:
        need += SF_ENT + len(c.name.encode())
    return need


def encode_dir_local(n, parent_ino):
    body = bytearray()
    entries = [(".", n.ino, FT_DIR), ("..", parent_ino, FT_DIR)]
    entries += [(c.name, c.ino, FT_LNK if c.kind == 'link' else
                 FT_DIR if c.kind == 'dir' else FT_REG) for c in n.children]
    for name, ino, ft in entries:
        nb = name.encode()
        body += struct.pack(">QHBB", ino, len(nb), ft, 0) + nb
    return struct.pack(">IHH", SF_MAGIC, len(entries), 0) + bytes(body)


def encode_dir_block(n, parent_ino):
    """Lay a directory into one or more 4 KiB data blocks."""
    entries = [(".", n.ino, FT_DIR), ("..", parent_ino, FT_DIR)]
    entries += [(c.name, c.ino, FT_LNK if c.kind == 'link' else
                 FT_DIR if c.kind == 'dir' else FT_REG) for c in n.children]

    blocks = []
    cur = bytearray(struct.pack(">II", DBLOCK_MAGIC, 0))
    for name, ino, ft in entries:
        nb = name.encode()
        rec = struct.pack(">QHBB", ino, len(nb), ft, 0) + nb + b"\0"
        if len(cur) + len(rec) > BLOCK:
            cur += b"\0" * (BLOCK - len(cur))
            blocks.append(bytes(cur))
            cur = bytearray(struct.pack(">II", DBLOCK_MAGIC, 0))
        cur += rec
    cur += b"\0" * (BLOCK - len(cur))
    blocks.append(bytes(cur))
    return blocks


def crc_block(block, off, size):
    """Compute the CRC32c of a metadata block with the CRC field zeroed."""
    b = bytearray(block)
    b[off:off + size] = b"\0" * size
    return crc32c(b)


def put_inode_tree(put_block, base, chunks, used, leaf_start):
    """Emit the original single leaf or a root of (first inode, leaf) pairs."""
    null = 0xFFFFFFFF

    def put(bno, level, count, data, left=null, right=null):
        block = bytearray(struct.pack(">IHHIII", INOBT_MAGIC, level, count,
                                      left, right, 0))
        block.extend(data)
        block.extend(bytes(BLOCK - len(block)))
        struct.pack_into(">I", block, 16, crc32c(block))
        put_block(base + bno, block)

    def records(first, stop):
        data = bytearray()
        for k in range(first, stop):
            startino = (INODE_START + k) << INOPBLOG
            used_here = max(0, min(INOPB, used - k * INOPB))
            free = (1 << INOPB) - (1 << used_here)
            data.extend(struct.pack(">IIQ", startino, INOPB - used_here, free))
        return data

    if chunks <= INOBT_LEAF_CAPACITY:
        put(5, 0, chunks, records(0, chunks))
        return 1

    root = bytearray()
    for i, first in enumerate(range(0, chunks, INOBT_LEAF_CAPACITY)):
        bno = leaf_start + i
        stop = min(first + INOBT_LEAF_CAPACITY, chunks)
        put(bno, 0, stop - first, records(first, stop),
            bno - 1 if i else null, bno + 1 if stop < chunks else null)
        root.extend(struct.pack(">II", (INODE_START + first) << INOPBLOG, bno))
    put(5, 1, len(root) // 8, root)
    return 2


def main():
    args = sys.argv[1:]
    label = "dreamyOS"
    size_mb = 16
    image = None
    srcdir = None
    init_path = None

    i = 0
    while i < len(args):
        a = args[i]
        if a == "-l":
            i += 1
            label = args[i]
        elif a == "-s":
            i += 1
            size_mb = int(args[i])
        elif a == "--init":
            i += 1
            init_path = args[i]
        elif a in ("-h", "--help"):
            print(__doc__ or "usage: mkxfs.py [-l LABEL] [-s SIZE_MB] "
                  "[--init PATH] IMAGE [SRCDIR]")
            return 0
        elif image is None:
            image = a
        elif srcdir is None:
            srcdir = a
        else:
            print("unexpected argument: %s" % a, file=sys.stderr)
            return 2
        i += 1

    if image is None:
        print("usage: mkxfs.py [-l LABEL] [-s SIZE_MB] [--init PATH] "
              "IMAGE [SRCDIR]", file=sys.stderr)
        return 2

    if size_mb <= 0:
        raise SystemExit("mkxfs: size must be positive")
    total_blocks = (size_mb * 1024 * 1024) // BLOCK
    total_blocks = ((total_blocks + MIN_AGBLOCKS - 1) // MIN_AGBLOCKS) * MIN_AGBLOCKS

    root = build_tree(srcdir, init_path)
    order = assign_inodes(root)

    # --- inode area ---------------------------------------------------------
    nchunks = (len(order) + INOPB - 1) // INOPB
    # Keep the root at block 5 and the inode array at block 6. Larger
    # images use a second level of linked leaves following the inode array.
    nleaves = (nchunks + INOBT_LEAF_CAPACITY - 1) // INOBT_LEAF_CAPACITY
    if nleaves > INOBT_ROOT_CAPACITY:
        raise SystemExit("mkxfs: too many inodes for a two-level inode btree")
    leaf_start = INODE_START + nchunks
    next_block = leaf_start + (nleaves if nleaves > 1 else 0)
    if next_block > total_blocks:
        raise SystemExit("mkxfs: image too small for the inode table, increase -s")

    def alloc(nblocks):
        nonlocal next_block
        if next_block + nblocks > total_blocks:
            raise SystemExit("mkxfs: image too small for the requested tree, increase -s")
        if nblocks >= 1 << 21:
            raise SystemExit("mkxfs: file too large for a single extent")
        start = next_block
        next_block += nblocks
        return start

    # --- file data ----------------------------------------------------------
    for n in order:
        if n.kind == "link" and len(n.data) > INODE_SIZE - INODE_CORE:
            raise SystemExit("mkxfs: symlink target too long: %s" % n.name)
        if n.kind == "file":
            if n.source is None:
                n.size = len(n.data)
            if n.size:
                nb = (n.size + BLOCK - 1) // BLOCK
                n.extents = [(alloc(nb), 0, nb)]

    # --- directory data -----------------------------------------------------
    for n in order:
        if n.kind != "dir":
            continue
        if sizeof_dir_local(n) <= (INODE_SIZE - INODE_CORE):
            n.local = True
            n.local_data = encode_dir_local(n, n.parent_ino)
            n.size = len(n.local_data)
        else:
            blocks = encode_dir_block(n, n.parent_ino)
            start = alloc(len(blocks))
            n.extents = [(start, 0, len(blocks))]
            n.local = False
            n.blocks_data = blocks
            n.size = len(blocks) * BLOCK

    # --- serialise ----------------------------------------------------------
    img = bytearray(total_blocks * BLOCK)
    now = int(time.time())

    def put_block(bno, data):
        assert len(data) == BLOCK
        img[bno * BLOCK:(bno + 1) * BLOCK] = data

    for n in order:
        off = n.ino % INOPB
        bno = n.ino >> INOPBLOG
        base = bno * BLOCK + off * INODE_SIZE

        if n.kind == "dir":
            mode = S_IFDIR | n.mode
            fmt = FMT_LOCAL if n.local else FMT_EXTENTS
            payload = n.local_data if n.local else b"".join(
                enc_extent(*e) for e in n.extents)
        elif n.kind == "link":
            mode = S_IFLNK | 0o777
            fmt = FMT_LOCAL
            payload = n.data
            n.size = len(n.data)
        else:
            mode = S_IFREG | n.mode
            fmt = FMT_EXTENTS
            payload = b"".join(enc_extent(*e) for e in n.extents)

        nextents = len(n.extents) if fmt == FMT_EXTENTS else 0
        core = struct.pack(">IHBBHHQ", DINODE_MAGIC, mode, 3, fmt,
                          2 if n.kind == "dir" else 1, 0, n.size)
        core += struct.pack(">IIIIIIIII", 0, 0, now, now, now,
                            nextents, 1, 0, 0)      # crc computed below
        assert len(core) == INODE_CORE
        rec = core + payload
        assert len(rec) <= INODE_SIZE, "inode overflow"
        # crc32c over the inode with di_crc zeroed (already zero above)
        c = crc32c(rec + b"\0" * (INODE_SIZE - len(rec)))
        rec = core[:48] + struct.pack(">I", c) + core[52:] + payload
        img[base:base + len(rec)] = rec

        if n.kind == "dir" and not n.local:
            for i, blk in enumerate(n.blocks_data):
                put_block(n.extents[0][0] + i, blk)
        if n.kind == "file" and n.size:
            start = n.extents[0][0] * BLOCK
            # Read large libraries directly into their final, zero-padded extent.
            dest = memoryview(img)[start:start + n.size]
            if n.source is None:
                dest[:] = n.data
            else:
                with open(n.source, "rb") as f:
                    if f.readinto(dest) != n.size or f.read(1):
                        raise SystemExit("mkxfs: file size changed: %s" % n.source)

    # --- per-AG metadata ----------------------------------------------------
    # The allocator packs the entire tree consecutively in AG0. For a tree
    # larger than the original 4 MiB AG, use one AG spanning the volume so
    # no metadata block can interrupt a library's single data extent.
    agblocks = MIN_AGBLOCKS if next_block <= MIN_AGBLOCKS else total_blocks
    agcount = total_blocks // agblocks
    free_blocks = total_blocks - next_block - (agcount - 1) * INODE_START
    sb = build_sb(label, total_blocks, agcount, root.ino,
                  nchunks * INOPB, len(order), free_blocks)

    # free-space btree leaf (one per AG) at agblock 4
    # inode btree root (one per AG) at agblock 5
    for ag in range(agcount):
        base = ag * agblocks
        first_free = next_block if ag == 0 else INODE_START
        ext = [(first_free, agblocks - first_free)] if first_free < agblocks else []
        btree = bytearray(struct.pack(">IHHII", BNOBT_MAGIC, 0, len(ext),
                                      0xFFFFFFFF, 0xFFFFFFFF) + b"\0" * 4)
        for start, count in ext:
            btree += struct.pack(">II", start, count)
        btree += b"\0" * (BLOCK - len(btree))
        c = crc_block(bytes(btree), 16, 4)
        btree[16:20] = struct.pack(">I", c)
        put_block(base + 4, bytes(btree))

        levels = put_inode_tree(put_block, base, nchunks if ag == 0 else 0,
                                len(order) if ag == 0 else 0, leaf_start)

        # AG free-space header
        longest = max([e[1] for e in ext], default=0)
        agf = bytearray(struct.pack(">IIIIIIIIII", AGF_MAGIC, 1, ag, agblocks,
                                    4, 1, sum(e[1] for e in ext), 0,
                                    longest, 0) + b"\0" * 4)
        agf += b"\0" * (BLOCK - len(agf))
        c = crc_block(bytes(agf), 40, 4)
        agf[40:44] = struct.pack(">I", c)
        put_block(base + 1, bytes(agf))

        # AG inode header
        agi = bytearray(struct.pack(">IIIIIIIIII", AGI_MAGIC, 1, ag, agblocks,
                                    len(order) if ag == 0 else 0,
                                    root.ino, 5, levels,
                                    (nchunks * INOPB - len(order)) if ag == 0 else 0,
                                    0))
        agi += b"\0" * (BLOCK - len(agi))
        c = crc_block(bytes(agi), 36, 4)
        agi[36:40] = struct.pack(">I", c)
        put_block(base + 2, bytes(agi))

        put_block(base, sb)

    with open(image, "wb") as f:
        f.write(img)

    print("mkxfs: %s: %u blocks (%u AG x %u), %u inode(s) in %u chunk block(s), "
          "%u free block(s)" %
          (image, total_blocks, agcount, agblocks, len(order), nchunks,
           free_blocks))
    return 0


def build_sb(label, total_blocks, agcount, rootino, icount, iused, free_blocks):
    lb = label.encode()[:23]
    sb = bytearray()
    sb += struct.pack(">IIII", SB_MAGIC, 5, BLOCK, SECTOR)
    sb += struct.pack(">Q", total_blocks)
    agblocks = total_blocks // agcount
    sb += struct.pack(">IIIII", agblocks, agcount, INODE_SIZE, INOPBLOG,
                      (agblocks - 1).bit_length())
    sb += struct.pack(">Q", rootino)
    sb += struct.pack(">IIIIII", icount, icount - iused,
                      free_blocks & 0xFFFFFFFF, free_blocks >> 32, 0, 0)
    sb += bytes(range(16))                      # uuid (deterministic)
    sb += b"xfs".ljust(12, b"\0")
    sb += lb.ljust(24, b"\0")
    assert len(sb) == 128
    sb += b"\0" * (BLOCK - len(sb))
    c = crc_block(bytes(sb), 72, 4)
    sb[72:76] = struct.pack(">I", c)
    return bytes(sb)


if __name__ == "__main__":
    sys.exit(main())
