/* Run in MATE Terminal or compile with a host x86_64 compiler for comparison.
 * Only look up directory entries. Never open devices or follow symlinks. */
#define _POSIX_C_SOURCE 200809L
#include <cpuid.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static uint64_t cycles(void)
{
    uint32_t lo, hi;
    __asm__ volatile("lfence; rdtsc; lfence" : "=a"(lo), "=d"(hi) :: "memory");
    return ((uint64_t)hi << 32) | lo;
}

static int check_tsc(void)
{
    unsigned den, num, hz, unused;
    if (!__get_cpuid_count(0x15, 0, &den, &num, &hz, &unused) || !num || !den || !hz) {
        puts("SKIP  CPUID.15H has no complete TSC frequency");
        return 0;
    }
    uint64_t expected = (uint64_t)hz * num / den;
    struct timespec start, end, delay = { .tv_nsec = 200000000 };
    if (clock_gettime(CLOCK_MONOTONIC, &start)) return 1;
    uint64_t first = cycles();
    if (nanosleep(&delay, NULL)) return 1;
    uint64_t ticks = cycles() - first;
    if (clock_gettime(CLOCK_MONOTONIC, &end)) return 1;
    int64_t ns = (end.tv_sec - start.tv_sec) * 1000000000LL + end.tv_nsec - start.tv_nsec;
    if (ns <= 0) return 1;
    double measured = (double)ticks * 1e9 / ns;
    int ok = measured > expected * 0.98 && measured < expected * 1.02;
    printf("%s  CPUID.15H %u Hz * %u/%u = %llu Hz, monotonic %.0f Hz\n",
           ok ? "PASS" : "FAIL", hz, num, den, (unsigned long long)expected, measured);
    return !ok;
}

static int list_directory(const char *path)
{
    struct timespec start, end;
    if (clock_gettime(CLOCK_MONOTONIC, &start)) return 1;
    DIR *dir = opendir(path);
    if (!dir) {
        perror(path);
        return 1;
    }
    unsigned entries = 0, errors = 0;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno) errors++;
            break;
        }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        struct stat st;
        if (fstatat(dirfd(dir), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) < 0 && errno != ENOENT)
            errors++;
        entries++;
    }
    closedir(dir);
    if (clock_gettime(CLOCK_MONOTONIC, &end)) return 1;
    long long ns = (end.tv_sec - start.tv_sec) * 1000000000LL + end.tv_nsec - start.tv_nsec;
    printf("dreamy-perf: %s %u entries, %u errors, %lld us (readdir + stat)\n",
           path, entries, errors, ns / 1000);
    return errors || !entries || ns < 0;
}

int main(void)
{
    const char *workers = getenv("LP_NUM_THREADS");
    printf("dreamy-perf: %ld CPUs online, LP_NUM_THREADS=%s\n",
           sysconf(_SC_NPROCESSORS_ONLN), workers ? workers : "unset");
    int failed = check_tsc();
    failed |= list_directory("/");
    failed |= list_directory("/dev");
    return failed;
}
