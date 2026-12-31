/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* GIO local monitoring for filesystems without Linux inotify. The GLib
 * local-monitor extension ABI below is pinned to GLib 2.80.5. */
#define _GNU_SOURCE
#include <gio/gio.h>
#include <sys/stat.h>
#include <string.h>

typedef struct {
    GFileMonitorClass parent;
    gboolean (*supported)(void);
    void (*start)(gpointer, const char *, const char *, const char *, gpointer);
    gboolean mount_notify;
} LocalClass;
extern GType g_local_file_monitor_get_type(void);
extern gboolean g_file_monitor_source_handle_event(gpointer, GFileMonitorEvent,
    const char *, const char *, GFile *, gint64);

typedef struct {
    gboolean exists;
    struct stat st;
} Stamp;
typedef struct {
    GSource base;
    GSource *events;
    gpointer type_class;
    char *path, *basename;
    Stamp self;
    GHashTable *entries;
} PollSource;

static GObjectClass *parent_object;
static GFileMonitorClass *parent_monitor;
static GQuark source_key;

static Stamp stamp(const char *path)
{
    Stamp value = {0};
    value.exists = lstat(path, &value.st) == 0;
    /* /etc/localtime is a stable link to the writable system time state.
     * Observe replacement of its target as well as ordinary file changes. */
    if (value.exists && S_ISLNK(value.st.st_mode)) {
        struct stat target;
        if (stat(path, &target) == 0) value.st = target;
    }
    return value;
}

static GHashTable *snapshot(const char *path)
{
    GHashTable *table = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    GDir *dir = g_dir_open(path, 0, NULL);
    if (!dir) return table;
    const char *name;
    while ((name = g_dir_read_name(dir))) {
        char *child = g_build_filename(path, name, NULL);
        Stamp *value = g_new(Stamp, 1);
        *value = stamp(child);
        g_free(child);
        if (value->exists) g_hash_table_insert(table, g_strdup(name), value);
        else g_free(value);
    }
    g_dir_close(dir);
    return table;
}

static void emit(PollSource *source, const char *child, GFileMonitorEvent event)
{
    g_file_monitor_source_handle_event(source->events, event, child, NULL, NULL,
        g_get_monotonic_time());
}

static void changed(PollSource *source, const char *name, const Stamp *old, const Stamp *now)
{
    gboolean replaced = old->exists && now->exists &&
        (old->st.st_ino != now->st.st_ino || old->st.st_dev != now->st.st_dev);
    if (old->exists && (!now->exists || replaced))
        emit(source, name, G_FILE_MONITOR_EVENT_DELETED);
    if (now->exists && (!old->exists || replaced)) {
        emit(source, name, G_FILE_MONITOR_EVENT_CREATED);
        emit(source, name, G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT);
    } else if (old->exists && now->exists) {
        if (old->st.st_mode != now->st.st_mode || old->st.st_uid != now->st.st_uid ||
            old->st.st_gid != now->st.st_gid)
            emit(source, name, G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED);
        if (old->st.st_size != now->st.st_size ||
            old->st.st_mtim.tv_sec != now->st.st_mtim.tv_sec ||
            old->st.st_mtim.tv_nsec != now->st.st_mtim.tv_nsec ||
            old->st.st_ctim.tv_sec != now->st.st_ctim.tv_sec ||
            old->st.st_ctim.tv_nsec != now->st.st_ctim.tv_nsec) {
            emit(source, name, G_FILE_MONITOR_EVENT_CHANGED);
            emit(source, name, G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT);
        }
    }
}

