/* SPDX-License-Identifier: BSD-2-Clause */
/* Linux process information through the native XNU VFS. */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/types.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/kauth.h>
#include <sys/namei.h>
#include <sys/dirent.h>
#include <sys/proc.h>
#include <sys/proc_internal.h>
#include <sys/uio.h>
#include <sys/unistd.h>
#include <sys/vnode.h>
#include <sys/vnode_internal.h>
#include <sys/mount_internal.h>
#include <kern/kalloc.h>
#include <kern/zalloc.h>
#include <libkern/libkern.h>
#include "procfs.h"

#define PROCFS_INO_BASE 256U
#define PROCFS_INO_STRIDE 32U
#define PROCFS_PID_COOKIE_BASE 4096
#define PROCFS_PID_COOKIE_STRIDE 16
#define PROCFS_PIDSET_SIZE ((PID_MAX + 8U) / 8U)
#define PROCFS_DIRSIZ(n) ((offsetof(struct procfs_dirent, d_name) + (n) + 4U) & ~3U)
#define PROCFS_DIRSIZ64(n) ((sizeof(struct direntry) + (n) - (MAXPATHLEN - 1U) + 7U) & ~7U)
#define VOPFUNC int (*)(void *)

/* BSD syscall 196 consumes the traditional 32-bit inode Darwin layout.
 * Explicit fields keep build feature macros from changing this ABI. */
struct procfs_dirent {
	uint32_t d_ino;
	uint16_t d_reclen;
	uint8_t d_type;
	uint8_t d_namlen;
	char d_name[256];
};
struct procfs_node {
	enum dreamy_proc_kind kind;
	pid_t pid;
};
struct procfs_mount {
	vnode_t root;
	struct timespec mounted;
};
struct procfs_entry {
	const char *name;
	enum dreamy_proc_kind kind;
};
static const struct procfs_entry procfs_root_entries[] = {
	{ "stat", PROC_STAT }, { "meminfo", PROC_MEMINFO },
	{ "cpuinfo", PROC_CPUINFO }, { "uptime", PROC_UPTIME },
	{ "loadavg", PROC_LOADAVG }, { "version", PROC_VERSION },
	{ "mounts", PROC_MOUNTS }, { "filesystems", PROC_FILESYSTEMS },
	{ "vmstat", PROC_VMSTAT }, { "net", PROC_NETDIR },
	{ "sys", PROC_SYSDIR }, { "self", PROC_SELF },
	{ "thread-self", PROC_THREADSELF },
};
static const struct procfs_entry procfs_pid_entries[] = {
	{ "stat", PROC_PID_STAT }, { "statm", PROC_PID_STATM },
	{ "status", PROC_PID_STATUS }, { "cmdline", PROC_PID_CMDLINE },
	{ "comm", PROC_PID_COMM }, { "maps", PROC_PID_MAPS },
	{ "io", PROC_PID_IO }, { "exe", PROC_PID_EXE }, { "cwd", PROC_PID_CWD },
};
static const struct procfs_entry procfs_net_entries[] = {
	{ "dev", PROC_NETDEV },
};
static const struct procfs_entry procfs_sys_entries[] = {
	{ "kernel", PROC_KERNELDIR },
};
static const struct procfs_entry procfs_kernel_entries[] = {
	{ "osrelease", PROC_OSRELEASE },
};
int (**procfs_vnodeop_p)(void *);

