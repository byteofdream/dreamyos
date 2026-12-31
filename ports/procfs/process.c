/* Linux process information backed by XNU process, task, and VM accounting. */
#include "procfs.h"

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/time.h>
#include <sys/proc_internal.h>
#include <sys/resourcevar.h>
#include <sys/kauth.h>
#include <sys/filedesc.h>
#include <sys/vnode.h>
#include <sys/bsdtask_info.h>
#include <sys/proc_info.h>
#include <kern/task.h>
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <mach/thread_info.h>
#include <mach/vm_region.h>
#include <vm/vm_map.h>
#include <vm/vm_kern.h>
#include <libkern/libkern.h>
#include <stdarg.h>

#define LINUX_USER_HZ 100ULL

/* Kernel helpers also used by proc_info and the BSD resource accounting. */
extern int fill_task_io_rusage(task_t, rusage_info_current *);
extern kern_return_t copyinmap(vm_map_t, vm_map_offset_t, void *, vm_size_t);

struct process_output {
	char *data;
	size_t capacity;
	size_t used;
	int error;
};

static void process_printf(struct process_output *, const char *, ...) __printflike(2, 3);

static void
process_printf(struct process_output *out, const char *format, ...)
{
	va_list ap;
	int count;

	if (out->error != 0) {
		return;
	}
	va_start(ap, format);
	count = vsnprintf(out->data + out->used, out->capacity - out->used, format, ap);
	va_end(ap);
	if (count < 0 || (size_t)count >= out->capacity - out->used) {
		out->error = ENOSPC;
		return;
	}
	out->used += (size_t)count;
}

static uint64_t
process_ticks(uint64_t absolute)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(absolute, &ns);
	return ns / (NSEC_PER_SEC / LINUX_USER_HZ);
}

static uint64_t
process_timeval_ticks(struct timeval value)
{
	return (uint64_t)value.tv_sec * LINUX_USER_HZ +
	       (uint64_t)value.tv_usec / (USEC_PER_SEC / LINUX_USER_HZ);
}

/* Addresses, argument memory, paths, and I/O need Linux ptrace-style access. */
static int
process_sensitive_access(proc_t p, kauth_cred_t target, vfs_context_t ctx)
{
	kauth_cred_t caller = vfs_context_ucred(ctx);
	uid_t uid = kauth_cred_getuid(caller);
	gid_t gid = kauth_cred_getgid(caller);

	if (uid == 0 || p == vfs_context_proc(ctx)) {
		return 0;
	}
	if (proc_issetugid(p) || uid != kauth_cred_getruid(target) ||
	    uid != kauth_cred_getuid(target) || uid != kauth_cred_getsvuid(target) ||
	    gid != kauth_cred_getrgid(target) || gid != kauth_cred_getgid(target) ||
	    gid != kauth_cred_getsvgid(target)) {
		return EACCES;
	}
	return 0;
}

static char
process_state(int status, const struct proc_taskinfo_internal *task)
{
	switch (status) {
	case SZOMB: return 'Z';
	case SSTOP: return 'T';
	case SIDL: return 'I';
	case SRUN: return task->pti_numrunning > 0 ? 'R' : 'S';
	default: return 'S';
	}
}

static int
process_path(proc_t p, int cwd, struct process_output *out)
{
	vnode_t vp;
	int error, length;

	if (cwd) {
		/* The directory lock keeps the use reference alive during vnode_get. */
		proc_dirs_lock_shared(p);
		vp = p->p_fd.fd_cdir;
		error = vp == NULLVP ? ENOENT : vnode_getwithref(vp);
		proc_dirs_unlock_shared(p);
		if (error != 0) {
			return error;
		}
	} else {
		vp = proc_getexecutablevnode(p);
		if (vp == NULLVP) {
			return ENOENT;
		}
	}
	length = (int)MIN(out->capacity, (size_t)MAXPATHLEN);
	error = vn_getpath(vp, out->data, &length);
	vnode_put(vp);
	if (error == 0) {
		/* Linux readlink omits both the NUL terminator and a trailing newline. */
		out->used = strnlen(out->data, out->capacity);
	}
	return error;
}

