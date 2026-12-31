/* Exercise the unmodified libgtop backend used by MATE System Monitor. */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysinfo.h>
#include <time.h>
#include <unistd.h>
#include <glibtop.h>
#include <glibtop/cpu.h>
#include <glibtop/mem.h>
#include <glibtop/netlist.h>
#include <glibtop/netload.h>
#include <glibtop/procargs.h>
#include <glibtop/proclist.h>
#include <glibtop/procmap.h>
#include <glibtop/procmem.h>
#include <glibtop/procstate.h>
#include <glibtop/proctime.h>
#include <glibtop/procuid.h>
#include <glibtop/uptime.h>

#define CHECK(expr) do { if (!(expr)) { \
    dprintf(2, "procfs-gtop-test: line %d failed: %s (errno %d)\n", __LINE__, #expr, errno); \
    _exit(1); \
} } while (0)
#define FLAG(index) (UINT64_C(1) << (index))
#define HAS(value, required) (((value).flags & (required)) == (required))

static void timeout(int sig)
{
    static const char message[] = "procfs-gtop-test: timed out\n";
    (void)sig;
    (void)write(2, message, sizeof message - 1);
    _exit(1);
}

static void test_system(void)
{
    glibtop_cpu cpu;
    glibtop_get_cpu(&cpu);
    CHECK(HAS(cpu, FLAG(GLIBTOP_CPU_TOTAL) | FLAG(GLIBTOP_CPU_USER) |
        FLAG(GLIBTOP_CPU_SYS) | FLAG(GLIBTOP_CPU_IDLE) |
        FLAG(GLIBTOP_CPU_FREQUENCY) | FLAG(GLIBTOP_XCPU_TOTAL)));
    CHECK(cpu.total > 0 && cpu.frequency == 100);
    CHECK(cpu.user <= cpu.total && cpu.sys <= cpu.total && cpu.idle <= cpu.total);
    long online = sysconf(_SC_NPROCESSORS_ONLN);
    CHECK(online > 0 && online <= GLIBTOP_NCPU);
    for (long i = 0; i < online; i++) CHECK(cpu.xcpu_total[i] > 0);

    glibtop_mem memory;
    glibtop_get_mem(&memory);
    CHECK(HAS(memory, FLAG(GLIBTOP_MEM_TOTAL) | FLAG(GLIBTOP_MEM_USED) | FLAG(GLIBTOP_MEM_FREE)));
    CHECK(memory.total > 0 && memory.free <= memory.total && memory.used == memory.total - memory.free);
    struct sysinfo info;
    CHECK(sysinfo(&info) == 0 && info.mem_unit > 0);
    CHECK(memory.total == (uint64_t)info.totalram * info.mem_unit);
    glibtop_uptime uptime;
    glibtop_get_uptime(&uptime);
    CHECK(HAS(uptime, FLAG(GLIBTOP_UPTIME_UPTIME) | FLAG(GLIBTOP_UPTIME_IDLETIME)));
    CHECK(uptime.uptime >= 0 && uptime.idletime >= 0);
    CHECK(uptime.uptime >= (double)info.uptime - 2 && uptime.uptime <= (double)info.uptime + 2);
    printf("procfs-gtop-test: %ld CPUs, memory and uptime OK\n", online);
}

