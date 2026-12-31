/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef _DREAMY_PROCFS_H_
#define _DREAMY_PROCFS_H_
#include <sys/types.h>
#include <sys/vnode.h>
#include <sys/mount.h>

enum dreamy_proc_kind {
	PROC_ROOT, PROC_PIDDIR,
	PROC_STAT, PROC_MEMINFO, PROC_CPUINFO, PROC_UPTIME, PROC_LOADAVG,
	PROC_VERSION, PROC_MOUNTS, PROC_FILESYSTEMS, PROC_VMSTAT,
	PROC_NETDIR, PROC_NETDEV, PROC_SYSDIR, PROC_KERNELDIR, PROC_OSRELEASE,
	PROC_SELF, PROC_THREADSELF,
	PROC_PID_STAT, PROC_PID_STATM, PROC_PID_STATUS, PROC_PID_CMDLINE,
	PROC_PID_COMM, PROC_PID_MAPS, PROC_PID_IO, PROC_PID_EXE, PROC_PID_CWD
};

#define DREAMY_PROCFS_TEXT_MAX (128U * 1024U)

/* Link targets have no trailing newline. Set *length to the bytes produced. */
int dreamy_procfs_render(enum dreamy_proc_kind kind, pid_t pid, char *buffer,
    size_t capacity, size_t *length, vfs_context_t context);
extern struct vfsops procfs_vfsops;
extern const struct vnodeopv_desc procfs_vnodeop_opv_desc;
#endif