static int
process_arguments(proc_t p, task_t task, struct process_output *out,
    char *elf_path, size_t elf_capacity)
{
	vm_map_t map;
	user_addr_t stack;
	size_t bytes, cursor, end, wordsize, executable = 0, original = 0;
	char *strings;
	int argc, error = 0;

	if (elf_path != NULL && elf_capacity != 0) elf_path[0] = 0;
	proc_lock(p);
	bytes = p->p_argslen;
	argc = p->p_argc;
	stack = p->user_stack;
	wordsize = proc_is64bit(p) ? sizeof(uint64_t) : sizeof(uint32_t);
	proc_unlock(p);
	if (argc <= 0 || stack == 0 || bytes == 0) {
		return 0;
	}
	if (bytes > ARG_MAX || bytes > stack) {
		return EIO;
	}
	map = get_task_map_reference(task);
	if (map == VM_MAP_NULL) {
		return ESRCH;
	}
	strings = kalloc_data(bytes, Z_WAITOK);
	if (strings == NULL) {
		vm_map_deallocate(map);
		return ENOMEM;
	}
	if (copyinmap(map, stack - bytes, strings, bytes) != KERN_SUCCESS) {
		error = EIO;
		goto done;
	}
	/* exec_copyout_strings starts with executable_path=..., pointer aligned.
	 * Round past that path to preserve even an empty argv[0]. Read argc strings
	 * only, so the adjacent environment and Apple strings cannot escape. */
	cursor = strnlen(strings, bytes);
	if (cursor == bytes) {
		error = EIO;
		goto done;
	}
	cursor = (cursor + 1 + wordsize - 1) & ~(wordsize - 1);
	end = cursor;
	for (int i = 0; i < argc; i++) {
		size_t length;
		if (i == 1) executable = end;
		if (i == 2) original = end;
		if (end >= bytes) {
			error = EIO;
			goto done;
		}
		length = strnlen(strings + end, bytes - end);
		if (length == bytes - end) {
			error = EIO;
			goto done;
		}
		end += length + 1;
	}
	/* exec_musl_imgact supplies launcher, ELF pathname, then the original
	 * complete argv. Expose the same argv seen by the running ELF program. */
	if (argc >= 2 &&
	    strcmp(strings, "executable_path=/usr/libexec/dreamy-musl") == 0 &&
	    strcmp(strings + cursor, "/usr/libexec/dreamy-musl") == 0) {
		if (elf_path != NULL && elf_capacity != 0 &&
		    strlcpy(elf_path, strings + executable, elf_capacity) >= elf_capacity) {
			error = ENAMETOOLONG;
			goto done;
		}
		cursor = argc > 2 ? original : end;
	}
	if (out == NULL) goto done;
	if (end - cursor > out->capacity) {
		error = ENOSPC;
		goto done;
	}
	memcpy(out->data, strings + cursor, end - cursor);
	out->used = end - cursor;
done:
	kfree_data(strings, bytes);
	vm_map_deallocate(map);
	return error;
}

static int
process_elf_path(proc_t p, task_t task, const char *executable,
    struct process_output *out, vfs_context_t ctx)
{
	uint64_t address = 0;
	const char *basename = strrchr(executable, '/');
	vnode_t vp, directory = NULLVP;
	int error, length;

	basename = basename == NULL ? executable : basename + 1;
	/* A file-backed executable mapping survives chdir and pathname changes.
	 * Prefer its vnode over resolving the launch pathname in the current cwd. */
	while (task != TASK_NULL) {
		struct proc_regioninfo_internal region;
		uintptr_t vnode_address = 0;
		uint32_t vid = 0;
		uint64_t next;
		char candidate[MAXPATHLEN];
		const char *name;

		bzero(&region, sizeof(region));
		if (fill_procregioninfo(task, address, &region, &vnode_address, &vid) == 0) break;
		next = region.pri_address + region.pri_size;
		if (region.pri_size == 0 || next <= address || next <= region.pri_address) break;
		address = next;
		if (!(region.pri_protection & VM_PROT_EXECUTE) || vnode_address == 0) continue;
		vp = (vnode_t)vnode_address;
		if (vnode_getwithvid(vp, vid) != 0) continue;
		length = sizeof(candidate);
		error = vn_getpath(vp, candidate, &length);
		vnode_put(vp);
		if (error != 0) continue;
		name = strrchr(candidate, '/');
		name = name == NULL ? candidate : name + 1;
		if ((executable[0] == '/' && strcmp(executable, candidate) == 0) ||
		    (executable[0] != '/' && strcmp(basename, name) == 0)) {
			if (strlcpy(out->data, candidate, out->capacity) >= out->capacity) return ENOSPC;
			out->used = strlen(out->data);
			return 0;
		}
	}
	if (executable[0] != '/') {
		proc_dirs_lock_shared(p);
		directory = p->p_fd.fd_cdir;
		error = directory == NULLVP ? ENOENT : vnode_getwithref(directory);
		proc_dirs_unlock_shared(p);
		if (error != 0) return error;
	}
	error = vnode_lookupat(executable, 0, &vp, ctx, directory);
	if (directory != NULLVP) vnode_put(directory);
	if (error != 0) return error;
	length = (int)MIN(out->capacity, (size_t)MAXPATHLEN);
	error = vn_getpath(vp, out->data, &length);
	vnode_put(vp);
	if (error == 0) out->used = strnlen(out->data, out->capacity);
	return error;
}

