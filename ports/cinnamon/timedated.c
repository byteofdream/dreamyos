/* SPDX-License-Identifier: MIT
 * Minimal timedate1 service for the single-user dreamyOS desktop.
 * XNU retains its root-only clock permission checks. */
#define _GNU_SOURCE
#include <gio/gio.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define STATE "/tmp/dreamyos-time"
#define OBJECT "/org/freedesktop/timedate1"
#define IFACE "org.freedesktop.timedate1"
static char timezone_name[256]="Etc/UTC";
static GDBusConnection *connection;
static const char xml[]=
"<node><interface name='" IFACE "'>"
"<method name='SetTimezone'><arg type='s' direction='in'/><arg type='b' direction='in'/></method>"
"<method name='SetTime'><arg type='x' direction='in'/><arg type='b' direction='in'/><arg type='b' direction='in'/></method>"
"<method name='SetNTP'><arg type='b' direction='in'/><arg type='b' direction='in'/></method>"
"<property name='Timezone' type='s' access='read'/>"
"<property name='LocalRTC' type='b' access='read'/>"
"<property name='CanNTP' type='b' access='read'/>"
"<property name='NTP' type='b' access='read'/>"
"<property name='NTPSynchronized' type='b' access='read'/>"
"<property name='TimeUSec' type='t' access='read'/>"
"</interface></node>";

static gboolean set_timezone(const char *name)
{
    if (!*name || strlen(name)>=sizeof timezone_name || *name=='/' || strstr(name,"..")) {
        errno=EINVAL; return FALSE;
    }
    char path[PATH_MAX], resolved[PATH_MAX];
    snprintf(path,sizeof path,"/usr/share/zoneinfo/%s",name);
    if (!realpath(path,resolved) || strncmp(resolved,"/usr/share/zoneinfo/",20)) {
        errno=EINVAL; return FALSE;
    }
    int fd=open(resolved,O_RDONLY|O_CLOEXEC);
    char magic[4];
    ssize_t size=fd<0 ? -1 : read(fd,magic,sizeof magic);
    if (fd>=0) close(fd);
    if (size!=4 || memcmp(magic,"TZif",4)) { errno=EINVAL; return FALSE; }
    unlink(STATE "/localtime.new");
    if (symlink(resolved,STATE "/localtime.new") || rename(STATE "/localtime.new",STATE "/localtime")) return FALSE;
    FILE *out=fopen(STATE "/timezone.new","w");
    if (!out) return FALSE;
    int error=fprintf(out,"%s\n",name)<0;
    error|=fclose(out)!=0;
    if (error || rename(STATE "/timezone.new",STATE "/timezone")) return FALSE;
    strcpy(timezone_name,name);
    tzset();
    return TRUE;
}

static GVariant *property(GDBusConnection *bus,const gchar *sender,const gchar *path,
    const gchar *interface,const gchar *name,GError **error,gpointer data)
{
    (void)bus;(void)sender;(void)path;(void)interface;(void)error;(void)data;
    if (!strcmp(name,"Timezone")) return g_variant_new_string(timezone_name);
    if (!strcmp(name,"TimeUSec")) return g_variant_new_uint64(g_get_real_time());
    return g_variant_new_boolean(FALSE);
}

static void changed(const char *name)
{
    GVariantBuilder values,invalidated;
    g_variant_builder_init(&values,G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&values,"{sv}",name,property(NULL,NULL,NULL,NULL,name,NULL,NULL));
    g_variant_builder_init(&invalidated,G_VARIANT_TYPE("as"));
    g_dbus_connection_emit_signal(connection,NULL,OBJECT,"org.freedesktop.DBus.Properties",
        "PropertiesChanged",g_variant_new("(sa{sv}as)",IFACE,&values,&invalidated),NULL);
}

static gboolean authorized(const char *sender)
{
    GVariant *reply=g_dbus_connection_call_sync(connection,"org.freedesktop.DBus",
        "/org/freedesktop/DBus","org.freedesktop.DBus","GetConnectionUnixUser",
        g_variant_new("(s)",sender),G_VARIANT_TYPE("(u)"),G_DBUS_CALL_FLAGS_NONE,3000,NULL,NULL);
    if (!reply) return FALSE;
    guint uid;
    g_variant_get(reply,"(u)",&uid);
    g_variant_unref(reply);
    return uid==0 || uid==1000;
}