static void test_process(int argc, char **argv)
{
    pid_t self = getpid();
    glibtop_proclist list;
    pid_t *pids = glibtop_get_proclist(&list, GLIBTOP_KERN_PROC_ALL, 0);
    CHECK(HAS(list, FLAG(GLIBTOP_PROCLIST_NUMBER) | FLAG(GLIBTOP_PROCLIST_TOTAL) | FLAG(GLIBTOP_PROCLIST_SIZE)));
    CHECK(pids && list.number > 0 && list.size == sizeof *pids && list.total == list.number * list.size);
    unsigned found = 0;
    for (guint64 i = 0; i < list.number; i++) if (pids[i] == self) found++;
    CHECK(found == 1);
    g_free(pids);

    glibtop_proc_time cpu;
    glibtop_get_proc_time(&cpu, self);
    CHECK(HAS(cpu, FLAG(GLIBTOP_PROC_TIME_START_TIME) | FLAG(GLIBTOP_PROC_TIME_RTIME) |
        FLAG(GLIBTOP_PROC_TIME_UTIME) | FLAG(GLIBTOP_PROC_TIME_STIME) | FLAG(GLIBTOP_PROC_TIME_FREQUENCY)));
    CHECK(cpu.frequency == 100 && cpu.rtime == cpu.utime + cpu.stime);
    time_t now = time(NULL);
    CHECK(now > 0 && cpu.start_time <= (guint64)now + 5 && cpu.start_time + 60 >= (guint64)now);

    glibtop_proc_mem memory;
    glibtop_get_proc_mem(&memory, self);
    CHECK(HAS(memory, FLAG(GLIBTOP_PROC_MEM_SIZE) | FLAG(GLIBTOP_PROC_MEM_RESIDENT) |
        FLAG(GLIBTOP_PROC_MEM_SHARE)));
    CHECK(memory.size > 0 && memory.vsize > 0);
    CHECK(memory.resident <= memory.size && memory.rss <= memory.vsize && memory.share <= memory.resident);

    glibtop_proc_uid identity;
    glibtop_get_proc_uid(&identity, self);
    CHECK(HAS(identity, FLAG(GLIBTOP_PROC_UID_UID) | FLAG(GLIBTOP_PROC_UID_EUID) |
        FLAG(GLIBTOP_PROC_UID_GID) | FLAG(GLIBTOP_PROC_UID_EGID) |
        FLAG(GLIBTOP_PROC_UID_PID) | FLAG(GLIBTOP_PROC_UID_PPID)));
    CHECK((uid_t)identity.uid == getuid() && (uid_t)identity.euid == geteuid());
    CHECK((gid_t)identity.gid == getgid() && (gid_t)identity.egid == getegid());
    CHECK(identity.pid == self && identity.ppid == getppid());

    glibtop_proc_state state;
    glibtop_get_proc_state(&state, self);
    CHECK(HAS(state, FLAG(GLIBTOP_PROC_STATE_CMD) | FLAG(GLIBTOP_PROC_STATE_STATE)));
    CHECK(state.cmd[0] && state.state);
    glibtop_proc_args command;
    char *args = glibtop_get_proc_args(&command, self, 0);
    CHECK(HAS(command, FLAG(GLIBTOP_PROC_ARGS_SIZE)) && args && command.size >= strlen(argv[0]));
    CHECK(!strncmp(args, argv[0], strlen(argv[0])));
    g_free(args);
    char **arguments = glibtop_get_proc_argv(&command, self, 0);
    CHECK(arguments);
    for (int i = 0; i < argc; i++) CHECK(arguments[i] && !strcmp(arguments[i], argv[i]));
    CHECK(!arguments[argc]);
    g_strfreev(arguments);
    puts("procfs-gtop-test: process list, times, memory, identity, state and arguments OK");
}

static void test_maps(void)
{
    glibtop_proc_map map;
    glibtop_map_entry *entries = glibtop_get_proc_map(&map, getpid());
    CHECK(HAS(map, FLAG(GLIBTOP_PROC_MAP_NUMBER) | FLAG(GLIBTOP_PROC_MAP_TOTAL) | FLAG(GLIBTOP_PROC_MAP_SIZE)));
    CHECK(entries && map.number > 0 && map.size == sizeof *entries && map.total == map.number * map.size);
    int stack = 0, executable = 0;
    guint64 previous_end = 0;
    for (guint64 i = 0; i < map.number; i++) {
        glibtop_map_entry *entry = &entries[i];
        CHECK(HAS(*entry, FLAG(GLIBTOP_MAP_ENTRY_START) | FLAG(GLIBTOP_MAP_ENTRY_END) | FLAG(GLIBTOP_MAP_ENTRY_PERM)));
        CHECK(entry->start < entry->end && entry->start >= previous_end);
        previous_end = entry->end;
        if (entry->start <= (uintptr_t)&map && entry->end > (uintptr_t)&map) {
            CHECK(entry->perm & GLIBTOP_MAP_PERM_READ);
            CHECK(entry->perm & GLIBTOP_MAP_PERM_WRITE);
            stack++;
        }
        if (entry->perm & GLIBTOP_MAP_PERM_EXECUTE) executable++;
    }
    CHECK(stack == 1 && executable > 0);
    g_free(entries);
    puts("procfs-gtop-test: process maps include the stack and executable memory OK");
}

static void test_network(void)
{
    glibtop_netlist list;
    char **interfaces = glibtop_get_netlist(&list);
    CHECK(HAS(list, FLAG(GLIBTOP_NETLIST_NUMBER)) && interfaces && list.number > 0);
    for (guint32 i = 0; i < list.number; i++) {
        CHECK(interfaces[i] && interfaces[i][0]);
        glibtop_netload load;
        glibtop_get_netload(&load, interfaces[i]);
        CHECK(HAS(load, FLAG(GLIBTOP_NETLOAD_BYTES_IN) | FLAG(GLIBTOP_NETLOAD_BYTES_OUT) |
            FLAG(GLIBTOP_NETLOAD_BYTES_TOTAL) | FLAG(GLIBTOP_NETLOAD_PACKETS_IN) |
            FLAG(GLIBTOP_NETLOAD_PACKETS_OUT) | FLAG(GLIBTOP_NETLOAD_PACKETS_TOTAL)));
        CHECK(load.bytes_total == load.bytes_in + load.bytes_out);
        CHECK(load.packets_total == load.packets_in + load.packets_out);
    }
    CHECK(!interfaces[list.number]);
    printf("procfs-gtop-test: %u network interfaces and traffic counters OK\n", list.number);
    g_strfreev(interfaces);
}

int main(int argc, char **argv)
{
    CHECK(signal(SIGALRM, timeout) != SIG_ERR);
    alarm(15);
    CHECK(glibtop_init());
    test_system();
    test_process(argc, argv);
    test_maps();
    test_network();
    glibtop_close();
    alarm(0);
    puts("procfs-gtop-test: PASS");
    return 0;
}