static int
process_maps(task_t task, struct process_output *out, vfs_context_t ctx)
{
	uint64_t address = 0;
	char *path = kalloc_data(MAXPATHLEN, Z_WAITOK);

	if (path == NULL) {
		return ENOMEM;
	}
	while (out->error == 0) {
		struct proc_regioninfo_internal region;
		uintptr_t vnode_address = 0;
		uint32_t vid = 0, device = 0;
		uint64_t inode = 0, next;
		char share;

		bzero(&region, sizeof(region));
		if (fill_procregioninfo(task, address, &region, &vnode_address, &vid) == 0) {
			break;
		}
		next = region.pri_address + region.pri_size;
		if (region.pri_size == 0 || next <= address || next <= region.pri_address) {
			break;
		}
		path[0] = 0;
		if (vnode_address != 0) {
			vnode_t vp = (vnode_t)vnode_address;
			if (vnode_getwithvid(vp, vid) == 0) {
				struct vnode_attr attr;
				int length = MAXPATHLEN;
				VATTR_INIT(&attr);
				VATTR_WANTED(&attr, va_fileid);
				VATTR_WANTED(&attr, va_fsid);
				if (vnode_getattr(vp, &attr, ctx) == 0) {
					if (VATTR_IS_SUPPORTED(&attr, va_fileid)) inode = attr.va_fileid;
					if (VATTR_IS_SUPPORTED(&attr, va_fsid)) device = attr.va_fsid;
				}
				if (vn_getpath(vp, path, &length) != 0) path[0] = 0;
				vnode_put(vp);
			}
		}
		share = ((region.pri_flags & PROC_REGION_SHARED) != 0 ||
		    region.pri_share_mode == SM_SHARED || region.pri_share_mode == SM_TRUESHARED ||
		    region.pri_share_mode == SM_SHARED_ALIASED) ? 's' : 'p';
		process_printf(out, "%016llx-%016llx %c%c%c%c %08llx %02x:%02x %llu",
		    region.pri_address, next,
		    region.pri_protection & VM_PROT_READ ? 'r' : '-',
		    region.pri_protection & VM_PROT_WRITE ? 'w' : '-',
		    region.pri_protection & VM_PROT_EXECUTE ? 'x' : '-',
		    share, region.pri_offset, (unsigned)major(device),
		    (unsigned)minor(device), inode);
		if (path[0] != 0) {
			process_printf(out, " ");
			for (size_t i = 0; path[i] != 0; i++) {
				if (path[i] == '\n') process_printf(out, "\\012");
				else process_printf(out, "%c", path[i]);
			}
		} else if (region.pri_flags & PROC_REGION_SUBMAP) {
			/* XNU reports shared-cache submaps as aggregate ranges. */
			process_printf(out, " [submap]");
		}
		process_printf(out, "\n");
		address = next;
	}
	kfree_data(path, MAXPATHLEN);
	return out->error;
}

