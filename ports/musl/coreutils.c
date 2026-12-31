/* BSD file operations used by GNU Coreutils. Included in syscall.c after
 * dirfd_xnu(). XNU retains responsibility for permissions and mount flags. */
#include <sys/statfs.h>

/* XNU packs the selected times in attribute order (mtime first). A missing
 * attribute is left untouched, so UTIME_OMIT never needs a stat/write race. */
static long coreutils_utimensat(int fd, const char *path,
                                const struct timespec *times, int flags)
{
    struct {
        uint16_t count, reserved;
        uint32_t common, volume, directory, file, fork;
    } attrs = {.count = 5};
    struct timespec packed[2], now = {0};
    int count = 0, have_now = 0;
    if (flags & ~(AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH)) return -EINVAL;
    if (!path && flags) return -EINVAL;
    if ((flags & AT_EMPTY_PATH) && !*path) path = fd == AT_FDCWD ? "." : 0;
    unsigned options = flags & AT_SYMLINK_NOFOLLOW ? 1 : 0; /* FSOPT_NOFOLLOW */
    if (!times || (times[0].tv_nsec == UTIME_NOW && times[1].tv_nsec == UTIME_NOW))
        options |= 0x400; /* FSOPT_UTIMES_NULL */
    for (int i = 1; i >= 0; --i) {
        long ns = times ? times[i].tv_nsec : UTIME_NOW;
        if (ns == UTIME_OMIT) continue;
        if (ns == UTIME_NOW) {
            if (!have_now) {
                long r = BSD(116, &now, 0, 0, 0, 0, 0);
                if (r < 0) return r;
                now.tv_nsec = (unsigned)now.tv_nsec * 1000L;
                have_now = 1;
            }
            packed[count++] = now;
        } else {
            if ((unsigned long)ns >= 1000000000UL) return -EINVAL;
            packed[count++] = times[i];
        }
        attrs.common |= i ? 0x400 : 0x1000; /* ATTR_CMN_MODTIME / ACCTIME */
    }
    if (!count) return 0;
    if (!path) return BSD(229, fd, &attrs, packed, count * sizeof *packed, options, 0);
    return BSD(524, dirfd_xnu(fd), path, &attrs, packed, count * sizeof *packed, options);
}

static long coreutils_statfs(long n, long file, struct statfs *out)
{
    /* XNU bsd/sys/mount.h, __DARWIN_STRUCT_STATFS64 on x86-64. */
    struct {
        unsigned bsize, iosize;
        uint64_t blocks, bfree, bavail, files, ffree;
        fsid_t fsid;
        unsigned owner, type, flags, subtype;
        char name[16], mount[1024], device[1024];
        unsigned ext_flags, reserved[7];
    } st;
    _Static_assert(sizeof st == 2168, "XNU statfs64");
    if (!out) return -EFAULT;
    long r = BSD(n == SYS_statfs ? 345 : 346, file, &st, 0, 0, 0, 0);
    if (r < 0) return r;
    /* GNU stat uses a filesystem magic, while Darwin returns a VFS index. */
    unsigned type = !memcmp(st.name, "xfs", 4) ? 0x58465342u :
        !memcmp(st.name, "procfs", 7) ? 0x9fa0u : st.type;
    unsigned flags = (st.flags & 1 ? ST_RDONLY : 0) |
        (st.flags & 2 ? ST_SYNCHRONOUS : 0) | (st.flags & 4 ? ST_NOEXEC : 0) |
        (st.flags & 8 ? ST_NOSUID : 0) | (st.flags & 16 ? ST_NODEV : 0) |
        (st.flags & 0x10000000 ? ST_NOATIME : 0);
    *out = (struct statfs){
        .f_type = type, .f_bsize = st.bsize, .f_frsize = st.bsize,
        .f_blocks = st.blocks, .f_bfree = st.bfree, .f_bavail = st.bavail,
        .f_files = st.files, .f_ffree = st.ffree, .f_fsid = st.fsid,
        .f_namelen = 255, .f_flags = flags
    };
    return 0;
}

static long coreutils_call(long n, long a, long b, long c, long d, long e)
{
    switch (n) {
    case SYS_getgroups: return (int)a < 0 ? -EINVAL : BSD(79, a, b, 0, 0, 0, 0);
    case SYS_statfs: case SYS_fstatfs: return coreutils_statfs(n, a, (void *)b);
    case SYS_sync: return BSD(36, 0, 0, 0, 0, 0, 0);
    case SYS_truncate: return BSD(200, a, b, 0, 0, 0, 0);
    case SYS_rmdir: return BSD(137, a, 0, 0, 0, 0, 0);
    case SYS_mkdirat: return BSD(475, dirfd_xnu(a), b, c, 0, 0, 0);
    case SYS_unlinkat:
        if (c & ~AT_REMOVEDIR) return -EINVAL;
        return BSD(472, dirfd_xnu(a), b, c ? 0x80 : 0, 0, 0, 0);
    case SYS_rename: return BSD(128, a, b, 0, 0, 0, 0);
    case SYS_renameat: return BSD(465, dirfd_xnu(a), b, dirfd_xnu(c), d, 0, 0);
    case SYS_renameat2:
        if (e != 0 && e != 1 && e != 2) return -ENOTSUP;
        /* Linux RENAME_NOREPLACE -> XNU RENAME_EXCL, EXCHANGE -> SWAP. */
        return BSD(488, dirfd_xnu(a), b, dirfd_xnu(c), d, e == 1 ? 4 : e, 0);
    case SYS_link: return BSD(9, a, b, 0, 0, 0, 0);
    case SYS_linkat:
        if (e & ~AT_SYMLINK_FOLLOW) return -ENOTSUP;
        return BSD(471, dirfd_xnu(a), b, dirfd_xnu(c), d, e ? 0x40 : 0, 0);
    case SYS_symlink: return BSD(57, a, b, 0, 0, 0, 0);
    case SYS_symlinkat: return BSD(474, a, dirfd_xnu(b), c, 0, 0, 0);
    case SYS_chmod: return BSD(15, a, b, 0, 0, 0, 0);
    case SYS_fchmod: return BSD(124, a, b, 0, 0, 0, 0);
    case SYS_fchmodat: return BSD(467, dirfd_xnu(a), b, c, 0, 0, 0);
    case SYS_fchmodat2:
        if (d & ~AT_SYMLINK_NOFOLLOW) return -ENOTSUP;
        return BSD(467, dirfd_xnu(a), b, c, d ? 0x20 : 0, 0, 0);
    case SYS_chown: return BSD(16, a, b, c, 0, 0, 0);
    case SYS_lchown: return BSD(364, a, b, c, 0, 0, 0);
    case SYS_fchown: return BSD(123, a, b, c, 0, 0, 0);
    case SYS_fchownat:
        if (e & ~AT_SYMLINK_NOFOLLOW) return -ENOTSUP;
        return BSD(468, dirfd_xnu(a), b, c, d, e ? 0x20 : 0, 0);
    case SYS_utimensat: return coreutils_utimensat(a, (void *)b, (void *)c, d);
    case SYS_utimes: return BSD(138, a, b, 0, 0, 0, 0);
    case SYS_futimesat:
        if (!b) return BSD(139, a, c, 0, 0, 0, 0);
        if ((int)a != AT_FDCWD && *(const char *)b != '/') return -ENOTSUP;
        return BSD(138, b, c, 0, 0, 0, 0);
    default: return -ENOSYS;
    }
}
