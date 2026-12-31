/* Guest integration test for the Linux procfs interface used by libgtop. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { \
    dprintf(2, "procfs-test: line %d failed: %s (errno %d)\n", __LINE__, #expr, errno); \
    _exit(1); \
} } while (0)

#define USER_HZ 100

static char contents[65536];
static long page_size;
static double uptime_seconds;

static void timeout(int sig)
{
    static const char message[] = "procfs-test: timed out\n";
    (void)sig;
    (void)write(2, message, sizeof message - 1);
    _exit(1);
}

/* Proc files commonly report a zero st_size. Always read through EOF. */
static size_t read_file(const char *path, char *buffer, size_t capacity)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    CHECK(fd >= 0);
    size_t used = 0;
    for (;;) {
        CHECK(used < capacity - 1);
        ssize_t count = read(fd, buffer + used, capacity - used - 1);
        if (count < 0 && errno == EINTR) continue;
        CHECK(count >= 0);
        if (!count) break;
        used += (size_t)count;
    }
    buffer[used] = 0;
    CHECK(close(fd) == 0);
    return used;
}

static const char *field(const char *buffer, const char *name)
{
    size_t length = strlen(name);
    for (const char *line = buffer; *line; ) {
        if (!strncmp(line, name, length)) return line + length;
        const char *next = strchr(line, '\n');
        if (!next) break;
        line = next + 1;
    }
    CHECK(0);
    return NULL;
}

static unsigned long long number(const char *buffer, const char *name)
{
    const char *start = field(buffer, name);
    while (*start == ' ' || *start == '\t') start++;
    CHECK(isdigit((unsigned char)*start));
    errno = 0;
    char *end;
    unsigned long long value = strtoull(start, &end, 10);
    CHECK(end != start && errno != ERANGE);
    return value;
}

static void test_cpu(void)
{
    read_file("/proc/stat", contents, sizeof contents);
    unsigned processors = 0, aggregate = 0;
    unsigned long long total_ticks = 0;
    for (char *line = contents; line && *line; ) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        if (!strncmp(line, "cpu", 3)) {
            char *counts = line + 3;
            if (*counts == ' ' || *counts == '\t') {
                aggregate++;
            } else if (isdigit((unsigned char)*counts)) {
                char *end;
                unsigned long index = strtoul(counts, &end, 10);
                CHECK(end != counts && (*end == ' ' || *end == '\t'));
                CHECK(index == processors);
                processors++;
                counts = end;
            } else {
                line = next;
                continue;
            }
            unsigned fields = 0;
            unsigned long long sum = 0;
            for (;;) {
                while (*counts == ' ' || *counts == '\t') counts++;
                if (!*counts) break;
                CHECK(isdigit((unsigned char)*counts));
                char *end;
                errno = 0;
                unsigned long long value = strtoull(counts, &end, 10);
                CHECK(end != counts && errno != ERANGE && sum <= ULLONG_MAX - value);
                CHECK(!*end || *end == ' ' || *end == '\t');
                sum += value;
                fields++;
                counts = end;
            }
            CHECK(fields >= 4);
            if (line[3] == ' ' || line[3] == '\t') total_ticks = sum;
        }
        line = next;
    }
    CHECK(aggregate == 1 && processors > 0 && total_ticks > 0);
    long online = sysconf(_SC_NPROCESSORS_ONLN);
    CHECK(online > 0 && (unsigned long)online == processors);
    CHECK(get_nprocs() == (int)processors);
    CHECK(sysconf(_SC_CLK_TCK) == USER_HZ);
    printf("procfs-test: aggregate and %u CPU counters OK\n", processors);
}

static void test_memory_and_uptime(void)
{
    read_file("/proc/meminfo", contents, sizeof contents);
    unsigned long long total = number(contents, "MemTotal:");
    unsigned long long free_memory = number(contents, "MemFree:");
    unsigned long long available = number(contents, "MemAvailable:");
    CHECK(total > 0 && free_memory <= available && available <= total);
    const char *keys[] = { "MemTotal:", "MemFree:", "MemAvailable:" };
    for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        unsigned long long value;
        char units[8];
        CHECK(sscanf(field(contents, keys[i]), "%llu %7s", &value, units) == 2);
        CHECK(!strcmp(units, "kB"));
    }
    struct sysinfo info;
    CHECK(sysinfo(&info) == 0 && info.mem_unit > 0);
    CHECK(info.totalram <= ULLONG_MAX / info.mem_unit && info.freeram <= info.totalram);
    unsigned long long sys_total = (unsigned long long)info.totalram * info.mem_unit;
    unsigned long long sys_free = (unsigned long long)info.freeram * info.mem_unit;
    CHECK(total == sys_total / 1024 && free_memory <= ULLONG_MAX / 1024);
    unsigned long long proc_free = free_memory * 1024;
    unsigned long long difference = proc_free > sys_free ? proc_free - sys_free : sys_free - proc_free;
    /* Free pages may change between the proc read and sysinfo call. */
    CHECK(difference <= 16ULL * 1024 * 1024 + sys_total / 100);

    read_file("/proc/uptime", contents, sizeof contents);
    double idle;
    CHECK(sscanf(contents, "%lf %lf", &uptime_seconds, &idle) == 2);
    CHECK(uptime_seconds >= 0 && idle >= 0);
    CHECK(uptime_seconds >= (double)info.uptime - 2 && uptime_seconds <= (double)info.uptime + 2);
    CHECK(idle <= (uptime_seconds + 1) * get_nprocs());
    puts("procfs-test: memory, sysinfo and uptime OK");
}