static enum vtype
procfs_type(enum dreamy_proc_kind kind)
{
	switch (kind) {
	case PROC_ROOT: case PROC_PIDDIR: case PROC_NETDIR:
	case PROC_SYSDIR: case PROC_KERNELDIR:
		return VDIR;
	case PROC_SELF: case PROC_THREADSELF: case PROC_PID_EXE: case PROC_PID_CWD:
		return VLNK;
	default:
		return VREG;
	}
}
static int
procfs_is_pid(enum dreamy_proc_kind kind)
{
	return kind == PROC_PIDDIR || kind >= PROC_PID_STAT;
}
static uint32_t
procfs_ino(enum dreamy_proc_kind kind, pid_t pid)
{
	return procfs_is_pid(kind) ?
	       PROCFS_INO_BASE + (uint32_t)pid * PROCFS_INO_STRIDE + kind :
	       (uint32_t)kind + 2U;
}
static enum dreamy_proc_kind
procfs_parent(enum dreamy_proc_kind kind)
{
	if (kind == PROC_KERNELDIR) return PROC_SYSDIR;
	if (kind == PROC_OSRELEASE) return PROC_KERNELDIR;
	if (kind == PROC_NETDEV) return PROC_NETDIR;
	if (kind >= PROC_PID_STAT) return PROC_PIDDIR;
	return PROC_ROOT;
}
static const struct procfs_entry *
procfs_entries(enum dreamy_proc_kind kind, size_t *count)
{
#define PROCFS_TABLE(table) do { *count = sizeof(table) / sizeof(table[0]); return table; } while (0)
	switch (kind) {
	case PROC_ROOT: PROCFS_TABLE(procfs_root_entries);
	case PROC_PIDDIR: PROCFS_TABLE(procfs_pid_entries);
	case PROC_NETDIR: PROCFS_TABLE(procfs_net_entries);
	case PROC_SYSDIR: PROCFS_TABLE(procfs_sys_entries);
	case PROC_KERNELDIR: PROCFS_TABLE(procfs_kernel_entries);
	default: *count = 0; return NULL;
	}
#undef PROCFS_TABLE
}
static int
procfs_pid_owner(pid_t pid, uid_t *uid, gid_t *gid)
{
	proc_t p = proc_find(pid);
	int zombie = 0;
	if (p == PROC_NULL) {
		p = proc_find_zombref(pid);
		zombie = 1;
	}
	if (p == PROC_NULL) return 0;
	if (uid || gid) {
		kauth_cred_t cred = kauth_cred_proc_ref(p);
		if (uid) *uid = kauth_cred_getuid(cred);
		if (gid) *gid = kauth_cred_getgid(cred);
		kauth_cred_unref(&cred);
	}
	if (zombie) proc_drop_zombref(p);
	else proc_rele(p);
	return 1;
}
static int
procfs_pid_exists(pid_t pid)
{
	return procfs_pid_owner(pid, NULL, NULL);
}
static int
procfs_new_vnode(mount_t mp, enum dreamy_proc_kind kind, pid_t pid,
    vnode_t parent, struct componentname *cnp, vnode_t *vpp)
{
	struct vnode_fsparam param;
	struct procfs_node *node;
	int error;
	*vpp = NULL;
	node = kalloc_type(struct procfs_node, Z_WAITOK | Z_ZERO);
	if (!node) return ENOMEM;
	node->kind = kind;
	node->pid = pid;
	bzero(&param, sizeof(param));
	param.vnfs_mp = mp;
	param.vnfs_vtype = procfs_type(kind);
	param.vnfs_str = "procfs";
	param.vnfs_dvp = parent;
	param.vnfs_fsnode = node;
	param.vnfs_vops = procfs_vnodeop_p;
	param.vnfs_markroot = kind == PROC_ROOT;
	param.vnfs_cnp = cnp;
	param.vnfs_flags = VNFS_NOCACHE | VNFS_CANTCACHE;
	error = vnode_create(VNCREATE_FLAVOR, VCREATESIZE, &param, vpp);
	if (error) kfree_type(struct procfs_node, node);
	return error;
}
static int
procfs_root(mount_t mp, vnode_t *vpp, __unused vfs_context_t context)
{
	struct procfs_mount *pm = vfs_fsprivate(mp);
	int error;
	*vpp = NULL;
	if (!pm || !pm->root) return ENOENT;
	error = vnode_getwithref(pm->root);
	if (!error) *vpp = pm->root;
	return error;
}
static int
procfs_mount(mount_t mp, __unused vnode_t devvp, __unused user_addr_t data,
    __unused vfs_context_t context)
{
	struct procfs_mount *pm;
	struct vfsstatfs *sf;
	int error;
	if (mp->mnt_flag & MNT_UPDATE) return ENOTSUP;
	pm = kalloc_type(struct procfs_mount, Z_WAITOK | Z_ZERO);
	if (!pm) return ENOMEM;
	nanotime(&pm->mounted);
	vfs_setfsprivate(mp, pm);
	error = procfs_new_vnode(mp, PROC_ROOT, 0, NULL, NULL, &pm->root);
	if (error) goto fail;
	/* One mount-owned usecount makes VFS_ROOT return the same vnode. */
	error = vnode_ref(pm->root);
	if (error) {
		vnode_recycle(pm->root);
		vnode_put(pm->root);
		goto fail;
	}
	vnode_put(pm->root);
	mp->mnt_flag |= MNT_RDONLY | MNT_LOCAL | MNT_NOSUID | MNT_NODEV | MNT_NOEXEC;
	mp->mnt_devblocksize = DEV_BSIZE;
	vfs_getnewfsid(mp);
	sf = vfs_statfs(mp);
	sf->f_bsize = sf->f_iosize = PAGE_SIZE;
	sf->f_blocks = sf->f_bfree = sf->f_bavail = 0;
	sf->f_files = sf->f_ffree = 0;
	strlcpy(sf->f_mntfromname, "proc", sizeof(sf->f_mntfromname));
	return 0;
fail:
	vfs_setfsprivate(mp, NULL);
	kfree_type(struct procfs_mount, pm);
	return error;
}
static int
procfs_unmount(mount_t mp, int mntflags, __unused vfs_context_t context)
{
	struct procfs_mount *pm = vfs_fsprivate(mp);
	vnode_t root = pm->root;
	int flags = (mntflags & MNT_FORCE) ? FORCECLOSE : 0;
	int error = vnode_getwithref(root);
	if (error) return error;
	error = vflush(mp, root, flags);
	if (error || (!flags && vnode_isinuse(root, 1))) {
		vnode_put(root);
		return error ? error : EBUSY;
	}
	pm->root = NULL;
	vnode_rele(root);
	vnode_recycle(root);
	vnode_put(root);
	/* Also turn an externally referenced root into a dead vnode before
	 * discarding mount state, as in the native nullfs unmount path. */
	(void)vflush(mp, NULL, FORCECLOSE);
	vfs_setfsprivate(mp, NULL);
	kfree_type(struct procfs_mount, pm);
	return 0;
}
static int
procfs_lookup(struct vnop_lookup_args *ap)
{
	struct procfs_node *dir = vnode_fsnode(ap->a_dvp);
	struct componentname *cnp = ap->a_cnp;
	const struct procfs_entry *entries;
	enum dreamy_proc_kind kind;
	size_t count, i;
	pid_t pid = 0;
	*ap->a_vpp = NULL;
	if (!dir || procfs_type(dir->kind) != VDIR) return ENOTDIR;
	if ((cnp->cn_flags & ISLASTCN) && cnp->cn_nameiop != LOOKUP) return EROFS;
	if (procfs_is_pid(dir->kind) && !procfs_pid_exists(dir->pid)) return ENOENT;
	if (cnp->cn_namelen == 1 && cnp->cn_nameptr[0] == '.') {
		int error = vnode_get(ap->a_dvp);
		if (!error) *ap->a_vpp = ap->a_dvp;
		return error;
	}
	if (cnp->cn_namelen == 2 && !memcmp(cnp->cn_nameptr, "..", 2)) {
		kind = procfs_parent(dir->kind);
		if (kind == PROC_ROOT)
			return procfs_root(vnode_mount(ap->a_dvp), ap->a_vpp, ap->a_context);
		return procfs_new_vnode(vnode_mount(ap->a_dvp), kind,
		           procfs_is_pid(kind) ? dir->pid : 0, NULL, NULL, ap->a_vpp);
	}
	entries = procfs_entries(dir->kind, &count);
	for (i = 0; i < count; i++) {
		if (strlen(entries[i].name) == (size_t)cnp->cn_namelen &&
		    !memcmp(cnp->cn_nameptr, entries[i].name, cnp->cn_namelen)) {
			return procfs_new_vnode(vnode_mount(ap->a_dvp), entries[i].kind,
			           dir->pid, ap->a_dvp, cnp, ap->a_vpp);
		}
	}
	if (dir->kind != PROC_ROOT || cnp->cn_namelen == 0 ||
	    (cnp->cn_namelen > 1 && cnp->cn_nameptr[0] == '0')) return ENOENT;
	for (i = 0; i < (size_t)cnp->cn_namelen; i++) {
		unsigned int digit = (unsigned char)cnp->cn_nameptr[i] - '0';
		if (digit > 9 || pid > (PID_MAX - (int)digit) / 10) return ENOENT;
		pid = pid * 10 + digit;
	}
	if (pid <= 0 || !procfs_pid_exists(pid)) return ENOENT;
	return procfs_new_vnode(vnode_mount(ap->a_dvp), PROC_PIDDIR, pid,
	           ap->a_dvp, cnp, ap->a_vpp);
}
static int
procfs_getattr(struct vnop_getattr_args *ap)
{
	struct procfs_node *node = vnode_fsnode(ap->a_vp);
	struct procfs_mount *pm = vfs_fsprivate(vnode_mount(ap->a_vp));
	struct vnode_attr *vap = ap->a_vap;
	enum vtype type = procfs_type(node->kind);
	mode_t mode = type == VDIR ? 0555 : (type == VLNK ? 0777 : 0444);
	uid_t uid = 0;
	gid_t gid = 0;
	if (procfs_is_pid(node->kind) && !procfs_pid_owner(node->pid, &uid, &gid)) return ENOENT;
	VATTR_RETURN(vap, va_type, type);
	VATTR_RETURN(vap, va_mode, mode);
	VATTR_RETURN(vap, va_nlink, type == VDIR ? 2 : 1);
	VATTR_RETURN(vap, va_uid, uid);
	VATTR_RETURN(vap, va_gid, gid);
	VATTR_RETURN(vap, va_fileid, procfs_ino(node->kind, node->pid));
	VATTR_RETURN(vap, va_parentid, procfs_ino(procfs_parent(node->kind), node->pid));
	/* Linux proc files advertise zero bytes and generate their text on read. */
	VATTR_RETURN(vap, va_data_size, 0);
	VATTR_RETURN(vap, va_total_size, 0);
	VATTR_RETURN(vap, va_data_alloc, 0);
	VATTR_RETURN(vap, va_total_alloc, 0);
	VATTR_RETURN(vap, va_iosize, PAGE_SIZE);
	VATTR_RETURN(vap, va_flags, 0);
	VATTR_RETURN(vap, va_access_time, pm->mounted);
	VATTR_RETURN(vap, va_modify_time, pm->mounted);
	VATTR_RETURN(vap, va_change_time, pm->mounted);
	VATTR_RETURN(vap, va_create_time, pm->mounted);
	return 0;
}
static int
procfs_render_read(enum dreamy_proc_kind kind, pid_t pid, uio_t uio, vfs_context_t context)
{
	char *buffer;
	size_t length = 0, count;
	off_t offset = uio_offset(uio);
	int error;
	if (offset < 0) return EINVAL;
	if (uio_resid(uio) == 0) return 0;
	buffer = kalloc_data(DREAMY_PROCFS_TEXT_MAX, Z_WAITOK | Z_ZERO);
	if (!buffer) return ENOMEM;
	error = dreamy_procfs_render(kind, pid, buffer, DREAMY_PROCFS_TEXT_MAX, &length, context);
	if (!error && length > DREAMY_PROCFS_TEXT_MAX) error = EOVERFLOW;
	if (!error && (uint64_t)offset < length) {
		count = MIN(length - (size_t)offset, (size_t)uio_resid(uio));
		error = uiomove(buffer + (size_t)offset, (int)count, uio);
	}
	kfree_data(buffer, DREAMY_PROCFS_TEXT_MAX);
	return error;
}
static int
procfs_read(struct vnop_read_args *ap)
{
	struct procfs_node *node = vnode_fsnode(ap->a_vp);
	if (procfs_type(node->kind) != VREG)
		return procfs_type(node->kind) == VDIR ? EISDIR : EINVAL;
	return procfs_render_read(node->kind, node->pid, ap->a_uio, ap->a_context);
}
static int
procfs_readlink(struct vnop_readlink_args *ap)
{
	struct procfs_node *node = vnode_fsnode(ap->a_vp);
	if (node->kind == PROC_SELF || node->kind == PROC_THREADSELF) {
		char target[24];
		int length = snprintf(target, sizeof(target), "%d", proc_pid(vfs_context_proc(ap->a_context)));
		return uiomove(target, MIN(length, uio_resid(ap->a_uio)), ap->a_uio);
	}
	if (procfs_type(node->kind) != VLNK) return EINVAL;
	return procfs_render_read(node->kind, node->pid, ap->a_uio, ap->a_context);
}
/* PID cookies leave a fixed slot for every possible PID, so directory
 * changes cannot shift a later entry behind a reader's offset. */