int
dreamy_procfs_process(enum dreamy_proc_kind kind, pid_t pid, char *buf,
    size_t capacity, size_t *length, vfs_context_t ctx)
{
	struct process_output out = { buf, capacity, 0, 0 };
	struct proc_taskinfo_internal info;
	struct rusage children, usage;
	kauth_cred_t cred;
	proc_t p;
	task_t task = TASK_NULL;
	struct pgrp *group;
	char comm[MAXCOMLEN + 1], elf_path[MAXPATHLEN], state;
	pid_t ppid, pgrp, session, tpgid = -1;
	uint64_t start = 0, rsslimit;
	dev_t tty = NODEV;
	int status, nice, fdsize, mask, error = 0, zombie = 0;

	if (length == NULL || buf == NULL || capacity == 0) return EINVAL;
	*length = 0;
	p = proc_find(pid);
	if (p == PROC_NULL) {
		p = proc_find_zombref(pid);
		zombie = 1;
	}
	if (p == PROC_NULL) return ENOENT;
	cred = kauth_cred_proc_ref(p);
	if (kind == PROC_PID_CMDLINE || kind == PROC_PID_MAPS || kind == PROC_PID_IO ||
	    kind == PROC_PID_EXE || kind == PROC_PID_CWD) {
		error = process_sensitive_access(p, cred, ctx);
		if (error != 0) goto done;
	}
	if (kind == PROC_PID_CWD) {
		error = process_path(p, 1, &out);
		goto done;
	}
	bzero(&info, sizeof(info));
	bzero(&children, sizeof(children));
	bzero(&usage, sizeof(usage));
	proc_lock(p);
	status = p->p_stat;
	ppid = p->p_ppid;
	nice = p->p_nice;
	memcpy(comm, p->p_comm, MAXCOMLEN);
	comm[MAXCOMLEN] = 0;
	if (p->p_stats != NULL) {
		children = p->p_stats->p_cru;
		usage = p->p_stats->p_ru;
		start = p->p_stats->ps_start;
	}
	if (!zombie && p->task != TASK_NULL) {
		task = p->task;
		task_reference(task);
	}
	proc_unlock(p);
	elf_path[0] = 0;
	if (task != TASK_NULL && (strcmp(comm, "dreamy-musl") == 0 ||
	    kind == PROC_PID_CMDLINE || kind == PROC_PID_EXE)) {
		error = process_arguments(p, task, kind == PROC_PID_CMDLINE ? &out : NULL,
		    elf_path, sizeof(elf_path));
		if (kind == PROC_PID_CMDLINE || (kind == PROC_PID_EXE && error != 0)) goto done;
		/* A process can overwrite argv. Keep its kernel name if parsing fails. */
		error = 0;
	}
	if (elf_path[0] != 0 && strcmp(comm, "dreamy-musl") == 0) {
		const char *name = strrchr(elf_path, '/');
		strlcpy(comm, name == NULL ? elf_path : name + 1, sizeof(comm));
	}
	if (kind == PROC_PID_EXE) {
		error = elf_path[0] != 0 ? process_elf_path(p, task, elf_path, &out, ctx) :
		    process_path(p, 0, &out);
		goto done;
	}
	if (kind == PROC_PID_COMM) {
		process_printf(&out, "%s\n", comm);
		goto done;
	}
	if (kind == PROC_PID_CMDLINE) {
		goto done;
	}
	if (kind == PROC_PID_MAPS) {
		error = task == TASK_NULL ? 0 : process_maps(task, &out, ctx);
		goto done;
	}
	if (kind == PROC_PID_IO) {
		uint64_t read = 0, written = 0;
		if (task != TASK_NULL) {
			rusage_info_current io;
			bzero(&io, sizeof(io));
			fill_task_io_rusage(task, &io);
			read = io.ri_diskio_bytesread;
			written = io.ri_diskio_byteswritten;
		}
		/* XNU does not retain Linux character counts, read/write syscall counts,
		 * or cancelled writes. Disk bytes use the same counters as proc rusage. */
		process_printf(&out, "rchar: 0\nwchar: 0\nsyscr: 0\nsyscw: 0\n"
		    "read_bytes: %llu\nwrite_bytes: %llu\ncancelled_write_bytes: 0\n", read, written);
		goto done;
	}
	if (task != TASK_NULL) fill_taskprocinfo(task, &info);
	state = process_state(status, &info);
	pgrp = proc_pgrpid(p);
	session = proc_sessionid(p);
	if ((group = proc_pgrp(p, NULL)) != PGRP_NULL) {
		session_lock(group->pg_session);
		tty = group->pg_session->s_ttydev;
		if (tty != NODEV) tpgid = group->pg_session->s_ttypgrpid;
		session_unlock(group->pg_session);
		pgrp_rele(group);
	}
	if (kind == PROC_PID_STAT) {
		uint64_t faults = (uint32_t)info.pti_faults;
		uint64_t pageins = (uint32_t)info.pti_pageins;
		uint64_t ttydev = tty == NODEV ? 0 :
		    (((uint64_t)major(tty) << 8) | (minor(tty) & 0xff) |
		    ((uint64_t)(minor(tty) & ~0xffU) << 12));
		rsslimit = (uint64_t)proc_limitgetcur(p, RLIMIT_RSS);
		if (rsslimit == RLIM_INFINITY) rsslimit = UINT64_MAX;
		/* Fields 1-24 use Linux USER_HZ and page units. XNU pageins provide
		 * the closest available major-fault count. Linux-only address, signal,
		 * scheduler CPU, swap, and guest-time fields are unavailable (zero). */
		process_printf(&out, "%d (%s) %c %d %d %d %llu %d 0 %llu %ld %llu %ld "
		    "%llu %llu %llu %llu %d %d %d 0 %llu %llu %llu %llu "
		    "0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n",
		    pid, comm, state, ppid, pgrp, session, ttydev, tpgid,
		    faults > pageins ? faults - pageins : 0, children.ru_minflt,
		    pageins, children.ru_majflt, process_ticks(info.pti_total_user),
		    process_ticks(info.pti_total_system), process_timeval_ticks(children.ru_utime),
		    process_timeval_ticks(children.ru_stime), 20 + nice, nice, info.pti_threadnum,
		    process_ticks(start), info.pti_virtual_size, info.pti_resident_size / PAGE_SIZE,
		    rsslimit);
	} else if (kind == PROC_PID_STATM) {
		/* Shared/text/data residency has no equivalent task aggregate in XNU. */
		process_printf(&out, "%llu %llu 0 0 0 0 0\n",
		    info.pti_virtual_size / PAGE_SIZE, info.pti_resident_size / PAGE_SIZE);
	} else if (kind == PROC_PID_STATUS) {
		gid_t groups[NGROUPS];
		size_t count = NGROUPS;
		const char *description = state == 'R' ? "running" : state == 'T' ?
		    "stopped" : state == 'Z' ? "zombie" : state == 'I' ? "idle" : "sleeping";
		for (size_t i = 0; comm[i] != 0; i++) {
			if (comm[i] == '\n' || comm[i] == '\t') comm[i] = ' ';
		}
		proc_fdlock(p);
		fdsize = p->p_fd.fd_nfiles;
		mask = p->p_fd.fd_cmask;
		proc_fdunlock(p);
		process_printf(&out, "Name:\t%s\nUmask:\t%04o\nState:\t%c (%s)\n"
		    "Tgid:\t%d\nNgid:\t0\nPid:\t%d\nPPid:\t%d\nTracerPid:\t0\n"
		    "Uid:\t%u\t%u\t%u\t%u\nGid:\t%u\t%u\t%u\t%u\n",
		    comm, mask, state, description, pid, pid, ppid,
		    kauth_cred_getruid(cred), kauth_cred_getuid(cred),
		    kauth_cred_getsvuid(cred), kauth_cred_getuid(cred),
		    kauth_cred_getrgid(cred), kauth_cred_getgid(cred),
		    kauth_cred_getsvgid(cred), kauth_cred_getgid(cred));
		process_printf(&out, "FDSize:\t%d\nGroups:\t", fdsize);
		if (kauth_cred_getgroups(cred, groups, &count) == 0) {
			for (size_t i = 0; i < count; i++) process_printf(&out, "%u ", groups[i]);
		}
		process_printf(&out, "\nNStgid:\t%d\nNSpid:\t%d\nNSpgid:\t%d\nNSsid:\t%d\n"
		    "VmSize:\t%llu kB\nVmRSS:\t%llu kB\nThreads:\t%d\n"
		    "voluntary_ctxt_switches:\t%ld\nnonvoluntary_ctxt_switches:\t%ld\n",
		    pid, pid, pgrp, session, info.pti_virtual_size / 1024,
		    info.pti_resident_size / 1024, info.pti_threadnum, usage.ru_nvcsw,
		    info.pti_csw > usage.ru_nvcsw ? info.pti_csw - usage.ru_nvcsw : 0L);
	} else {
		error = EINVAL;
	}
done:
	if (task != TASK_NULL) task_deallocate(task);
	kauth_cred_unref(&cred);
	if (zombie) proc_drop_zombref(p);
	else proc_rele(p);
	if (error == 0) error = out.error;
	if (error == 0) *length = out.used;
	return error;
}
