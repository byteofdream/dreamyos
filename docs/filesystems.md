# Filesystems

## Root image

The root uses the project's XNU File System, registered as `xfs`. It is an
XNU-native, XFS-inspired format. Compatibility with Linux XFS tools is
outside its supported interface.

The format includes a CRC32c-protected `XFSB` superblock, big-endian
metadata, allocation-group headers, 256-byte inodes, extent-based data
forks and shortform or block directories. The kernel implementation
is installed by the XNU patches under `bsd/xfs/`.

`tools/mkxfs.py` builds the image from a directory tree. Small images retain
4 MiB allocation groups. Large images can use a single group so large
shared libraries fit in one extent. The loader passes the image as
`RAMDisk`, and `rd=md0` selects it as the root device.

```sh
python3 tools/mkxfs.py -l dreamyOS -s 16 --init BUILD/boot/init BUILD/example-root.img
```

Disk-backed inodes are read-only. Private writable mappings use copy-on-write
pages. Root-mount self-tests compare file reads through VFS and the raw
extent map. Directories contain real `.` and `..` entries.

## Writable RAM tree

`/tmp` is a writable in-memory tree with limits of 128 MiB of backing
storage, 4096 inodes and 4096 names. It supports local sockets, shared file
mappings, symlinks, advisory locks and hard links to temporary regular files.

The desktop home is `/tmp/home`. Session sockets, editor files, Trash and
application settings therefore disappear at shutdown. The current image
does not provide a writable persistent disk filesystem.

## devfs

XNU's devfs supplies device nodes under `/dev`, including console and
pseudo-terminal interfaces. The runtime and terminal tests exercise PTYs,
window sizing, canonical input and shell control of a terminal.

## procfs

The Linux-style process filesystem lives in `ports/procfs/`. Patch `0027`
registers it with XNU, and `xnu-build.sh` synchronizes its implementation
into `xnu-src/bsd/procfs` before invoking Make. Init mounts it at `/proc`.

System and process records are generated from XNU state. They include
CPU and memory counters, uptime, mounts, process status, arguments and
other data used by libgtop and System Monitor. This is a supported subset
of Linux procfs. Linux sysfs and general Linux kernel interfaces remain
unavailable.

`ports/procfs/test.c` checks the live interface in guest test images.
`ports/procfs/test-gtop.c` is an additional libgtop integration test source.
See [Testing](testing.md) for the default guest checks.