static int
procfs_emit(uio_t uio, const char *name, enum dreamy_proc_kind kind,
    pid_t pid, off_t cookie, int flags, int *count)
{
	union {
		struct procfs_dirent short_entry;
		struct direntry extended;
	} record;
	size_t length = strlen(name);
	size_t record_size;
	uint8_t type = procfs_type(kind) == VDIR ? DT_DIR :
	    (procfs_type(kind) == VLNK ? DT_LNK : DT_REG);
	off_t next = cookie + PROCFS_DIRSIZ(length);
	int error;
	if (cookie < uio_offset(uio)) return 0;
	bzero(&record, sizeof(record));
	if (flags & VNODE_READDIR_EXTENDED) {
		struct direntry *d = &record.extended;
		record_size = PROCFS_DIRSIZ64(length);
		d->d_ino = procfs_ino(kind, pid);
		d->d_seekoff = next;
		d->d_reclen = (uint16_t)record_size;
		d->d_namlen = (uint16_t)length;
		d->d_type = type;
		memcpy(d->d_name, name, length + 1);
	} else {
		struct procfs_dirent *d = &record.short_entry;
		record_size = PROCFS_DIRSIZ(length);
		d->d_ino = procfs_ino(kind, pid);
		d->d_reclen = (uint16_t)record_size;
		d->d_namlen = (uint8_t)length;
		d->d_type = type;
		memcpy(d->d_name, name, length + 1);
	}
	if (uio_resid(uio) < record_size) return EJUSTRETURN;
	uio_setoffset(uio, cookie);
	error = uiomove((caddr_t)&record, (int)record_size, uio);
	if (error) { uio_setoffset(uio, cookie); return error; }
	/* Cookies retain the short-format byte positions in both interfaces. */
	uio_setoffset(uio, next);
	(*count)++;
	return 0;
}
static int
procfs_readdir(struct vnop_readdir_args *ap)
{
	struct procfs_node *dir = vnode_fsnode(ap->a_vp);
	const struct procfs_entry *entries;
	uio_t uio = ap->a_uio;
	off_t cookie = 0;
	size_t count, i;
	uint8_t *pids = NULL;
	int error = 0, emitted = 0, eof = 0;
	if (ap->a_numdirent) *ap->a_numdirent = 0;
	if (ap->a_eofflag) *ap->a_eofflag = 0;
	if ((ap->a_flags & VNODE_READDIR_REQSEEKOFF) &&
	    !(ap->a_flags & VNODE_READDIR_EXTENDED)) return EINVAL;
	if (procfs_type(dir->kind) != VDIR) return ENOTDIR;
	if (uio_offset(uio) < 0) return EINVAL;
	if (procfs_is_pid(dir->kind) && !procfs_pid_exists(dir->pid)) return ENOENT;
	error = procfs_emit(uio, ".", dir->kind, dir->pid, cookie, ap->a_flags, &emitted);
	if (error) goto out;
	cookie += PROCFS_DIRSIZ(1);
	error = procfs_emit(uio, "..", procfs_parent(dir->kind), 0, cookie, ap->a_flags, &emitted);
	if (error) goto out;
	cookie += PROCFS_DIRSIZ(2);
	entries = procfs_entries(dir->kind, &count);
	for (i = 0; i < count; i++) {
		error = procfs_emit(uio, entries[i].name, entries[i].kind,
		    dir->pid, cookie, ap->a_flags, &emitted);
		if (error) goto out;
		cookie += PROCFS_DIRSIZ(strlen(entries[i].name));
	}
	if (dir->kind == PROC_ROOT) {
		proc_t p;
		pid_t pid;
		pids = kalloc_data(PROCFS_PIDSET_SIZE, Z_WAITOK | Z_ZERO);
		if (!pids) { error = ENOMEM; goto out; }
		/* No allocation, copyout or sleeping operation under the list lock. */
		proc_list_lock();
		ALLPROC_FOREACH(p) {
			pid = p->p_pid;
			if (pid > 0 && pid <= PID_MAX) pids[(unsigned int)pid / 8] |= 1U << (pid & 7);
		}
		ZOMBPROC_FOREACH(p) {
			pid = p->p_pid;
			if (pid > 0 && pid <= PID_MAX) pids[(unsigned int)pid / 8] |= 1U << (pid & 7);
		}
		proc_list_unlock();
		for (pid = 1; pid <= PID_MAX; pid++) {
			char name[16];
			if (!(pids[(unsigned int)pid / 8] & (1U << (pid & 7)))) continue;
			cookie = PROCFS_PID_COOKIE_BASE + (off_t)pid * PROCFS_PID_COOKIE_STRIDE;
			snprintf(name, sizeof(name), "%d", pid);
			error = procfs_emit(uio, name, PROC_PIDDIR, pid, cookie, ap->a_flags, &emitted);
			if (error) goto out;
		}
		/* EOF lies beyond every PID slot, including currently vacant ones. */
		uio_setoffset(uio, PROCFS_PID_COOKIE_BASE + (off_t)(PID_MAX + 1) * PROCFS_PID_COOKIE_STRIDE);
	}
	eof = 1;
out:
	if (pids) kfree_data(pids, PROCFS_PIDSET_SIZE);
	if (error == EJUSTRETURN) error = emitted ? 0 : EINVAL;
	if (ap->a_numdirent) *ap->a_numdirent = emitted;
	if (ap->a_eofflag) *ap->a_eofflag = eof;
	return error;
}
static int
procfs_open(struct vnop_open_args *ap)
{
	struct procfs_node *node = vnode_fsnode(ap->a_vp);
	if (ap->a_mode & FWRITE) return EROFS;
	return procfs_is_pid(node->kind) && !procfs_pid_exists(node->pid) ? ENOENT : 0;
}
static int
procfs_access(struct vnop_access_args *ap)
{
	return (ap->a_action & KAUTH_VNODE_WRITE_RIGHTS) ? EROFS : 0;
}
static int procfs_readonly(__unused void *ap) { return EROFS; }
static int procfs_noop(__unused void *ap) { return 0; }
static int procfs_ioctl(__unused void *ap) { return ENOTTY; }
static int procfs_select(__unused void *ap) { return 1; }
static int
procfs_inactive(struct vnop_inactive_args *ap)
{
	struct procfs_node *node = vnode_fsnode(ap->a_vp);
	if (node && node->kind != PROC_ROOT) vnode_recycle(ap->a_vp);
	return 0;
}
static int
procfs_reclaim(struct vnop_reclaim_args *ap)
{
	struct procfs_node *node = vnode_fsnode(ap->a_vp);
	if (node) {
		vnode_clearfsnode(ap->a_vp);
		kfree_type(struct procfs_node, node);
	}
	return 0;
}
static int
procfs_pathconf(struct vnop_pathconf_args *ap)
{
	switch (ap->a_name) {
	case _PC_LINK_MAX: *ap->a_retval = 1; break;
	case _PC_NAME_MAX: *ap->a_retval = NAME_MAX; break;
	case _PC_PATH_MAX: *ap->a_retval = PATH_MAX; break;
	case _PC_CHOWN_RESTRICTED: case _PC_NO_TRUNC:
	case _PC_CASE_SENSITIVE: case _PC_CASE_PRESERVING:
		*ap->a_retval = 1; break;
	default: return EINVAL;
	}
	return 0;
}
static int
procfs_vfs_getattr(__unused mount_t mp, struct vfs_attr *vap, __unused vfs_context_t context)
{
	VFSATTR_RETURN(vap, f_bsize, PAGE_SIZE);
	VFSATTR_RETURN(vap, f_iosize, PAGE_SIZE);
	VFSATTR_RETURN(vap, f_blocks, 0);
	VFSATTR_RETURN(vap, f_bfree, 0);
	VFSATTR_RETURN(vap, f_bavail, 0);
	VFSATTR_RETURN(vap, f_bused, 0);
	VFSATTR_RETURN(vap, f_files, 0);
	VFSATTR_RETURN(vap, f_ffree, 0);
	VFSATTR_RETURN(vap, f_fssubtype, 0);
	if (VFSATTR_IS_ACTIVE(vap, f_vol_name)) {
		strlcpy(vap->f_vol_name, "proc", MAXPATHLEN);
		VFSATTR_SET_SUPPORTED(vap, f_vol_name);
	}
	return 0;
}
static int
procfs_sync(__unused mount_t mp, __unused int waitfor, __unused vfs_context_t context)
{
	return 0;
}
static int procfs_init(__unused struct vfsconf *conf) { return 0; }
static int
procfs_vget(mount_t mp, ino64_t ino, vnode_t *vpp, vfs_context_t context)
{
	enum dreamy_proc_kind kind;
	pid_t pid = 0;
	*vpp = NULL;
	if (ino >= PROCFS_INO_BASE) {
		ino -= PROCFS_INO_BASE;
		pid = (pid_t)(ino / PROCFS_INO_STRIDE);
		kind = (enum dreamy_proc_kind)(ino % PROCFS_INO_STRIDE);
		if ((ino / PROCFS_INO_STRIDE) > PID_MAX || pid <= 0 ||
		    kind > PROC_PID_CWD || !procfs_is_pid(kind) || !procfs_pid_exists(pid)) return ENOENT;
	} else {
		if (ino < 2 || ino > PROC_THREADSELF + 2) return ENOENT;
		kind = (enum dreamy_proc_kind)(ino - 2);
		if (procfs_is_pid(kind)) return ENOENT;
	}
	if (kind == PROC_ROOT) return procfs_root(mp, vpp, context);
	return procfs_new_vnode(mp, kind, pid, NULL, NULL, vpp);
}
struct vfsops procfs_vfsops = {
	.vfs_mount = procfs_mount,
	.vfs_unmount = procfs_unmount,
	.vfs_root = procfs_root,
	.vfs_getattr = procfs_vfs_getattr,
	.vfs_sync = procfs_sync,
	.vfs_vget = procfs_vget,
	.vfs_init = procfs_init,
};
static const struct vnodeopv_entry_desc procfs_vnodeop_entries[] = {
	{ &vnop_default_desc, (VOPFUNC)vn_default_error },
	{ &vnop_lookup_desc, (VOPFUNC)procfs_lookup },
	{ &vnop_create_desc, (VOPFUNC)procfs_readonly },
	{ &vnop_open_desc, (VOPFUNC)procfs_open },
	{ &vnop_close_desc, (VOPFUNC)procfs_noop },
	{ &vnop_access_desc, (VOPFUNC)procfs_access },
	{ &vnop_getattr_desc, (VOPFUNC)procfs_getattr },
	{ &vnop_setattr_desc, (VOPFUNC)procfs_readonly },
	{ &vnop_read_desc, (VOPFUNC)procfs_read },
	{ &vnop_write_desc, (VOPFUNC)procfs_readonly },
	{ &vnop_ioctl_desc, (VOPFUNC)procfs_ioctl },
	{ &vnop_select_desc, (VOPFUNC)procfs_select },
	{ &vnop_mknod_desc, (VOPFUNC)procfs_readonly },
	{ &vnop_fsync_desc, (VOPFUNC)procfs_noop },
	{ &vnop_remove_desc, (VOPFUNC)procfs_readonly },
	{ &vnop_link_desc, (VOPFUNC)procfs_readonly },
	{ &vnop_rename_desc, (VOPFUNC)procfs_readonly },
	{ &vnop_renamex_desc, (VOPFUNC)procfs_readonly },
	{ &vnop_mkdir_desc, (VOPFUNC)procfs_readonly },
	{ &vnop_rmdir_desc, (VOPFUNC)procfs_readonly },
	{ &vnop_symlink_desc, (VOPFUNC)procfs_readonly },
	{ &vnop_readdir_desc, (VOPFUNC)procfs_readdir },
	{ &vnop_readlink_desc, (VOPFUNC)procfs_readlink },
	{ &vnop_inactive_desc, (VOPFUNC)procfs_inactive },
	{ &vnop_reclaim_desc, (VOPFUNC)procfs_reclaim },
	{ &vnop_pathconf_desc, (VOPFUNC)procfs_pathconf },
	{ NULL, NULL },
};
const struct vnodeopv_desc procfs_vnodeop_opv_desc = {
	.opv_desc_vector_p = &procfs_vnodeop_p,
	.opv_desc_ops = procfs_vnodeop_entries,
};
