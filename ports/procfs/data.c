/* Linux procfs text ABI backed by XNU's live kernel accounting. */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/proc_internal.h>
#include <sys/mount_internal.h>
#include <sys/kernel.h>
#include <sys/time.h>
#include <sys/sysctl.h>
#include <kern/host.h>
#include <kern/processor.h>
#include <mach/host_info.h>
#include <mach/processor_info.h>
#include <mach/vm_statistics.h>
#include <mach/vm_param.h>
#include <i386/cpuid.h>
#include <net/kpi_interface.h>
#include <libkern/libkern.h>
#include <stdarg.h>
#include "procfs.h"

extern kern_return_t processor_info(processor_t, processor_flavor_t, host_t *,
    processor_info_t, mach_msg_type_number_t *);
/* The processor slots are permanent after early CPU enumeration. */
extern processor_t processor_array[];
extern int dreamy_procfs_process(enum dreamy_proc_kind, pid_t, char *, size_t,
    size_t *, vfs_context_t);

struct proc_text {
    char *buf;
    size_t capacity, length;
    int error;
};

static void
append(struct proc_text *t, const char *format, ...)
{
    va_list args;
    int n;
    if (t->error) return;
    va_start(args, format);
    n = vsnprintf(t->buf + t->length, t->capacity - t->length, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= t->capacity - t->length) {
        t->error = EOVERFLOW;
        return;
    }
    t->length += (size_t)n;
}

static unsigned
cpu_count(void)
{
    return processor_count;
}

/* processor_info returns Mach clock ticks. Linux procfs uses USER_HZ=100. */
static void
cpu_ticks(unsigned cpu, uint64_t ticks[4])
{
    processor_cpu_load_info_data_t info;
    mach_msg_type_number_t count = PROCESSOR_CPU_LOAD_INFO_COUNT;
    host_t host;
    bzero(&info, sizeof(info));
    if (processor_info(processor_array[cpu], PROCESSOR_CPU_LOAD_INFO, &host,
        (processor_info_t)&info, &count) != KERN_SUCCESS) return;
    for (unsigned i = 0; i < 4; i++)
        ticks[i] = (uint64_t)info.cpu_ticks[i] * 100 / (unsigned)hz;
}

static void
print_cpu(struct proc_text *t, const char *name, uint64_t ticks[4])
{
    append(t, "%s %llu %llu %llu %llu 0 0 0 0 0 0\n", name,
        ticks[CPU_STATE_USER], ticks[CPU_STATE_NICE],
        ticks[CPU_STATE_SYSTEM], ticks[CPU_STATE_IDLE]);
}

struct process_counts { unsigned all, runnable; pid_t last; };
static int
count_process(proc_t p, void *arg)
{
    struct process_counts *c = arg;
    c->all++;
    if (p->p_stat == SRUN) c->runnable++;
    if (proc_pid(p) > c->last) c->last = proc_pid(p);
    return PROC_RETURNED;
}

static void
stat_text(struct proc_text *t)
{
    uint64_t sum[4] = {0};
    unsigned n = cpu_count();
    struct process_counts c = {0};
    for (unsigned i = 0; i < n; i++) {
        uint64_t ticks[4] = {0};
        cpu_ticks(i, ticks);
        for (unsigned j = 0; j < 4; j++) sum[j] += ticks[j];
    }
    print_cpu(t, "cpu", sum);
    for (unsigned i = 0; i < n; i++) {
        uint64_t ticks[4] = {0};
        char name[24];
        cpu_ticks(i, ticks);
        snprintf(name, sizeof(name), "cpu%u", i);
        print_cpu(t, name, ticks);
    }
    proc_iterate(PROC_ALLPROCLIST, count_process, &c, NULL, NULL);
    /* XNU has no equivalent Linux interrupt classes or I/O-wait accounting. */
    append(t, "btime %llu\nprocs_running %u\nprocs_blocked 0\n",
        (uint64_t)boottime_sec(), c.runnable);
}

static void
memory_text(struct proc_text *t, int vmstat)
{
    vm_statistics64_data_t v;
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    uint64_t kb = PAGE_SIZE / 1024;
    uint64_t free_pages, available;
    bzero(&v, sizeof(v));
    if (vm_stats(&v, &count) != KERN_SUCCESS) { t->error = EIO; return; }
    if (vmstat) {
        append(t, "pswpin %llu\npswpout %llu\npgpgin %llu\npgpgout %llu\n"
            "pgfault %llu\npgmajfault %llu\n", v.swapins, v.swapouts,
            v.pageins * kb, v.pageouts * kb, v.faults, v.pageins);
        return;
    }
    free_pages = v.free_count >= v.speculative_count ?
        v.free_count - v.speculative_count : 0;
    available = ((uint64_t)v.free_count + v.inactive_count) * kb;
    if (available > max_mem / 1024) available = max_mem / 1024;
    /* Keep libgtop's required keys inside its 1023-byte read window.
     * Linux-only allocator/shared-memory classes have no equivalent here.
     * Available is a conservative free + inactive reclaimable estimate. */
    append(t, "MemTotal: %llu kB\nMemFree: %llu kB\nMemAvailable: %llu kB\n"
        "Buffers: 0 kB\nCached: %llu kB\nShmem: 0 kB\nSlab: 0 kB\n"
        "SwapTotal: 0 kB\nSwapFree: 0 kB\n"
        "Active: %llu kB\nInactive: %llu kB\nUnevictable: %llu kB\n"
        "AnonPages: %llu kB\nPageTables: 0 kB\n"
        "SReclaimable: 0 kB\nSUnreclaim: 0 kB\n"
        "Compressed: %llu kB\n",
        max_mem / 1024, free_pages * kb, available,
        (uint64_t)v.external_page_count * kb,
        (uint64_t)v.active_count * kb, (uint64_t)v.inactive_count * kb,
        (uint64_t)v.wire_count * kb, (uint64_t)v.internal_page_count * kb,
        (uint64_t)v.compressor_page_count * kb);
}

