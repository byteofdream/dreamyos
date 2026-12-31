#include <sys/auxv.h>

/* The development tools look up the running executable to find resource
 * directories and to start child processes. */
static long read_link(int at, long dir, const char *name, char *buf, size_t size)
{
    if (!name || !buf) return -EFAULT;
    if (strcmp(name, "/proc/self/exe") && strcmp(name, "/proc/thread-self/exe"))
        return at ? BSD(473, dir, name, buf, size, 0, 0) : BSD(58, name, buf, size, 0, 0, 0);
    if (!size) return -EINVAL;
    char path[1024];
    long pid = BSD(20, 0, 0, 0, 0, 0, 0);
    long r = BSD(336, 2, pid, 11, 0, path, sizeof path); /* PROC_PIDPATHINFO */
    if (r < 0) return r;
    const char *target = path;
    if (!strcmp(path, "/usr/libexec/dreamy-musl")) {
        target = (const char *)getauxval(AT_EXECFN);
        if (!target) return -ENOENT;
    }
    size_t len = strnlen(target, size);
    memcpy(buf, target, len);
    return len;
}

/* XNU's F_GETPATH returns a NUL-terminated path of at most MAXPATHLEN bytes.
 * Linux getcwd includes the trailing NUL in its successful return value. */
static long current_dir(char *buf, unsigned long capacity)
{
    char path[1024];
    long fd = BSD(5, ".", 0x1100000, 0, 0, 0, 0); /* O_DIRECTORY | O_CLOEXEC */
    if (fd < 0) return fd;
    long r = BSD(92, fd, 50, path, 0, 0, 0);
    ipc_close(fd);
    if (r < 0) return r;
    unsigned long len = strnlen(path, sizeof path);
    if (len == sizeof path) return -ENAMETOOLONG;
    if (len >= capacity) return -ERANGE;
    memcpy(buf, path, len + 1);
    return len + 1;
}

/* The XFS VNOP_READDIR implements the short Darwin dirent format. Read
 * at most half the caller's buffer, since even the shortest 12-byte record
 * fits in a 24-byte musl dirent. XFS uses byte offsets as seek cookies. */
static long read_dir(int fd, unsigned char *out, unsigned long capacity)
{
    unsigned char buf[2048];
    long offset = 0;
    if (capacity < 24) return -EINVAL;
    unsigned long size = capacity / 2;
    if (size > sizeof buf) size = sizeof buf;
    long count = BSD(196, fd, buf, size, &offset, 0, 0);
    if (count <= 0) return count;
    unsigned long used = 0;
    for (long pos = 0; pos < count; ) {
        unsigned char *p = buf + pos;
        if (count - pos < 12) return -EIO;
        unsigned ino;
        unsigned short len;
        memcpy(&ino, p, 4);
        memcpy(&len, p+4, 2);
        unsigned namesize = p[7] + 1;
        if (len < 8 + namesize || len > count - pos || p[8 + namesize - 1]) return -EIO;
        pos += len;
        uint64_t id = ino, next = offset + pos;
        unsigned short record = (19 + namesize + 7) & ~7;
        if (record > capacity - used) return -EIO;
        unsigned char *dest = out + used;
        memcpy(dest, &id, 8);
        memcpy(dest+8, &next, 8);
        memcpy(dest+16, &record, 2);
        dest[18] = p[6];
        memcpy(dest+19, p+8, namesize);
        used += record;
    }
    return used;
}