struct process_stat {
    pid_t pid, parent;
    unsigned long long user_ticks, system_ticks, start_ticks, virtual_bytes;
    long long resident_pages;
};

static struct process_stat process_stat(const char *path)
{
    read_file(path, contents, sizeof contents);
    char *end;
    long pid = strtol(contents, &end, 10);
    CHECK(pid > 0 && end[0] == ' ' && end[1] == '(');
    char *close = strrchr(end + 2, ')');
    CHECK(close && close > end + 2 && close[1] == ' ' && close[2] && close[3] == ' ');
    CHECK(strchr("RSDTtXZPIWK", close[2]));
    /* The command may contain spaces or parentheses. Field 4 starts after
     * the final closing parenthesis and the one-character state. */
    char *cursor = close + 4;
    long long values[25] = {0};
    for (unsigned i = 4; i <= 24; i++) {
        while (*cursor == ' ' || *cursor == '\t') cursor++;
        CHECK(*cursor == '-' || isdigit((unsigned char)*cursor));
        errno = 0;
        values[i] = strtoll(cursor, &end, 10);
        CHECK(end != cursor && errno != ERANGE);
        CHECK(!*end || isspace((unsigned char)*end));
        cursor = end;
    }
    CHECK(values[4] >= 0 && values[14] >= 0 && values[15] >= 0);
    CHECK(values[20] >= 1 && values[22] >= 0 && values[23] > 0 && values[24] >= 0);
    return (struct process_stat){
        .pid = (pid_t)pid, .parent = (pid_t)values[4],
        .user_ticks = (unsigned long long)values[14],
        .system_ticks = (unsigned long long)values[15],
        .start_ticks = (unsigned long long)values[22],
        .virtual_bytes = (unsigned long long)values[23],
        .resident_pages = values[24],
    };
}

static unsigned long long usage_ticks(const struct rusage *usage)
{
    return ((unsigned long long)usage->ru_utime.tv_sec + usage->ru_stime.tv_sec) * USER_HZ +
        ((unsigned long long)usage->ru_utime.tv_usec + usage->ru_stime.tv_usec) / (1000000 / USER_HZ);
}

static void test_process(int argc, char **argv)
{
    read_file("/proc/self/status", contents, sizeof contents);
    CHECK(number(contents, "Pid:") == (unsigned long long)getpid());
    CHECK(number(contents, "PPid:") == (unsigned long long)getppid());
    unsigned long long real, effective, saved, filesystem;
    CHECK(sscanf(field(contents, "Uid:"), "%llu %llu %llu %llu",
        &real, &effective, &saved, &filesystem) == 4);
    CHECK(real == getuid() && effective == geteuid() && saved <= UINT_MAX && filesystem <= UINT_MAX);
    CHECK(sscanf(field(contents, "Gid:"), "%llu %llu %llu %llu",
        &real, &effective, &saved, &filesystem) == 4);
    CHECK(real == getgid() && effective == getegid() && saved <= UINT_MAX && filesystem <= UINT_MAX);

    /* Accumulate enough CPU time to distinguish ticks from microseconds. */
    struct timespec start, now;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &start) == 0);
    do {
        CHECK(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    } while ((now.tv_sec - start.tv_sec) * 1000000000LL + now.tv_nsec - start.tv_nsec < 50000000);
    struct rusage before, after;
    CHECK(getrusage(RUSAGE_SELF, &before) == 0);
    struct process_stat st = process_stat("/proc/self/stat");
    CHECK(getrusage(RUSAGE_SELF, &after) == 0);
    CHECK(st.pid == getpid() && st.parent == getppid());
    CHECK((double)st.start_ticks <= (uptime_seconds + 2) * USER_HZ);
    unsigned long long ticks = st.user_ticks + st.system_ticks;
    CHECK(ticks + 2 >= usage_ticks(&before) && ticks <= usage_ticks(&after) + 2);

    read_file("/proc/self/statm", contents, sizeof contents);
    unsigned long long size, resident, shared, text, library, data, dirty;
    CHECK(sscanf(contents, "%llu %llu %llu %llu %llu %llu %llu",
        &size, &resident, &shared, &text, &library, &data, &dirty) == 7);
    CHECK(size > 0 && resident <= size && shared <= resident);
    CHECK(text <= size && library <= size && data <= size && dirty <= size);
    CHECK(size == (st.virtual_bytes + page_size - 1) / page_size);
    /* RSS accounting can be updated in batches independently of statm. */
    CHECK((unsigned long long)st.resident_pages <= size);

    size_t length = read_file("/proc/self/cmdline", contents, sizeof contents);
    CHECK(length > 0 && contents[length - 1] == 0);
    size_t offset = 0;
    for (int i = 0; i < argc; i++) {
        size_t argument = strlen(argv[i]) + 1;
        CHECK(argument <= length - offset && !memcmp(contents + offset, argv[i], argument));
        offset += argument;
    }
    CHECK(offset == length);
    puts("procfs-test: status, stat, statm, USER_HZ and NUL-separated cmdline OK");
}