static gboolean dispatch(GSource *base, GSourceFunc callback, gpointer data)
{
    PollSource *source = (PollSource *)base;
    (void)callback;
    (void)data;
    if (g_source_is_destroyed(source->events)) return G_SOURCE_REMOVE;
    Stamp current = stamp(source->path);
    changed(source, source->basename, &source->self, &current);
    source->self = current;
    if (source->entries) {
        GHashTable *next = snapshot(source->path);
        GHashTableIter iter;
        gpointer name, value;
        Stamp missing = {0};
        g_hash_table_iter_init(&iter, source->entries);
        while (g_hash_table_iter_next(&iter, &name, &value)) {
            const Stamp *now = g_hash_table_lookup(next, name);
            changed(source, name, value, now ? now : &missing);
        }
        g_hash_table_iter_init(&iter, next);
        while (g_hash_table_iter_next(&iter, &name, &value))
            if (!g_hash_table_contains(source->entries, name))
                changed(source, name, &missing, value);
        g_hash_table_unref(source->entries);
        source->entries = next;
    }
    g_source_set_ready_time(base, g_get_monotonic_time() + 500000);
    return G_SOURCE_CONTINUE;
}

static void finalize_source(GSource *base)
{
    PollSource *source = (PollSource *)base;
    if (source->entries) g_hash_table_unref(source->entries);
    g_source_unref(source->events);
    g_free(source->path);
    g_free(source->basename);
    g_type_class_unref(source->type_class);
}

static void release_source(gpointer data)
{
    g_source_destroy(data);
    g_source_unref(data);
}

static void start(gpointer monitor, const char *dirname, const char *basename,
    const char *filename, gpointer events)
{
    static GSourceFuncs funcs = { .dispatch = dispatch, .finalize = finalize_source };
    PollSource *source = (PollSource *)g_source_new(&funcs, sizeof *source);
    source->events = g_source_ref(events);
    source->type_class = g_type_class_ref(G_OBJECT_TYPE(monitor));
    source->basename = g_strdup(basename);
    source->path = filename ? g_strdup(filename) :
        basename ? g_build_filename(dirname, basename, NULL) : g_strdup(dirname);
    source->self = stamp(source->path);
    if (!basename && !filename) source->entries = snapshot(source->path);
    g_source_set_name((GSource *)source, "dreamyOS file monitor");
    g_source_set_ready_time((GSource *)source, g_get_monotonic_time() + 500000);
    g_object_set_qdata_full(monitor, source_key, source, release_source);
    g_source_attach((GSource *)source, g_source_get_context(events));
}

static gboolean cancel(GFileMonitor *monitor)
{
    g_object_set_qdata_full(G_OBJECT(monitor), source_key, NULL, NULL);
    return parent_monitor->cancel ? parent_monitor->cancel(monitor) : TRUE;
}

static void dispose(GObject *monitor)
{
    g_object_set_qdata_full(monitor, source_key, NULL, NULL);
    parent_object->dispose(monitor);
}

static gboolean supported(void) { return TRUE; }

static void init_class(gpointer klass, gpointer data)
{
    (void)data;
    parent_object = g_type_class_peek_parent(klass);
    parent_monitor = (GFileMonitorClass *)parent_object;
    G_OBJECT_CLASS(klass)->dispose = dispose;
    G_FILE_MONITOR_CLASS(klass)->cancel = cancel;
    ((LocalClass *)klass)->supported = supported;
    ((LocalClass *)klass)->start = start;
    ((LocalClass *)klass)->mount_notify = FALSE;
}

G_MODULE_EXPORT void g_io_module_load(GIOModule *module)
{
    GTypeQuery parent;
    GType base = g_local_file_monitor_get_type();
    g_type_query(base, &parent);
    /* Refuse an incompatible private class layout after a GLib upgrade. */
    if (parent.class_size != sizeof(LocalClass)) return;
    source_key = g_quark_from_static_string("dreamyos-file-monitor-source");
    GTypeInfo info = { .class_size = parent.class_size, .class_init = init_class,
        .instance_size = parent.instance_size };
    GType type = g_type_module_register_type(G_TYPE_MODULE(module), base,
        "GDreamyPollFileMonitor", &info, 0);
    g_io_extension_point_implement("gio-local-file-monitor", type, "dreamy-poll", -10);
}

G_MODULE_EXPORT void g_io_module_unload(GIOModule *module) { (void)module; }

G_MODULE_EXPORT char **g_io_module_query(void)
{
    char **names = g_new0(char *, 2);
    names[0] = g_strdup("gio-local-file-monitor");
    return names;
}
