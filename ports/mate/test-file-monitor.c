/* SPDX-License-Identifier: BSD-2-Clause */
#define _GNU_SOURCE
#include <gio/gio.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "file-monitor-test: line %d failed: %s (errno %d)\n", __LINE__, #expr, errno); \
    exit(1); \
} } while (0)

static unsigned file_events[16], directory_events[16];

static void change(GFileMonitor *monitor, GFile *file, GFile *other,
    GFileMonitorEvent event, gpointer data)
{
    (void)monitor;
    (void)other;
    char *name = g_file_get_basename(file);
    if (!g_strcmp0(name, "file")) ((unsigned *)data)[event]++;
    g_free(name);
}

static void pump(gint64 deadline)
{
    do {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(10000);
    } while (g_get_monotonic_time() < deadline);
}

static void expect(GFileMonitorEvent event, unsigned file_before, unsigned dir_before)
{
    gint64 deadline = g_get_monotonic_time() + 5000000;
    while (file_events[event] == file_before || directory_events[event] == dir_before) {
        CHECK(g_get_monotonic_time() < deadline);
        pump(g_get_monotonic_time() + 20000);
    }
}

int main(void)
{
    char directory[] = "/tmp/dreamy-file-monitor.XXXXXX";
    CHECK(mkdtemp(directory));
    char *path = g_build_filename(directory, "file", NULL);
    GFile *dir = g_file_new_for_path(directory), *file = g_file_new_for_path(path);
    GError *error = NULL;
    GFileMonitor *dm = g_file_monitor_directory(dir, 0, NULL, &error);
    if (error) fprintf(stderr, "file-monitor-test: %s\n", error->message);
    CHECK(dm && !error);
    GFileMonitor *fm = g_file_monitor_file(file, 0, NULL, &error);
    CHECK(fm && !error);
    CHECK(!strcmp(G_OBJECT_TYPE_NAME(dm), "GDreamyPollFileMonitor"));
    CHECK(!strcmp(G_OBJECT_TYPE_NAME(fm), "GDreamyPollFileMonitor"));
    g_signal_connect(fm, "changed", G_CALLBACK(change), file_events);
    g_signal_connect(dm, "changed", G_CALLBACK(change), directory_events);

    FILE *out = fopen(path, "w");
    CHECK(out && fputs("first", out) >= 0 && fclose(out) == 0);
    expect(G_FILE_MONITOR_EVENT_CREATED, 0, 0);
    unsigned f = file_events[G_FILE_MONITOR_EVENT_CHANGED];
    unsigned d = directory_events[G_FILE_MONITOR_EVENT_CHANGED];
    out = fopen(path, "a");
    CHECK(out && fputs(" second", out) >= 0 && fclose(out) == 0);
    expect(G_FILE_MONITOR_EVENT_CHANGED, f, d);
    f = file_events[G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED];
    d = directory_events[G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED];
    CHECK(chmod(path, 0600) == 0);
    expect(G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED, f, d);
    CHECK(unlink(path) == 0);
    expect(G_FILE_MONITOR_EVENT_DELETED, 0, 0);
    CHECK(g_file_monitor_cancel(fm) && g_file_monitor_is_cancelled(fm));
    CHECK(g_file_monitor_cancel(dm) && g_file_monitor_is_cancelled(dm));
    unsigned files_before = file_events[G_FILE_MONITOR_EVENT_CREATED];
    unsigned dirs_before = directory_events[G_FILE_MONITOR_EVENT_CREATED];
    out = fopen(path, "w");
    CHECK(out && fclose(out) == 0);
    pump(g_get_monotonic_time() + 1200000);
    CHECK(file_events[G_FILE_MONITOR_EVENT_CREATED] == files_before);
    CHECK(directory_events[G_FILE_MONITOR_EVENT_CREATED] == dirs_before);
    CHECK(unlink(path) == 0 && rmdir(directory) == 0);
    g_object_unref(fm);
    g_object_unref(dm);
    g_object_unref(file);
    g_object_unref(dir);
    g_free(path);
    puts("file-monitor-test: create, write, attributes, delete and cancellation PASS");
    return 0;
}