static void method(GDBusConnection *bus,const gchar *sender,const gchar *path,
    const gchar *interface,const gchar *name,GVariant *args,GDBusMethodInvocation *inv,gpointer data)
{
    (void)bus;(void)path;(void)interface;(void)data;
    if (!authorized(sender)) {
        g_dbus_method_invocation_return_dbus_error(inv,"org.freedesktop.DBus.Error.AccessDenied","Only the local desktop user may change the clock");
        return;
    }
    gboolean interactive;
    if (!strcmp(name,"SetTimezone")) {
        const char *zone;
        g_variant_get(args,"(&sb)",&zone,&interactive);
        if (!set_timezone(zone)) goto failed;
        changed("Timezone");
        fprintf(stderr,"timedated: timezone %s\n",timezone_name);
    } else if (!strcmp(name,"SetTime")) {
        gint64 usec;
        gboolean relative;
        g_variant_get(args,"(xbb)",&usec,&relative,&interactive);
        if (relative && __builtin_add_overflow(usec,g_get_real_time(),&usec)) { errno=EINVAL; goto failed; }
        if (usec<0 || usec/1000000>253402300799LL) { errno=EINVAL; goto failed; }
        struct timespec ts={usec/1000000,(usec%1000000)*1000};
        if (clock_settime(CLOCK_REALTIME,&ts)) goto failed;
        changed("TimeUSec");
        fprintf(stderr,"timedated: system clock updated\n");
    } else if (!strcmp(name,"SetNTP")) {
        gboolean enabled;
        g_variant_get(args,"(bb)",&enabled,&interactive);
        if (enabled) {
            g_dbus_method_invocation_return_dbus_error(inv,"org.freedesktop.timedate1.NoNTPSupport","Network time synchronization is unavailable");
            return;
        }
    } else {
        g_dbus_method_invocation_return_dbus_error(inv,"org.freedesktop.DBus.Error.UnknownMethod","Unknown method");
        return;
    }
    g_dbus_method_invocation_return_value(inv,NULL);
    return;
failed:
    g_dbus_method_invocation_return_error(inv,G_IO_ERROR,g_io_error_from_errno(errno),"%s",strerror(errno));
}

int main(void)
{
    if (geteuid()!=0) return 1;
    close(3); /* Never retain the desktop's Wayland socket. */
    unsetenv("WAYLAND_SOCKET");
    unsetenv("TZ");
    setenv("GIO_USE_VFS","local",1);
    umask(0022);
    if (mkdir(STATE,0755) && errno!=EEXIST) { perror("timedated: state"); return 1; }
    struct stat st;
    if (lstat(STATE,&st) || !S_ISDIR(st.st_mode) || st.st_uid || (st.st_mode&0022)) return 1;
    if (!set_timezone("Etc/UTC")) { perror("timedated: initial timezone"); return 1; }
    int ready=open(STATE "/ready",O_WRONLY|O_CREAT|O_CLOEXEC,0644);
    if (ready<0) return 1;
    close(ready);
    for (int i=0;i<300 && access("/tmp/runtime/system-bus",F_OK);i++) usleep(100000);
    GError *error=NULL;
    connection=g_bus_get_sync(G_BUS_TYPE_SYSTEM,NULL,&error);
    if (!connection) goto failed;
    GDBusNodeInfo *info=g_dbus_node_info_new_for_xml(xml,&error);
    if (!info) goto failed;
    static const GDBusInterfaceVTable vtable={.method_call=method,.get_property=property};
    if (!g_dbus_connection_register_object(connection,OBJECT,info->interfaces[0],&vtable,NULL,NULL,&error)) goto failed;
    GVariant *reply=g_dbus_connection_call_sync(connection,"org.freedesktop.DBus","/org/freedesktop/DBus",
        "org.freedesktop.DBus","RequestName",g_variant_new("(su)",IFACE,4u),G_VARIANT_TYPE("(u)"),
        G_DBUS_CALL_FLAGS_NONE,5000,NULL,&error);
    if (!reply) goto failed;
    guint result;
    g_variant_get(reply,"(u)",&result);
    g_variant_unref(reply);
    if (result!=1) return 1;
    fprintf(stderr,"timedated: XNU date/time service ready\n");
    GMainLoop *loop=g_main_loop_new(NULL,FALSE);
    g_main_loop_run(loop);
    return 0;
failed:
    fprintf(stderr,"timedated: %s\n",error ? error->message : "initialization failed");
    return 1;
}