static void
cpuinfo_text(struct proc_text *t)
{
    i386_cpu_info_t *info = cpuid_info();
    for (unsigned i = 0; i < cpu_count(); i++)
        append(t, "processor\t: %u\nvendor_id\t: %s\ncpu family\t: %u\n"
            "model\t\t: %u\nmodel name\t: %s\nstepping\t: %u\n"
            "cache_alignment\t: %u\naddress sizes\t: %u bits physical, %u bits virtual\n\n",
            i, info->cpuid_vendor, info->cpuid_family, info->cpuid_model,
            info->cpuid_brand_string, info->cpuid_stepping,
            info->cache_linesize, info->cpuid_address_bits_physical,
            info->cpuid_address_bits_virtual);
}

static void
escaped(struct proc_text *t, const char *s)
{
    for (; *s; s++) {
        if (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\\')
            append(t, "\\%03o", (unsigned char)*s);
        else append(t, "%c", *s);
    }
}

static int
mount_line(mount_t mp, void *arg)
{
    struct proc_text *t = arg;
    struct vfsstatfs *s = vfs_statfs(mp);
    escaped(t, s->f_mntfromname);
    append(t, " ");
    escaped(t, s->f_mntonname);
    append(t, " %s %s%s%s 0 0\n",
        !strcmp(s->f_fstypename, "procfs") ? "proc" : s->f_fstypename,
        (vfs_flags(mp) & MNT_RDONLY) ? "ro" : "rw",
        (vfs_flags(mp) & MNT_NOSUID) ? ",nosuid" : "",
        (vfs_flags(mp) & MNT_NOEXEC) ? ",noexec" : "");
    return t->error ? VFS_RETURNED_DONE : VFS_RETURNED;
}

static void
network_text(struct proc_text *t)
{
    ifnet_t *interfaces;
    uint32_t count;
    append(t, "Inter-|   Receive                                                |  Transmit\n"
        " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n");
    if (ifnet_list_get(IFNET_FAMILY_ANY, &interfaces, &count) != 0) return;
    for (uint32_t i = 0; i < count; i++) {
        struct ifnet_stats_param s;
        if (ifnet_stat(interfaces[i], &s)) continue;
        append(t, "%s%u: %llu %llu %llu %llu 0 0 0 %llu %llu %llu %llu 0 0 %llu 0 0\n",
            ifnet_name(interfaces[i]), ifnet_unit(interfaces[i]),
            s.bytes_in, s.packets_in, s.errors_in, s.dropped,
            s.multicasts_in, s.bytes_out, s.packets_out, s.errors_out, s.collisions);
    }
    ifnet_list_free(interfaces);
}

int
dreamy_procfs_render(enum dreamy_proc_kind kind, pid_t pid, char *buffer,
    size_t capacity, size_t *length, vfs_context_t context)
{
    struct proc_text t = { .buf = buffer, .capacity = capacity };
    struct timeval uptime;
    if (!capacity) return EINVAL;
    *length = 0;
    if (kind >= PROC_PID_STAT && kind <= PROC_PID_CWD)
        return dreamy_procfs_process(kind, pid, buffer, capacity, length, context);
    switch (kind) {
    case PROC_STAT: stat_text(&t); break;
    case PROC_MEMINFO: memory_text(&t, 0); break;
    case PROC_VMSTAT: memory_text(&t, 1); break;
    case PROC_CPUINFO: cpuinfo_text(&t); break;
    case PROC_UPTIME: {
        uint64_t idle = 0;
        microuptime(&uptime);
        for (unsigned i = 0; i < cpu_count(); i++) {
            uint64_t ticks[4] = {0};
            cpu_ticks(i, ticks); idle += ticks[CPU_STATE_IDLE];
        }
        append(&t, "%llu.%02u %llu.%02u\n", (uint64_t)uptime.tv_sec,
            (unsigned)(uptime.tv_usec / 10000), idle / 100, (unsigned)(idle % 100));
        break;
    }
    case PROC_LOADAVG: {
        struct process_counts c = {0};
        long scale = averunnable.fscale;
        if (scale <= 0) scale = 1;
        for (unsigned i = 0; i < 3; i++) {
            uint64_t v = (uint64_t)averunnable.ldavg[i] * 100 / scale;
            append(&t, "%llu.%02u ", v / 100, (unsigned)(v % 100));
        }
        proc_iterate(PROC_ALLPROCLIST, count_process, &c, NULL, NULL);
        append(&t, "%u/%u %d\n", c.runnable, c.all, c.last);
        break;
    }
    case PROC_VERSION:
        append(&t, "dreamyOS XNU 21.6.0 (Linux procfs ABI)\n"); break;
    case PROC_OSRELEASE: append(&t, "21.6.0-dreamyos\n"); break;
    case PROC_MOUNTS: vfs_iterate(0, mount_line, &t); break;
    case PROC_FILESYSTEMS:
        append(&t, "\txfs\nnodev\tdevfs\nnodev\tproc\n"); break;
    case PROC_NETDEV: network_text(&t); break;
    default: return EINVAL;
    }
    *length = t.length;
    return t.error;
}