static void read_link(const char *path, char *buffer, size_t capacity)
{
    ssize_t length = readlink(path, buffer, capacity - 1);
    CHECK(length > 0 && (size_t)length < capacity - 1);
    buffer[length] = 0;
}

static void test_links(void)
{
    char target[PATH_MAX], cwd[PATH_MAX], pid[32];
    snprintf(pid, sizeof pid, "%ld", (long)getpid());
    read_link("/proc/self", target, sizeof target);
    CHECK(!strcmp(target, pid));
    struct stat st;
    CHECK(lstat("/proc/self", &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(stat("/proc/self", &st) == 0 && S_ISDIR(st.st_mode));
    read_link("/proc/self/cwd", target, sizeof target);
    CHECK(getcwd(cwd, sizeof cwd) && !strcmp(target, cwd));
    read_link("/proc/self/exe", target, sizeof target);
    CHECK(target[0] == '/');
    CHECK(stat(target, &st) == 0 && S_ISREG(st.st_mode));
    puts("procfs-test: self, cwd and executable links OK");
}

static int enumerates(pid_t pid)
{
    char name[32];
    snprintf(name, sizeof name, "%ld", (long)pid);
    DIR *directory = opendir("/proc");
    CHECK(directory);
    int found = 0;
    errno = 0;
    for (struct dirent *entry; (entry = readdir(directory)); ) {
        const char *digit = entry->d_name;
        while (isdigit((unsigned char)*digit)) digit++;
        if (digit != entry->d_name && !*digit) CHECK(entry->d_type == DT_DIR);
        if (!strcmp(entry->d_name, name)) found++;
    }
    CHECK(!errno && found <= 1 && closedir(directory) == 0);
    return found;
}

static void test_process_enumeration(void)
{
    CHECK(enumerates(getpid()));
    int channel[2];
    CHECK(pipe(channel) == 0);
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        close(channel[1]);
        char byte;
        ssize_t count;
        do count = read(channel[0], &byte, 1); while (count < 0 && errno == EINTR);
        _exit(count >= 0 ? 0 : 1);
    }
    CHECK(close(channel[0]) == 0);
    CHECK(enumerates(child));
    char path[80];
    snprintf(path, sizeof path, "/proc/%ld/stat", (long)child);
    struct process_stat st = process_stat(path);
    CHECK(st.pid == child && st.parent == getpid());
    CHECK(write(channel[1], "x", 1) == 1 && close(channel[1]) == 0);
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    CHECK(!enumerates(child));
    snprintf(path, sizeof path, "/proc/%ld", (long)child);
    struct stat attributes;
    errno = 0;
    CHECK(stat(path, &attributes) == -1 && errno == ENOENT);
    puts("procfs-test: process directory types and child lifetime OK");
}

static void test_offsets_and_read_only(void)
{
    char version[4096], part[64];
    size_t length = read_file("/proc/version", version, sizeof version);
    CHECK(length > 32);
    int fd = open("/proc/version", O_RDONLY | O_CLOEXEC);
    CHECK(fd >= 0 && read(fd, part, 7) == 7 && !memcmp(part, version, 7));
    CHECK(pread(fd, part, 19, 5) == 19 && !memcmp(part, version + 5, 19));
    CHECK(read(fd, part, 11) == 11 && !memcmp(part, version + 7, 11));
    CHECK(pread(fd, part, sizeof part, (off_t)length) == 0);
    CHECK(close(fd) == 0);
    const char *paths[] = { "/proc/stat", "/proc/self/status" };
    const int modes[] = { O_WRONLY, O_RDWR };
    for (unsigned i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        errno = 0;
        fd = open(paths[i], modes[i] | O_CLOEXEC);
        CHECK(fd == -1 && (errno == EROFS || errno == EACCES));
    }
    puts("procfs-test: pread offsets, EOF and read-only opens OK");
}

int main(int argc, char **argv)
{
    CHECK(signal(SIGALRM, timeout) != SIG_ERR);
    alarm(15);
    page_size = sysconf(_SC_PAGESIZE);
    CHECK(page_size > 0);
    test_cpu();
    test_memory_and_uptime();
    test_process(argc, argv);
    test_links();
    test_process_enumeration();
    test_offsets_and_read_only();
    alarm(0);
    puts("procfs-test: PASS");
    return 0;
}
