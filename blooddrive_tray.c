// blooddrive_tray.c — small KDE StatusNotifierItem/DBusMenu host for BloodDrive.
//
// Linux only.  The shim owns a PRIVATE session-bus connection; it never uses
// dbus_bus_get(), never calls dbus_shutdown(), and never releases a name owned
// by another client.  It is a single-threaded shim: call blooddrive_tray_poll()
// from the same thread/event loop which calls the other tray ABI functions.
// Fork children discard their inherited connection without releasing the
// parent's well-known name; explicit shutdown remains idempotent.
//
// C ABI (all integer arguments/returns are int64_t unless noted):
//
//   blooddrive_tray_initialize() -> 0 registered, -1 unavailable/error
//       Opens a private connection, owns org.kde.StatusNotifierItem-PID-ID,
//       exports /StatusNotifierItem and /MenuBar, and registers with the KDE
//       watcher (the freedesktop watcher name is tried as a fallback).
//   blooddrive_tray_show(visible) / blooddrive_tray_hide() -> 0 or -1
//       Queue distinct Show/Hide intents and change SNI Status between Active
//       and Passive when SNI is registered.  They fail honestly without SNI or
//       a live X11 fallback.
//   blooddrive_tray_activate() -> 0 or -1
//       Queue an activation intent without changing Show/Hide visibility.
//   blooddrive_tray_menu_event(id) -> 0 or -1
//       Synthesize a DBusMenu clicked event.  IDs are the constants below.
//   blooddrive_tray_set_recording_state(recording, paused) -> 0 or -1
//       Update the recording/paused presentation state (both are 0 or 1).
//   blooddrive_tray_get_recording_state(&recording, &paused) -> 0 or -1
//       Copy the current recording state; either output pointer may be NULL.
//   blooddrive_tray_set_recording_mode(state) / blooddrive_tray_recording_state()
//       Set/get 0=stopped, 1=recording, or 2=paused (convenience ABI).
//   blooddrive_tray_set_recording(recording) / blooddrive_tray_set_paused(paused)
//       Boolean convenience setters; pausing requires an active recording.
//   blooddrive_tray_pause() / blooddrive_tray_resume() /
//   blooddrive_tray_recording_status() / blooddrive_tray_record_start() /
//   blooddrive_tray_record_stop() -> 0 or -1
//       Queue the corresponding C intent without changing presentation state.
//   blooddrive_tray_set_tooltip(text) / blooddrive_tray_get_tooltip(dst, cap)
//       Update/copy the SNI ToolTip description and DBusMenu tooltip.  NULL
//       clears it.  SNI ToolTip is the standard (sa(iiay)ss) structure; the
//       string Tooltip property is retained as a small convenience extension.
//   blooddrive_tray_set_title(text) / blooddrive_tray_get_title(dst, cap)
//       Update/copy the SNI Title.  NULL is invalid; empty selects BloodDrive.
//   blooddrive_tray_set_status(status) / blooddrive_tray_get_status(dst, cap)
//       Set/copy the SNI Status: Active, Passive, or NeedsAttention.
//   blooddrive_tray_set_x11_fallback(active) -> 0 or -1
//       Create/destroy a real 24x24 XEmbed icon in the X11 system-tray selection
//       owner.  No display or selection owner is an honest error, not a marker.
//       GNOME AppIndicator is not implemented in this shim; when no SNI/X11
//       backend exists status is "unavailable" and error names that limitation.
//   blooddrive_tray_status(dst, cap) -> length or -1
//       "registered:visible", "registered:hidden", "x11-fallback", or
//       "unavailable".  The output is always NUL-terminated when cap > 0.
//   blooddrive_tray_service_name(dst, cap) -> length or -1
//       The owned well-known SNI name, or an empty string after shutdown.
//   blooddrive_tray_error(dst, cap) -> length or -1
//       Last error/reason, including the reason X11 fallback is needed.
//   blooddrive_tray_poll(timeout_ms) -> event bitmask or -1
//       Dispatch this connection for at most the supplied bounded timeout
//       (negative values mean non-blocking; values over 60000 are clamped).
//       Returned event bits are cleared.  Zero means no event.
//   blooddrive_tray_activation_count() -> uint32_t
//       Number of primary/secondary/menu activations since initialization.
//   blooddrive_tray_shutdown() -> 0 or -1
//       Unexport both objects, remove matches/filter, release our name, close
//       and unref the private connection, and destroy any XEmbed icon.  Safe to
//       call more than once.
//
// Event bits returned by poll:
//   BLOODDRIVE_TRAY_EVENT_ACTIVATED  primary/secondary/menu activation
//   BLOODDRIVE_TRAY_EVENT_MENU_OPEN  ContextMenu requested the menu
//   BLOODDRIVE_TRAY_EVENT_MENU_SHOW  menu Show item clicked
//   BLOODDRIVE_TRAY_EVENT_MENU_HIDE  menu Hide item clicked
//   BLOODDRIVE_TRAY_EVENT_MENU_QUIT  menu Quit item clicked
//   BLOODDRIVE_TRAY_EVENT_MENU_RECORD_START  Start Recording item clicked
//   BLOODDRIVE_TRAY_EVENT_MENU_RECORD_STOP  Stop Recording item clicked
//   BLOODDRIVE_TRAY_EVENT_MENU_PAUSE  Pause Recording item clicked
//   BLOODDRIVE_TRAY_EVENT_MENU_RESUME  Resume Recording item clicked
//   BLOODDRIVE_TRAY_EVENT_MENU_RECORDING_STATUS  Recording Status item clicked
//   BLOODDRIVE_TRAY_EVENT_WATCHER_LOST  watcher/name/connection went away
//
// EVENT_SHOW, EVENT_HIDE, and EVENT_ACTIVATE are aliases for the corresponding
// menu intent bits.  They are deliberately distinct: activation never implies
// show or hide.  The menu has nine stable entries.  Quit is not an implicit
// shutdown; the Blood owner decides when to tear down the application.

#ifndef __linux__
#error "blooddrive_tray.c is Linux-only"
#endif

#define _POSIX_C_SOURCE 200809L

#include <dbus/dbus.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>

#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define BD_TRAY_WATCHER_KDE "org.kde.StatusNotifierWatcher"
#define BD_TRAY_WATCHER_FREEDESKTOP "org.freedesktop.StatusNotifierWatcher"
#define BD_TRAY_WATCHER_PATH "/StatusNotifierWatcher"
#define BD_TRAY_ITEM_PATH "/StatusNotifierItem"
#define BD_TRAY_MENU_PATH "/MenuBar"
#define BD_TRAY_SNI_INTERFACE "org.kde.StatusNotifierItem"
#define BD_TRAY_MENU_INTERFACE "com.canonical.dbusmenu"
#define BD_TRAY_PROPERTIES_INTERFACE "org.freedesktop.DBus.Properties"
#define BD_TRAY_INTROSPECTABLE_INTERFACE "org.freedesktop.DBus.Introspectable"
#define BD_TRAY_CALL_MS 1500
#define BD_TRAY_POLL_MAX_MS 60000

#define BLOODDRIVE_TRAY_MENU_ACTIVATE 1
#define BLOODDRIVE_TRAY_MENU_SHOW 2
#define BLOODDRIVE_TRAY_MENU_HIDE 3
#define BLOODDRIVE_TRAY_MENU_QUIT 4
#define BLOODDRIVE_TRAY_MENU_RECORD_START 5
#define BLOODDRIVE_TRAY_MENU_RECORD_STOP 6
#define BLOODDRIVE_TRAY_MENU_PAUSE 7
#define BLOODDRIVE_TRAY_MENU_RESUME 8
#define BLOODDRIVE_TRAY_MENU_RECORDING_STATUS 9

/* Recording presentation states.  The two-argument state ABI below uses
 * boolean recording/paused values; these constants are convenient for callers
 * which persist a single state value. */
#define BLOODDRIVE_TRAY_RECORDING_STOPPED 0
#define BLOODDRIVE_TRAY_RECORDING_ACTIVE 1
#define BLOODDRIVE_TRAY_RECORDING_PAUSED 2

#define BLOODDRIVE_TRAY_EVENT_ACTIVATED (1u << 0)
#define BLOODDRIVE_TRAY_EVENT_MENU_OPEN (1u << 1)
#define BLOODDRIVE_TRAY_EVENT_MENU_SHOW (1u << 2)
#define BLOODDRIVE_TRAY_EVENT_MENU_HIDE (1u << 3)
#define BLOODDRIVE_TRAY_EVENT_MENU_QUIT (1u << 4)
#define BLOODDRIVE_TRAY_EVENT_WATCHER_LOST (1u << 5)
#define BLOODDRIVE_TRAY_EVENT_MENU_RECORD_START (1u << 6)
#define BLOODDRIVE_TRAY_EVENT_MENU_RECORD_STOP (1u << 7)
#define BLOODDRIVE_TRAY_EVENT_MENU_PAUSE (1u << 8)
#define BLOODDRIVE_TRAY_EVENT_MENU_RESUME (1u << 9)
#define BLOODDRIVE_TRAY_EVENT_MENU_RECORDING_STATUS (1u << 10)

/* C intent names are aliases, not additional bits.  In particular ACTIVATED
 * does not include SHOW or HIDE. */
#define BLOODDRIVE_TRAY_EVENT_ACTIVATE BLOODDRIVE_TRAY_EVENT_ACTIVATED
#define BLOODDRIVE_TRAY_EVENT_SHOW BLOODDRIVE_TRAY_EVENT_MENU_SHOW
#define BLOODDRIVE_TRAY_EVENT_HIDE BLOODDRIVE_TRAY_EVENT_MENU_HIDE
#define BLOODDRIVE_TRAY_EVENT_PAUSE BLOODDRIVE_TRAY_EVENT_MENU_PAUSE
#define BLOODDRIVE_TRAY_EVENT_RESUME BLOODDRIVE_TRAY_EVENT_MENU_RESUME
#define BLOODDRIVE_TRAY_EVENT_RECORDING_STATUS BLOODDRIVE_TRAY_EVENT_MENU_RECORDING_STATUS

/* X11 is loaded at runtime so the existing DBus-only link command remains
 * valid.  All Xlib entry points used here are resolved before use. */
typedef struct {
    void *handle;
    Display *display;
    Window window;
    Window owner;
    int screen;
    int loaded;
    Display *(*open_display)(const char *);
    int (*close_display)(Display *);
    int (*default_screen)(Display *);
    Window (*default_root_window)(Display *);
    Window (*create_simple_window)(Display *, Window, int, int, unsigned int,
                                   unsigned int, unsigned int, unsigned long,
                                   unsigned long);
    int (*destroy_window)(Display *, Window);
    int (*reparent_window)(Display *, Window, Window, int, int);
    int (*move_resize_window)(Display *, Window, int, int, unsigned int, unsigned int);
    int (*map_window)(Display *, Window);
    int (*unmap_window)(Display *, Window);
    int (*select_input)(Display *, Window, long);
    int (*sync)(Display *, int);
    int (*flush)(Display *);
    Atom (*intern_atom)(Display *, const char *, int);
    int (*change_property)(Display *, Window, Atom, Atom, int, int,
                           const unsigned char *, int);
    int (*store_name)(Display *, Window, const char *);
    Window (*get_selection_owner)(Display *, Atom);
    int (*query_tree)(Display *, Window, Window *, Window *, Window **,
                      unsigned int *);
    int (*pending)(Display *);
    int (*next_event)(Display *, XEvent *);
    int (*free_data)(void *);
} BdX11;

typedef struct {
    DBusConnection *conn;
    char name[160];
    char unique_name[256];
    int owns_name;
    int item_exported;
    int menu_exported;
    int filter_installed;
    int match_kde;
    int match_freedesktop;
    int registered;
    int visible;
    int needs_attention;
    int recording;
    int recording_paused;
    char title[256];
    char tooltip[1024];
    int x11_fallback;
    int watcher_lost;
    int watcher_restarted;
    int name_lost;
    int disconnected;
    uint32_t revision;
    uint32_t activations;
    uint32_t pending_events;
    char error[512];
} BdTray;

static BdTray bd_tray;
static BdX11 bd_x11;
static unsigned long bd_tray_sequence;
static int bd_tray_atexit_registered;
static int bd_tray_fork_registered;
static pid_t bd_tray_owner_pid;

static void bd_x11_destroy(void);
static void bd_x11_poll(void);

static void bd_set_error(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(bd_tray.error, sizeof(bd_tray.error), fmt, ap);
    va_end(ap);
}

static int64_t bd_copy_string(char *dst, int64_t cap, const char *src) {
    if (dst == NULL || cap <= 0 || src == NULL) return -1;
    if ((uint64_t)cap > (uint64_t)SIZE_MAX) {
        dst[0] = '\0';
        return -1;
    }
    size_t n = strlen(src);
    size_t capacity = (size_t)cap;
    if (n + 1 > capacity) {
        snprintf(dst, capacity, "%s", src);
        return -1;
    }
    memcpy(dst, src, n + 1);
    return (int64_t)n;
}

static int64_t bd_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void bd_queue_event(uint32_t event) {
    bd_tray.pending_events |= event;
}

// ---------------------------------------------------------------------------
// Static menu/property descriptions.

typedef struct {
    int32_t id;
    const char *label;
} BdMenuItem;

static const BdMenuItem bd_menu_items[] = {
    { BLOODDRIVE_TRAY_MENU_ACTIVATE, "Activate BloodDrive" },
    { BLOODDRIVE_TRAY_MENU_SHOW, "Show BloodDrive" },
    { BLOODDRIVE_TRAY_MENU_HIDE, "Hide BloodDrive" },
    { BLOODDRIVE_TRAY_MENU_RECORD_START, "Start BloodDrive Recording" },
    { BLOODDRIVE_TRAY_MENU_RECORD_STOP, "Stop BloodDrive Recording" },
    { BLOODDRIVE_TRAY_MENU_PAUSE, "Pause BloodDrive Recording" },
    { BLOODDRIVE_TRAY_MENU_RESUME, "Resume BloodDrive Recording" },
    { BLOODDRIVE_TRAY_MENU_RECORDING_STATUS, "Recording Status BloodDrive" },
    { BLOODDRIVE_TRAY_MENU_QUIT, "Quit BloodDrive" },
};

static const BdMenuItem *bd_menu_find(int32_t id) {
    for (size_t i = 0; i < sizeof(bd_menu_items) / sizeof(bd_menu_items[0]); i++) {
        if (bd_menu_items[i].id == id) return &bd_menu_items[i];
    }
    return NULL;
}

static const char *bd_sni_status_value(void) {
    if (bd_tray.needs_attention) return "NeedsAttention";
    return bd_tray.visible ? "Active" : "Passive";
}

static const char *bd_menu_status_value(void) {
    if (!bd_tray.recording) return "normal";
    return bd_tray.recording_paused ? "paused" : "recording";
}

static const char *bd_menu_label(const BdMenuItem *item, char *buffer, size_t capacity) {
    const char *title = bd_tray.title[0] != '\0' ? bd_tray.title : "BloodDrive";
    switch (item->id) {
        case BLOODDRIVE_TRAY_MENU_ACTIVATE:
            snprintf(buffer, capacity, "Activate %s", title);
            break;
        case BLOODDRIVE_TRAY_MENU_SHOW:
            snprintf(buffer, capacity, "Show %s", title);
            break;
        case BLOODDRIVE_TRAY_MENU_HIDE:
            snprintf(buffer, capacity, "Hide %s", title);
            break;
        case BLOODDRIVE_TRAY_MENU_RECORD_START:
            snprintf(buffer, capacity, "Start %s Recording", title);
            break;
        case BLOODDRIVE_TRAY_MENU_RECORD_STOP:
            snprintf(buffer, capacity, "Stop %s Recording", title);
            break;
        case BLOODDRIVE_TRAY_MENU_PAUSE:
            snprintf(buffer, capacity, "Pause %s Recording", title);
            break;
        case BLOODDRIVE_TRAY_MENU_RESUME:
            snprintf(buffer, capacity, "Resume %s Recording", title);
            break;
        case BLOODDRIVE_TRAY_MENU_RECORDING_STATUS:
            snprintf(buffer, capacity, "Recording Status %s", title);
            break;
        case BLOODDRIVE_TRAY_MENU_QUIT:
            snprintf(buffer, capacity, "Quit %s", title);
            break;
        default:
            snprintf(buffer, capacity, "%s", item->label);
            break;
    }
    return buffer;
}

static int bd_menu_enabled(int32_t id) {
    switch (id) {
        case BLOODDRIVE_TRAY_MENU_SHOW: return !bd_tray.visible;
        case BLOODDRIVE_TRAY_MENU_HIDE: return bd_tray.visible;
        case BLOODDRIVE_TRAY_MENU_RECORD_START: return !bd_tray.recording;
        case BLOODDRIVE_TRAY_MENU_RECORD_STOP: return bd_tray.recording;
        case BLOODDRIVE_TRAY_MENU_PAUSE:
            return bd_tray.recording && !bd_tray.recording_paused;
        case BLOODDRIVE_TRAY_MENU_RESUME:
            return bd_tray.recording && bd_tray.recording_paused;
        case BLOODDRIVE_TRAY_MENU_RECORDING_STATUS:
        case BLOODDRIVE_TRAY_MENU_ACTIVATE:
        case BLOODDRIVE_TRAY_MENU_QUIT:
            return 1;
        default:
            return 0;
    }
}

/* DBusMenu revision/property signals make a state change observable even to
 * clients which do not immediately issue another GetLayout call. */
static void bd_emit_layout_updated(void) {
    if (bd_tray.conn == NULL || !dbus_connection_get_is_connected(bd_tray.conn)) return;
    DBusMessage *signal = dbus_message_new_signal(BD_TRAY_MENU_PATH, BD_TRAY_MENU_INTERFACE,
                                                   "LayoutUpdated");
    if (signal == NULL) return;
    DBusMessageIter iter;
    dbus_message_iter_init_append(signal, &iter);
    uint32_t revision = bd_tray.revision;
    int32_t parent = 0;
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_UINT32, &revision);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &parent);
    dbus_connection_send(bd_tray.conn, signal, NULL);
    dbus_connection_flush(bd_tray.conn);
    dbus_message_unref(signal);
}

static void bd_emit_items_updated(void) {
    if (bd_tray.conn == NULL || !dbus_connection_get_is_connected(bd_tray.conn)) return;
    DBusMessage *signal = dbus_message_new_signal(BD_TRAY_MENU_PATH, BD_TRAY_MENU_INTERFACE,
                                                   "ItemsUpdated");
    if (signal == NULL) return;
    DBusMessageIter iter, updated, removed;
    dbus_message_iter_init_append(signal, &iter);
    if (dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "i", &updated)) {
        for (size_t i = 0; i < sizeof(bd_menu_items) / sizeof(bd_menu_items[0]); i++) {
            int32_t id = bd_menu_items[i].id;
            dbus_message_iter_append_basic(&updated, DBUS_TYPE_INT32, &id);
        }
        dbus_message_iter_close_container(&iter, &updated);
    }
    if (dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "i", &removed))
        dbus_message_iter_close_container(&iter, &removed);
    dbus_connection_send(bd_tray.conn, signal, NULL);
    dbus_connection_flush(bd_tray.conn);
    dbus_message_unref(signal);
}

static void bd_mark_menu_changed(void) {
    if (bd_tray.revision != UINT32_MAX) bd_tray.revision++;
    else bd_tray.revision = 1;
    bd_emit_layout_updated();
    bd_emit_items_updated();
}

static void bd_emit_sni_text_signal(const char *member, const char *value) {
    (void)value; /* NewTitle/NewToolTip are refresh notifications, not payloads. */
    if (bd_tray.conn == NULL || !dbus_connection_get_is_connected(bd_tray.conn)) return;
    DBusMessage *signal = dbus_message_new_signal(BD_TRAY_ITEM_PATH, BD_TRAY_SNI_INTERFACE, member);
    if (signal == NULL) return;
    DBusMessageIter iter;
    dbus_message_iter_init_append(signal, &iter);
    dbus_connection_send(bd_tray.conn, signal, NULL);
    dbus_connection_flush(bd_tray.conn);
    dbus_message_unref(signal);
}

static void bd_emit_properties_changed(const char *path, const char *interface,
                                       const char *name, char type, const void *value) {
    if (bd_tray.conn == NULL || !dbus_connection_get_is_connected(bd_tray.conn)) return;
    DBusMessage *signal = dbus_message_new_signal(path, BD_TRAY_PROPERTIES_INTERFACE,
                                                   "PropertiesChanged");
    if (signal == NULL) return;
    DBusMessageIter iter, changed, entry, variant, invalidated;
    dbus_message_iter_init_append(signal, &iter);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &interface);
    if (dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &changed)) {
        if (dbus_message_iter_open_container(&changed, DBUS_TYPE_DICT_ENTRY, NULL, &entry)) {
            dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);
            char signature[2] = { type, '\0' };
            if (dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, signature, &variant)) {
                int basic_type = type == 'b' ? DBUS_TYPE_BOOLEAN : DBUS_TYPE_STRING;
                dbus_message_iter_append_basic(&variant, basic_type, value);
                dbus_message_iter_close_container(&entry, &variant);
            }
            dbus_message_iter_close_container(&changed, &entry);
        }
        dbus_message_iter_close_container(&iter, &changed);
    }
    if (dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "s", &invalidated))
        dbus_message_iter_close_container(&iter, &invalidated);
    dbus_connection_send(bd_tray.conn, signal, NULL);
    dbus_connection_flush(bd_tray.conn);
    dbus_message_unref(signal);
}

typedef enum {
    BD_PROP_STRING,
    BD_PROP_BOOL,
    BD_PROP_UINT32,
    BD_PROP_INT32,
    BD_PROP_OBJECT_PATH,
    BD_PROP_TOOLTIP,
    BD_PROP_EMPTY_STRING_ARRAY,
    BD_PROP_EMPTY_PIXMAP_ARRAY,
} BdPropertyKind;

typedef struct {
    const char *name;
    const char *signature;
    BdPropertyKind kind;
} BdProperty;

static const BdProperty bd_sni_properties[] = {
    { "Category", "s", BD_PROP_STRING },
    { "Id", "s", BD_PROP_STRING },
    { "Title", "s", BD_PROP_STRING },
    /* Tooltip is a small SNI extension; standard SNI clients may ignore it. */
    { "Tooltip", "s", BD_PROP_STRING },
    { "Status", "s", BD_PROP_STRING },
    { "ToolTip", "(sa(iiay)ss)", BD_PROP_TOOLTIP },
    { "WindowId", "i", BD_PROP_INT32 },
    { "IconThemePath", "s", BD_PROP_STRING },
    { "Menu", "o", BD_PROP_OBJECT_PATH },
    { "ItemIsMenu", "b", BD_PROP_BOOL },
    { "IconName", "s", BD_PROP_STRING },
    { "IconPixmap", "a(iiay)", BD_PROP_EMPTY_PIXMAP_ARRAY },
    { "OverlayIconName", "s", BD_PROP_STRING },
    { "OverlayIconPixmap", "a(iiay)", BD_PROP_EMPTY_PIXMAP_ARRAY },
    { "AttentionIconName", "s", BD_PROP_STRING },
    { "AttentionIconPixmap", "a(iiay)", BD_PROP_EMPTY_PIXMAP_ARRAY },
    { "AttentionMovieName", "s", BD_PROP_STRING },
};

static const BdProperty bd_menu_interface_properties[] = {
    { "Version", "u", BD_PROP_UINT32 },
    { "TextDirection", "s", BD_PROP_STRING },
    { "Status", "s", BD_PROP_STRING },
    { "Recording", "b", BD_PROP_BOOL },
    { "Paused", "b", BD_PROP_BOOL },
    { "IconThemePath", "as", BD_PROP_EMPTY_STRING_ARRAY },
};

static const BdProperty bd_menu_item_properties[] = {
    { "label", "s", BD_PROP_STRING },
    { "enabled", "b", BD_PROP_BOOL },
    { "visible", "b", BD_PROP_BOOL },
    { "tooltip", "s", BD_PROP_STRING },
    { "type", "s", BD_PROP_STRING },
};

static const BdProperty *bd_property_find(const BdProperty *props, size_t count,
                                          const char *name) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(props[i].name, name) == 0) return &props[i];
    }
    return NULL;
}

static void bd_append_property_value(DBusMessageIter *variant, const BdProperty *prop) {
    const char *string_value = "";
    dbus_bool_t bool_value = FALSE;
    uint32_t uint_value = 0;
    int32_t int_value = 0;
    switch (prop->kind) {
        case BD_PROP_STRING:
            if (prop->signature[0] == 's' && prop->signature[1] == '\0') {
                if (strcmp(prop->name, "Status") == 0) {
                    /* The two property tables contain different Status values. */
                    if (prop == &bd_sni_properties[4]) string_value = bd_sni_status_value();
                    else string_value = bd_menu_status_value();
                } else if (strcmp(prop->name, "Category") == 0) string_value = "ApplicationStatus";
                else if (strcmp(prop->name, "Id") == 0) string_value = "blooddrive";
                else if (strcmp(prop->name, "Title") == 0) string_value = bd_tray.title;
                else if (strcmp(prop->name, "Tooltip") == 0 ||
                         strcmp(prop->name, "ToolTip") == 0) string_value = bd_tray.tooltip;
                else if (strcmp(prop->name, "Menu") == 0) string_value = BD_TRAY_MENU_PATH;
                else if (strcmp(prop->name, "IconName") == 0) string_value = "blooddrive";
                else if (strcmp(prop->name, "TextDirection") == 0) string_value = "ltr";
                dbus_message_iter_append_basic(variant, DBUS_TYPE_STRING, &string_value);
            }
            break;
        case BD_PROP_BOOL:
            if (strcmp(prop->name, "Recording") == 0) bool_value = bd_tray.recording ? TRUE : FALSE;
            else if (strcmp(prop->name, "Paused") == 0)
                bool_value = bd_tray.recording && bd_tray.recording_paused ? TRUE : FALSE;
            else if (strcmp(prop->name, "enabled") == 0 || strcmp(prop->name, "visible") == 0)
                bool_value = TRUE;
            dbus_message_iter_append_basic(variant, DBUS_TYPE_BOOLEAN, &bool_value);
            break;
        case BD_PROP_UINT32:
            uint_value = strcmp(prop->name, "Version") == 0 ? 3u : 0u;
            dbus_message_iter_append_basic(variant, DBUS_TYPE_UINT32, &uint_value);
            break;
        case BD_PROP_INT32:
            dbus_message_iter_append_basic(variant, DBUS_TYPE_INT32, &int_value);
            break;
        case BD_PROP_OBJECT_PATH:
            string_value = BD_TRAY_MENU_PATH;
            dbus_message_iter_append_basic(variant, DBUS_TYPE_OBJECT_PATH, &string_value);
            break;
        case BD_PROP_TOOLTIP: {
            DBusMessageIter tooltip;
            if (!dbus_message_iter_open_container(variant, DBUS_TYPE_STRUCT, NULL, &tooltip))
                break;
            const char *icon_name = "blooddrive";
            dbus_message_iter_append_basic(&tooltip, DBUS_TYPE_STRING, &icon_name);
            DBusMessageIter pixmaps;
            if (dbus_message_iter_open_container(&tooltip, DBUS_TYPE_ARRAY, "(iiay)", &pixmaps))
                dbus_message_iter_close_container(&tooltip, &pixmaps);
            const char *title = bd_tray.title;
            const char *description = bd_tray.tooltip;
            dbus_message_iter_append_basic(&tooltip, DBUS_TYPE_STRING, &title);
            dbus_message_iter_append_basic(&tooltip, DBUS_TYPE_STRING, &description);
            dbus_message_iter_close_container(variant, &tooltip);
            break;
        }
        case BD_PROP_EMPTY_STRING_ARRAY: {
            DBusMessageIter array;
            dbus_message_iter_open_container(variant, DBUS_TYPE_ARRAY, "s", &array);
            dbus_message_iter_close_container(variant, &array);
            break;
        }
        case BD_PROP_EMPTY_PIXMAP_ARRAY: {
            DBusMessageIter array;
            dbus_message_iter_open_container(variant, DBUS_TYPE_ARRAY, "(iiay)", &array);
            dbus_message_iter_close_container(variant, &array);
            break;
        }
    }
}

static void bd_append_property_dict(DBusMessageIter *dict, const BdProperty *prop) {
    DBusMessageIter entry, variant;
    const char *key = prop->name;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, prop->signature, &variant);
    bd_append_property_value(&variant, prop);
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(dict, &entry);
}

static void bd_emit_tooltip_properties_changed(void) {
    if (bd_tray.conn == NULL || !dbus_connection_get_is_connected(bd_tray.conn)) return;
    const BdProperty *prop = bd_property_find(
        bd_sni_properties, sizeof(bd_sni_properties) / sizeof(bd_sni_properties[0]), "ToolTip");
    if (prop == NULL) return;
    DBusMessage *signal = dbus_message_new_signal(BD_TRAY_ITEM_PATH,
                                                   BD_TRAY_PROPERTIES_INTERFACE,
                                                   "PropertiesChanged");
    if (signal == NULL) return;
    DBusMessageIter iter, changed, entry, variant, invalidated;
    dbus_message_iter_init_append(signal, &iter);
    const char *interface = BD_TRAY_SNI_INTERFACE;
    const char *name = "ToolTip";
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &interface);
    if (dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &changed)) {
        if (dbus_message_iter_open_container(&changed, DBUS_TYPE_DICT_ENTRY, NULL, &entry)) {
            dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);
            if (dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT,
                                                 "(sa(iiay)ss)", &variant)) {
                bd_append_property_value(&variant, prop);
                dbus_message_iter_close_container(&entry, &variant);
            }
            dbus_message_iter_close_container(&changed, &entry);
        }
        dbus_message_iter_close_container(&iter, &changed);
    }
    if (dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "s", &invalidated))
        dbus_message_iter_close_container(&iter, &invalidated);
    dbus_connection_send(bd_tray.conn, signal, NULL);
    dbus_connection_flush(bd_tray.conn);
    dbus_message_unref(signal);
}

// Menu item properties need the item id, so they are appended separately from
// the interface-level property table above.
static const BdProperty *bd_menu_item_property_find(const char *name) {
    return bd_property_find(bd_menu_item_properties,
                            sizeof(bd_menu_item_properties) / sizeof(bd_menu_item_properties[0]),
                            name);
}

static void bd_append_menu_item_value(DBusMessageIter *variant, const BdProperty *prop,
                                      const BdMenuItem *item) {
    if (strcmp(prop->name, "label") == 0) {
        char label_buffer[512];
        const char *label = item ? bd_menu_label(item, label_buffer, sizeof(label_buffer)) : "";
        dbus_message_iter_append_basic(variant, DBUS_TYPE_STRING, &label);
    } else if (strcmp(prop->name, "enabled") == 0) {
        dbus_bool_t value = item != NULL && bd_menu_enabled(item->id) ? TRUE : FALSE;
        dbus_message_iter_append_basic(variant, DBUS_TYPE_BOOLEAN, &value);
    } else if (strcmp(prop->name, "visible") == 0) {
        dbus_bool_t value = item != NULL ? TRUE : FALSE;
        dbus_message_iter_append_basic(variant, DBUS_TYPE_BOOLEAN, &value);
    } else if (strcmp(prop->name, "tooltip") == 0) {
        const char *tooltip = item ? bd_tray.tooltip : "";
        dbus_message_iter_append_basic(variant, DBUS_TYPE_STRING, &tooltip);
    } else if (strcmp(prop->name, "type") == 0) {
        const char *type = "standard";
        dbus_message_iter_append_basic(variant, DBUS_TYPE_STRING, &type);
    }
}

static void bd_append_menu_item_dict(DBusMessageIter *dict, const BdMenuItem *item,
                                     const char *name) {
    const BdProperty *prop = bd_menu_item_property_find(name);
    if (prop == NULL) return;
    DBusMessageIter entry, variant;
    const char *key = prop->name;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, prop->signature, &variant);
    bd_append_menu_item_value(&variant, prop, item);
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(dict, &entry);
}

// A copy of an iterator is sufficient for repeated property-name filtering.
typedef struct {
    DBusMessageIter names;
    int any;
} BdNameFilter;

static int bd_name_filter_init(DBusMessageIter *array, BdNameFilter *filter) {
    if (array == NULL || dbus_message_iter_get_arg_type(array) != DBUS_TYPE_ARRAY) return 0;
    DBusMessageIter copy;
    dbus_message_iter_recurse(array, &copy);
    filter->names = copy;
    filter->any = 0;
    DBusMessageIter scan = copy;
    while (dbus_message_iter_get_arg_type(&scan) == DBUS_TYPE_STRING) {
        filter->any = 1;
        if (!dbus_message_iter_next(&scan)) break;
    }
    return 1;
}

static int bd_name_filter_allows(const BdNameFilter *filter, const char *name) {
    if (!filter->any) return 1;
    DBusMessageIter scan = filter->names;
    while (dbus_message_iter_get_arg_type(&scan) == DBUS_TYPE_STRING) {
        const char *candidate = NULL;
        dbus_message_iter_get_basic(&scan, &candidate);
        if (candidate != NULL && strcmp(candidate, name) == 0) return 1;
        if (!dbus_message_iter_next(&scan)) break;
    }
    return 0;
}

static void bd_append_menu_item_properties(DBusMessageIter *dict, const BdMenuItem *item,
                                           const BdNameFilter *filter) {
    for (size_t i = 0; i < sizeof(bd_menu_item_properties) / sizeof(bd_menu_item_properties[0]); i++) {
        if (bd_name_filter_allows(filter, bd_menu_item_properties[i].name))
            bd_append_menu_item_dict(dict, item, bd_menu_item_properties[i].name);
    }
}

// Append one (ia{sv}av) layout node.  Child nodes are variants containing the
// same struct, as required by DBusMenu's recursive wire format.
static int bd_append_layout(DBusMessageIter *parent, int32_t id, int32_t depth,
                            const BdNameFilter *filter) {
    const BdMenuItem *item = id == 0 ? NULL : bd_menu_find(id);
    if (id != 0 && item == NULL) return 0;
    DBusMessageIter node;
    if (!dbus_message_iter_open_container(parent, DBUS_TYPE_STRUCT, NULL, &node)) return 0;
    if (!dbus_message_iter_append_basic(&node, DBUS_TYPE_INT32, &id)) return 0;
    DBusMessageIter properties;
    if (!dbus_message_iter_open_container(&node, DBUS_TYPE_ARRAY, "{sv}", &properties)) return 0;
    if (item != NULL) bd_append_menu_item_properties(&properties, item, filter);
    if (!dbus_message_iter_close_container(&node, &properties)) return 0;
    DBusMessageIter children;
    if (!dbus_message_iter_open_container(&node, DBUS_TYPE_ARRAY, "v", &children)) return 0;
    if (id == 0 && depth != 0) {
        int32_t child_depth = depth < 0 ? -1 : depth - 1;
        for (size_t i = 0; i < sizeof(bd_menu_items) / sizeof(bd_menu_items[0]); i++) {
            DBusMessageIter variant;
            if (!dbus_message_iter_open_container(&children, DBUS_TYPE_VARIANT, "(ia{sv}av)", &variant)) return 0;
            if (!bd_append_layout(&variant, bd_menu_items[i].id, child_depth, filter)) return 0;
            if (!dbus_message_iter_close_container(&children, &variant)) return 0;
        }
    }
    if (!dbus_message_iter_close_container(&node, &children)) return 0;
    return dbus_message_iter_close_container(parent, &node);
}

// ---------------------------------------------------------------------------
// Introspection and method replies.

static const char bd_sni_introspection_xml[] =
    "<node>"
    "<interface name='org.kde.StatusNotifierItem'>"
    "<property name='Category' type='s' access='read'/>"
    "<property name='Id' type='s' access='read'/>"
    "<property name='Title' type='s' access='read'/>"
    "<property name='Tooltip' type='s' access='read'/>"
    "<property name='Status' type='s' access='read'/>"
    "<property name='ToolTip' type='(sa(iiay)ss)' access='read'/>"
    "<property name='WindowId' type='i' access='read'/>"
    "<property name='IconThemePath' type='s' access='read'/>"
    "<property name='Menu' type='o' access='read'/>"
    "<property name='ItemIsMenu' type='b' access='read'/>"
    "<property name='IconName' type='s' access='read'/>"
    "<property name='IconPixmap' type='a(iiay)' access='read'/>"
    "<property name='OverlayIconName' type='s' access='read'/>"
    "<property name='OverlayIconPixmap' type='a(iiay)' access='read'/>"
    "<property name='AttentionIconName' type='s' access='read'/>"
    "<property name='AttentionIconPixmap' type='a(iiay)' access='read'/>"
    "<property name='AttentionMovieName' type='s' access='read'/>"
    "<method name='ContextMenu'><arg type='ii' direction='in'/></method>"
    "<method name='Activate'><arg type='ii' direction='in'/></method>"
    "<method name='SecondaryActivate'><arg type='ii' direction='in'/></method>"
    "<method name='ProvideXdgActivationToken'><arg type='s' direction='in'/></method>"
    "<method name='XAyatanaSecondaryActivate'><arg type='u' direction='in'/></method>"
    "<method name='Scroll'><arg type='i' direction='in'/><arg type='s' direction='in'/></method>"
    "<signal name='NewStatus'><arg type='s'/></signal>"
    "<signal name='NewTitle'/>"
    "<signal name='NewToolTip'/>"
    "</interface></node>";

static const char bd_menu_introspection_xml[] =
    "<node>"
    "<interface name='com.canonical.dbusmenu'>"
    "<property name='Version' type='u' access='read'/>"
    "<property name='TextDirection' type='s' access='read'/>"
    "<property name='Status' type='s' access='read'/>"
    "<property name='Recording' type='b' access='read'/>"
    "<property name='Paused' type='b' access='read'/>"
    "<property name='IconThemePath' type='as' access='read'/>"
    "<signal name='LayoutUpdated'><arg type='u'/><arg type='i'/></signal>"
    "<signal name='ItemsUpdated'><arg type='ai'/><arg type='ai'/></signal>"
    "<signal name='ItemActivationRequested'><arg type='i'/></signal>"
    "<method name='GetLayout'><arg type='i' direction='in'/><arg type='i' direction='in'/>"
    "<arg type='as' direction='in'/><arg type='u' direction='out'/>"
    "<arg type='(ia{sv}av)' direction='out'/></method>"
    "<method name='GetGroupProperties'><arg type='ai' direction='in'/><arg type='as' direction='in'/>"
    "<arg type='a(ia{sv})' direction='out'/></method>"
    "<method name='GetProperty'><arg type='i' direction='in'/><arg type='s' direction='in'/>"
    "<arg type='v' direction='out'/></method>"
    "<method name='Event'><arg type='i' direction='in'/><arg type='s' direction='in'/>"
    "<arg type='v' direction='in'/><arg type='u' direction='in'/></method>"
    "<method name='EventGroup'><arg type='a(isvu)' direction='in'/><arg type='ai' direction='out'/></method>"
    "<method name='AboutToShow'><arg type='i' direction='in'/><arg type='b' direction='out'/></method>"
    "<method name='AboutToShowGroup'><arg type='ai' direction='in'/><arg type='ai' direction='out'/>"
    "<arg type='ai' direction='out'/></method>"
    "</interface></node>";

// libdbus requires the connection for both method returns and errors.  These
// helpers are wrapped by the object handler, which has that connection.
static DBusHandlerResult bd_send_empty(DBusConnection *conn, DBusMessage *message) {
    DBusMessage *reply = dbus_message_new_method_return(message);
    if (reply == NULL) return DBUS_HANDLER_RESULT_NEED_MEMORY;
    dbus_bool_t ok = dbus_connection_send(conn, reply, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return ok ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NEED_MEMORY;
}

static DBusHandlerResult bd_send_error(DBusConnection *conn, DBusMessage *message,
                                       const char *name, const char *format, ...) {
    char text[256];
    va_list ap;
    va_start(ap, format);
    vsnprintf(text, sizeof(text), format, ap);
    va_end(ap);
    DBusMessage *reply = dbus_message_new_error(message, name, text);
    if (reply == NULL) return DBUS_HANDLER_RESULT_NEED_MEMORY;
    dbus_bool_t ok = dbus_connection_send(conn, reply, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return ok ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NEED_MEMORY;
}

static DBusHandlerResult bd_send_xml(DBusConnection *conn, DBusMessage *message,
                                     const char *xml) {
    DBusMessage *reply = dbus_message_new_method_return(message);
    if (reply == NULL) return DBUS_HANDLER_RESULT_NEED_MEMORY;
    DBusMessageIter iter;
    dbus_message_iter_init_append(reply, &iter);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &xml);
    dbus_bool_t ok = dbus_connection_send(conn, reply, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return ok ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NEED_MEMORY;
}

static int bd_message_args_ii(DBusMessage *message) {
    DBusMessageIter iter;
    if (!dbus_message_iter_init(message, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_INT32) return 0;
    if (!dbus_message_iter_next(&iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_INT32) return 0;
    return !dbus_message_iter_next(&iter);
}

static int bd_message_args_i(DBusMessage *message) {
    DBusMessageIter iter;
    if (!dbus_message_iter_init(message, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_INT32) return 0;
    return !dbus_message_iter_next(&iter);
}

// ---------------------------------------------------------------------------
// StatusNotifierItem methods.

static int bd_intent_backend_available(void) {
    int sni_live = bd_tray.registered && bd_tray.conn != NULL &&
                   dbus_connection_get_is_connected(bd_tray.conn);
    return sni_live || bd_tray.x11_fallback;
}

static int bd_activate_intent(void) {
    if (!bd_intent_backend_available()) {
        bd_set_error("No StatusNotifierItem or live X11 tray is available; activation was not delivered; GNOME AppIndicator is unavailable");
        return -1;
    }
    if (bd_tray.activations != UINT32_MAX) bd_tray.activations++;
    bd_queue_event(BLOODDRIVE_TRAY_EVENT_ACTIVATED);
    return 0;
}

static DBusHandlerResult bd_sni_method(DBusConnection *conn, DBusMessage *message,
                                       const char *member) {
    if (strcmp(member, "Activate") == 0 || strcmp(member, "SecondaryActivate") == 0) {
        if (!bd_message_args_ii(message))
            return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "Activate expects (ii)");
        if (bd_activate_intent() != 0)
            return bd_send_error(conn, message, DBUS_ERROR_FAILED, "activation is unavailable");
        return bd_send_empty(conn, message);
    }
    if (strcmp(member, "XAyatanaSecondaryActivate") == 0) {
        DBusMessageIter iter;
        if (!dbus_message_iter_init(message, &iter) ||
            dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_UINT32 ||
            dbus_message_iter_next(&iter))
            return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS,
                                 "XAyatanaSecondaryActivate expects (u)");
        if (bd_activate_intent() != 0)
            return bd_send_error(conn, message, DBUS_ERROR_FAILED, "activation is unavailable");
        return bd_send_empty(conn, message);
    }
    if (strcmp(member, "ProvideXdgActivationToken") == 0) {
        DBusMessageIter iter;
        if (!dbus_message_iter_init(message, &iter) ||
            dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING ||
            dbus_message_iter_next(&iter))
            return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS,
                                 "ProvideXdgActivationToken expects (s)");
        // The token is an activation request; the Blood owner remains responsible
        // for mapping it to its native window.
        if (bd_activate_intent() != 0)
            return bd_send_error(conn, message, DBUS_ERROR_FAILED, "activation is unavailable");
        return bd_send_empty(conn, message);
    }
    if (strcmp(member, "ContextMenu") == 0) {
        if (!bd_message_args_ii(message))
            return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "ContextMenu expects (ii)");
        bd_queue_event(BLOODDRIVE_TRAY_EVENT_MENU_OPEN);
        return bd_send_empty(conn, message);
    }
    if (strcmp(member, "Scroll") == 0) {
        DBusMessageIter iter;
        if (!dbus_message_iter_init(message, &iter) ||
            dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_INT32 ||
            !dbus_message_iter_next(&iter) ||
            dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING ||
            dbus_message_iter_next(&iter))
            return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "Scroll expects (is)");
        // Scrolling has no BloodDrive action in this small slice.
        return bd_send_empty(conn, message);
    }
    return bd_send_error(conn, message, DBUS_ERROR_UNKNOWN_METHOD,
                         "Unknown StatusNotifierItem method %s", member);
}

// ---------------------------------------------------------------------------
// DBusMenu methods.

int64_t blooddrive_tray_show(int64_t visible);

static int bd_menu_action(int32_t id) {
    switch (id) {
        case BLOODDRIVE_TRAY_MENU_ACTIVATE:
            return bd_activate_intent();
        case BLOODDRIVE_TRAY_MENU_SHOW:
            return blooddrive_tray_show(1) == 0 ? 0 : -1;
        case BLOODDRIVE_TRAY_MENU_HIDE:
            return blooddrive_tray_show(0) == 0 ? 0 : -1;
        case BLOODDRIVE_TRAY_MENU_RECORD_START:
            bd_queue_event(BLOODDRIVE_TRAY_EVENT_MENU_RECORD_START);
            return 0;
        case BLOODDRIVE_TRAY_MENU_RECORD_STOP:
            bd_queue_event(BLOODDRIVE_TRAY_EVENT_MENU_RECORD_STOP);
            return 0;
        case BLOODDRIVE_TRAY_MENU_PAUSE:
            bd_queue_event(BLOODDRIVE_TRAY_EVENT_MENU_PAUSE);
            return 0;
        case BLOODDRIVE_TRAY_MENU_RESUME:
            bd_queue_event(BLOODDRIVE_TRAY_EVENT_MENU_RESUME);
            return 0;
        case BLOODDRIVE_TRAY_MENU_RECORDING_STATUS:
            bd_queue_event(BLOODDRIVE_TRAY_EVENT_MENU_RECORDING_STATUS);
            return 0;
        case BLOODDRIVE_TRAY_MENU_QUIT:
            bd_queue_event(BLOODDRIVE_TRAY_EVENT_MENU_QUIT);
            return 0;
        default:
            return -1;
    }
}

static DBusHandlerResult bd_menu_get_layout(DBusConnection *conn, DBusMessage *message) {
    DBusMessageIter iter;
    int32_t parent_id = 0, depth = 0;
    if (!dbus_message_iter_init(message, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_INT32) goto invalid;
    dbus_message_iter_get_basic(&iter, &parent_id);
    if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_INT32) goto invalid;
    dbus_message_iter_get_basic(&iter, &depth);
    if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) goto invalid;
    BdNameFilter filter;
    if (!bd_name_filter_init(&iter, &filter)) goto invalid;
    if (parent_id != 0 && bd_menu_find(parent_id) == NULL)
        return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "No menu item %d", parent_id);
    DBusMessage *reply = dbus_message_new_method_return(message);
    if (reply == NULL) return DBUS_HANDLER_RESULT_NEED_MEMORY;
    DBusMessageIter out;
    dbus_message_iter_init_append(reply, &out);
    uint32_t revision = bd_tray.revision;
    dbus_message_iter_append_basic(&out, DBUS_TYPE_UINT32, &revision);
    if (!bd_append_layout(&out, parent_id, depth, &filter)) {
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    dbus_bool_t ok = dbus_connection_send(conn, reply, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return ok ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NEED_MEMORY;
invalid:
    return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS,
                         "GetLayout expects (iias)");
}

static DBusHandlerResult bd_menu_get_group_properties(DBusConnection *conn,
                                                      DBusMessage *message) {
    DBusMessageIter iter, ids;
    if (!dbus_message_iter_init(message, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) goto invalid;
    dbus_message_iter_recurse(&iter, &ids);
    if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) goto invalid;
    BdNameFilter filter;
    if (!bd_name_filter_init(&iter, &filter)) goto invalid;
    DBusMessage *reply = dbus_message_new_method_return(message);
    if (reply == NULL) return DBUS_HANDLER_RESULT_NEED_MEMORY;
    DBusMessageIter out, result;
    dbus_message_iter_init_append(reply, &out);
    if (!dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "(ia{sv})", &result)) {
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    DBusMessageIter scan = ids;
    while (dbus_message_iter_get_arg_type(&scan) == DBUS_TYPE_INT32) {
        int32_t id = 0;
        dbus_message_iter_get_basic(&scan, &id);
        if (id == 0 || bd_menu_find(id) != NULL) {
            DBusMessageIter node, props;
            if (!dbus_message_iter_open_container(&result, DBUS_TYPE_STRUCT, NULL, &node) ||
                !dbus_message_iter_append_basic(&node, DBUS_TYPE_INT32, &id) ||
                !dbus_message_iter_open_container(&node, DBUS_TYPE_ARRAY, "{sv}", &props)) {
                dbus_message_unref(reply);
                return DBUS_HANDLER_RESULT_NEED_MEMORY;
            }
            if (id != 0) bd_append_menu_item_properties(&props, bd_menu_find(id), &filter);
            if (!dbus_message_iter_close_container(&node, &props) ||
                !dbus_message_iter_close_container(&result, &node)) {
                dbus_message_unref(reply);
                return DBUS_HANDLER_RESULT_NEED_MEMORY;
            }
        }
        if (!dbus_message_iter_next(&scan)) break;
    }
    if (!dbus_message_iter_close_container(&out, &result)) {
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    dbus_bool_t ok = dbus_connection_send(conn, reply, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return ok ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NEED_MEMORY;
invalid:
    return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS,
                         "GetGroupProperties expects (aias)");
}

static DBusHandlerResult bd_menu_get_property(DBusConnection *conn, DBusMessage *message) {
    DBusMessageIter iter;
    int32_t id = 0;
    const char *name = NULL;
    if (!dbus_message_iter_init(message, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_INT32) goto invalid;
    dbus_message_iter_get_basic(&iter, &id);
    if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING) goto invalid;
    dbus_message_iter_get_basic(&iter, &name);
    if (dbus_message_iter_next(&iter) || id == 0) goto invalid;
    const BdMenuItem *item = bd_menu_find(id);
    const BdProperty *prop = bd_menu_item_property_find(name);
    if (item == NULL || prop == NULL)
        return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "Unknown menu property %s", name);
    DBusMessage *reply = dbus_message_new_method_return(message);
    if (reply == NULL) return DBUS_HANDLER_RESULT_NEED_MEMORY;
    DBusMessageIter out, variant;
    dbus_message_iter_init_append(reply, &out);
    if (!dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, prop->signature, &variant)) {
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    bd_append_menu_item_value(&variant, prop, item);
    if (!dbus_message_iter_close_container(&out, &variant)) {
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    dbus_bool_t ok = dbus_connection_send(conn, reply, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return ok ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NEED_MEMORY;
invalid:
    return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "GetProperty expects (is)");
}

static int bd_menu_event_parts(DBusMessageIter *iter, int32_t *id, const char **event_id) {
    if (iter == NULL || dbus_message_iter_get_arg_type(iter) != DBUS_TYPE_INT32) return 0;
    dbus_message_iter_get_basic(iter, id);
    if (!dbus_message_iter_next(iter) || dbus_message_iter_get_arg_type(iter) != DBUS_TYPE_STRING) return 0;
    dbus_message_iter_get_basic(iter, event_id);
    if (!dbus_message_iter_next(iter) || dbus_message_iter_get_arg_type(iter) != DBUS_TYPE_VARIANT) return 0;
    if (!dbus_message_iter_next(iter) || dbus_message_iter_get_arg_type(iter) != DBUS_TYPE_UINT32) return 0;
    return 1;
}

static DBusHandlerResult bd_menu_event(DBusConnection *conn, DBusMessage *message) {
    DBusMessageIter iter;
    int32_t id = 0;
    const char *event_id = NULL;
    if (!dbus_message_iter_init(message, &iter) || !bd_menu_event_parts(&iter, &id, &event_id) ||
        dbus_message_iter_next(&iter))
        return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "Event expects (isvu)");
    if (bd_menu_find(id) == NULL)
        return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "No menu item %d", id);
    if (strcmp(event_id, "clicked") == 0 && bd_menu_action(id) != 0)
        return bd_send_error(conn, message, DBUS_ERROR_FAILED, "menu action is unavailable");
    return bd_send_empty(conn, message);
}

static DBusHandlerResult bd_menu_event_group(DBusConnection *conn, DBusMessage *message) {
    DBusMessageIter iter, events;
    if (!dbus_message_iter_init(message, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY)
        return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "EventGroup expects (a(isvu))");
    dbus_message_iter_recurse(&iter, &events);
    if (dbus_message_iter_next(&iter))
        return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "EventGroup expects (a(isvu))");
    DBusMessage *reply = dbus_message_new_method_return(message);
    if (reply == NULL) return DBUS_HANDLER_RESULT_NEED_MEMORY;
    DBusMessageIter out, errors;
    dbus_message_iter_init_append(reply, &out);
    if (!dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "i", &errors)) {
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    DBusMessageIter scan = events;
    while (dbus_message_iter_get_arg_type(&scan) == DBUS_TYPE_STRUCT) {
        DBusMessageIter event;
        dbus_message_iter_recurse(&scan, &event);
        int32_t id = 0;
        const char *event_id = NULL;
        if (!bd_menu_event_parts(&event, &id, &event_id) || dbus_message_iter_next(&event)) {
            dbus_message_unref(reply);
            return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "Malformed EventGroup entry");
        }
        if (bd_menu_find(id) == NULL) {
            if (!dbus_message_iter_append_basic(&errors, DBUS_TYPE_INT32, &id)) {
                dbus_message_unref(reply);
                return DBUS_HANDLER_RESULT_NEED_MEMORY;
            }
        } else if (strcmp(event_id, "clicked") == 0 && bd_menu_action(id) != 0) {
            dbus_message_unref(reply);
            return bd_send_error(conn, message, DBUS_ERROR_FAILED, "menu action is unavailable");
        }
        if (!dbus_message_iter_next(&scan)) break;
    }
    if (!dbus_message_iter_close_container(&out, &errors)) {
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    dbus_bool_t ok = dbus_connection_send(conn, reply, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return ok ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NEED_MEMORY;
}

static DBusHandlerResult bd_menu_about_to_show(DBusConnection *conn, DBusMessage *message) {
    if (!bd_message_args_i(message))
        return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "AboutToShow expects (i)");
    DBusMessageIter iter;
    int32_t id = 0;
    dbus_message_iter_init(message, &iter);
    dbus_message_iter_get_basic(&iter, &id);
    if (id != 0 && bd_menu_find(id) == NULL)
        return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "No menu item %d", id);
    DBusMessage *reply = dbus_message_new_method_return(message);
    if (reply == NULL) return DBUS_HANDLER_RESULT_NEED_MEMORY;
    DBusMessageIter out;
    dbus_message_iter_init_append(reply, &out);
    dbus_bool_t needed = FALSE;
    dbus_message_iter_append_basic(&out, DBUS_TYPE_BOOLEAN, &needed);
    dbus_bool_t ok = dbus_connection_send(conn, reply, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return ok ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NEED_MEMORY;
}

static DBusHandlerResult bd_menu_about_to_show_group(DBusConnection *conn,
                                                     DBusMessage *message) {
    DBusMessageIter iter, ids;
    if (!dbus_message_iter_init(message, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY)
        return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "AboutToShowGroup expects (ai)");
    dbus_message_iter_recurse(&iter, &ids);
    if (dbus_message_iter_next(&iter))
        return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "AboutToShowGroup expects (ai)");
    DBusMessage *reply = dbus_message_new_method_return(message);
    if (reply == NULL) return DBUS_HANDLER_RESULT_NEED_MEMORY;
    DBusMessageIter out, updates, errors;
    dbus_message_iter_init_append(reply, &out);
    if (!dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "i", &updates) ||
        !dbus_message_iter_close_container(&out, &updates) ||
        !dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "i", &errors)) {
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    DBusMessageIter scan = ids;
    while (dbus_message_iter_get_arg_type(&scan) == DBUS_TYPE_INT32) {
        int32_t id = 0;
        dbus_message_iter_get_basic(&scan, &id);
        if (id != 0 && bd_menu_find(id) == NULL &&
            !dbus_message_iter_append_basic(&errors, DBUS_TYPE_INT32, &id)) {
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_NEED_MEMORY;
        }
        if (!dbus_message_iter_next(&scan)) break;
    }
    if (!dbus_message_iter_close_container(&out, &errors)) {
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    dbus_bool_t ok = dbus_connection_send(conn, reply, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return ok ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NEED_MEMORY;
}

static DBusHandlerResult bd_menu_method(DBusConnection *conn, DBusMessage *message,
                                        const char *member) {
    if (strcmp(member, "GetLayout") == 0) return bd_menu_get_layout(conn, message);
    if (strcmp(member, "GetGroupProperties") == 0) return bd_menu_get_group_properties(conn, message);
    if (strcmp(member, "GetProperty") == 0) return bd_menu_get_property(conn, message);
    if (strcmp(member, "Event") == 0) return bd_menu_event(conn, message);
    if (strcmp(member, "EventGroup") == 0) return bd_menu_event_group(conn, message);
    if (strcmp(member, "AboutToShow") == 0) return bd_menu_about_to_show(conn, message);
    if (strcmp(member, "AboutToShowGroup") == 0) return bd_menu_about_to_show_group(conn, message);
    return bd_send_error(conn, message, DBUS_ERROR_UNKNOWN_METHOD,
                         "Unknown DBusMenu method %s", member);
}

// ---------------------------------------------------------------------------
// org.freedesktop.DBus.Properties and Introspectable.

static DBusHandlerResult bd_properties(DBusConnection *conn, DBusMessage *message,
                                       int menu_object) {
    DBusMessageIter iter;
    const char *interface = NULL;
    const char *property = NULL;
    const char *member = dbus_message_get_member(message);
    int get_all = member != NULL && strcmp(member, "GetAll") == 0;
    if (!dbus_message_iter_init(message, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING) goto invalid;
    dbus_message_iter_get_basic(&iter, &interface);
    if (!get_all) {
        if (!dbus_message_iter_next(&iter) ||
            dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING) goto invalid;
        dbus_message_iter_get_basic(&iter, &property);
        if (dbus_message_iter_next(&iter)) goto invalid;
    } else if (dbus_message_iter_next(&iter)) goto invalid;
    const char *wanted = menu_object ? BD_TRAY_MENU_INTERFACE : BD_TRAY_SNI_INTERFACE;
    if (interface == NULL || strcmp(interface, wanted) != 0)
        return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS,
                             "Property interface does not match this object");
    const BdProperty *props = menu_object ? bd_menu_interface_properties : bd_sni_properties;
    size_t count = menu_object ?
        sizeof(bd_menu_interface_properties) / sizeof(bd_menu_interface_properties[0]) :
        sizeof(bd_sni_properties) / sizeof(bd_sni_properties[0]);
    if (!get_all) {
        const BdProperty *prop = bd_property_find(props, count, property);
        if (prop == NULL)
            return bd_send_error(conn, message, DBUS_ERROR_UNKNOWN_PROPERTY,
                                 "Unknown property %s", property ? property : "");
        DBusMessage *reply = dbus_message_new_method_return(message);
        if (reply == NULL) return DBUS_HANDLER_RESULT_NEED_MEMORY;
        DBusMessageIter out, variant;
        dbus_message_iter_init_append(reply, &out);
        if (!dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, prop->signature, &variant)) {
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_NEED_MEMORY;
        }
        bd_append_property_value(&variant, prop);
        if (!dbus_message_iter_close_container(&out, &variant)) {
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_NEED_MEMORY;
        }
        dbus_bool_t ok = dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        return ok ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    DBusMessage *reply = dbus_message_new_method_return(message);
    if (reply == NULL) return DBUS_HANDLER_RESULT_NEED_MEMORY;
    DBusMessageIter out, dict;
    dbus_message_iter_init_append(reply, &out);
    if (!dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "{sv}", &dict)) {
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    for (size_t i = 0; i < count; i++) bd_append_property_dict(&dict, &props[i]);
    if (!dbus_message_iter_close_container(&out, &dict)) {
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_NEED_MEMORY;
    }
    dbus_bool_t ok = dbus_connection_send(conn, reply, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return ok ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NEED_MEMORY;
invalid:
    return bd_send_error(conn, message, DBUS_ERROR_INVALID_ARGS,
                         get_all ? "GetAll expects (s)" : "Get expects (ss)");
}

static DBusHandlerResult bd_object_message(DBusConnection *conn, DBusMessage *message, void *user_data) {
    (void)user_data;
    const char *path = dbus_message_get_path(message);
    const char *interface = dbus_message_get_interface(message);
    const char *member = dbus_message_get_member(message);
    if (path == NULL || member == NULL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    int item_object = strcmp(path, BD_TRAY_ITEM_PATH) == 0;
    int menu_object = strcmp(path, BD_TRAY_MENU_PATH) == 0;
    if (!item_object && !menu_object) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    if (interface != NULL && strcmp(interface, BD_TRAY_PROPERTIES_INTERFACE) == 0)
        return bd_properties(conn, message, menu_object);
    if (interface != NULL && strcmp(interface, BD_TRAY_INTROSPECTABLE_INTERFACE) == 0 &&
        strcmp(member, "Introspect") == 0)
        return bd_send_xml(conn, message, menu_object ? bd_menu_introspection_xml : bd_sni_introspection_xml);
    if (interface != NULL && strcmp(interface, BD_TRAY_SNI_INTERFACE) == 0 && item_object)
        return bd_sni_method(conn, message, member);
    if (interface != NULL && strcmp(interface, BD_TRAY_MENU_INTERFACE) == 0 && menu_object)
        return bd_menu_method(conn, message, member);
    return bd_send_error(conn, message, DBUS_ERROR_UNKNOWN_INTERFACE,
                         "Interface is not exported at %s", path);
}

static const DBusObjectPathVTable bd_object_vtable = {
    .message_function = bd_object_message,
    .unregister_function = NULL,
};

// ---------------------------------------------------------------------------
// Private connection, watcher registration, and lifecycle.

static DBusHandlerResult bd_connection_filter(DBusConnection *conn, DBusMessage *message,
                                              void *user_data) {
    (void)conn;
    (void)user_data;
    if (dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_SIGNAL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    const char *interface = dbus_message_get_interface(message);
    const char *member = dbus_message_get_member(message);
    if (interface == NULL || member == NULL || strcmp(interface, DBUS_INTERFACE_DBUS) != 0)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    DBusMessageIter iter;
    if (!dbus_message_iter_init(message, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    const char *name = NULL;
    dbus_message_iter_get_basic(&iter, &name);
    if (name == NULL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    if (strcmp(member, "NameOwnerChanged") == 0) {
        if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING)
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        const char *old_owner = NULL;
        dbus_message_iter_get_basic(&iter, &old_owner);
        (void)old_owner;
        if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING)
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        const char *new_owner = NULL;
        dbus_message_iter_get_basic(&iter, &new_owner);
        if (strcmp(name, BD_TRAY_WATCHER_KDE) == 0 || strcmp(name, BD_TRAY_WATCHER_FREEDESKTOP) == 0) {
            if (new_owner != NULL && new_owner[0] != '\0') bd_tray.watcher_restarted = 1;
            else bd_tray.watcher_lost = 1;
        }
    } else if (strcmp(member, "NameLost") == 0 && bd_tray.name[0] != '\0' &&
               strcmp(name, bd_tray.name) == 0) {
        bd_tray.name_lost = 1;
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static int bd_add_match(const char *name, int *installed) {
    char rule[512];
    snprintf(rule, sizeof(rule),
             "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
             "member='NameOwnerChanged',arg0='%s'", name);
    DBusError error;
    dbus_error_init(&error);
    dbus_bus_add_match(bd_tray.conn, rule, &error);
    if (dbus_error_is_set(&error)) {
        bd_set_error("cannot watch %s: %s", name, error.message ? error.message : "D-Bus error");
        dbus_error_free(&error);
        return -1;
    }
    dbus_error_free(&error);
    *installed = 1;
    return 0;
}

static int bd_register_watcher(void) {
    static const char *watchers[] = { BD_TRAY_WATCHER_KDE, BD_TRAY_WATCHER_FREEDESKTOP };
    char last_error[256] = "StatusNotifierWatcher is unavailable";
    for (size_t i = 0; i < sizeof(watchers) / sizeof(watchers[0]); i++) {
        DBusMessage *message = dbus_message_new_method_call(
            watchers[i], BD_TRAY_WATCHER_PATH, watchers[i], "RegisterStatusNotifierItem");
        if (message == NULL) {
            bd_set_error("out of memory registering StatusNotifierItem");
            return -1;
        }
        DBusMessageIter iter;
        dbus_message_iter_init_append(message, &iter);
        const char *service = bd_tray.name;
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &service);
        DBusError error;
        dbus_error_init(&error);
        DBusMessage *reply = dbus_connection_send_with_reply_and_block(
            bd_tray.conn, message, BD_TRAY_CALL_MS, &error);
        dbus_message_unref(message);
        if (reply != NULL) {
            dbus_message_unref(reply);
            dbus_error_free(&error);
            /* SNI is the preferred backend.  Do not leave a second, embedded
             * icon alive when a watcher returns during fallback use. */
            if (bd_tray.x11_fallback) bd_x11_destroy();
            bd_tray.registered = 1;
            bd_tray.watcher_lost = 0;
            bd_tray.watcher_restarted = 0;
            bd_set_error("");
            return 0;
        }
        snprintf(last_error, sizeof(last_error), "%s: %s", watchers[i],
                 error.message ? error.message : "registration failed");
        dbus_error_free(&error);
    }
    bd_tray.registered = 0;
    bd_set_error("StatusNotifierWatcher unavailable (%s); GNOME AppIndicator is unavailable (dynamic libappindicator not implemented); use the X11 fallback if available",
                 last_error);
    return -1;
}

static void bd_reset_state(void) {
    bd_tray.conn = NULL;
    bd_tray.name[0] = '\0';
    bd_tray.unique_name[0] = '\0';
    bd_tray.owns_name = 0;
    bd_tray.item_exported = 0;
    bd_tray.menu_exported = 0;
    bd_tray.filter_installed = 0;
    bd_tray.match_kde = 0;
    bd_tray.match_freedesktop = 0;
    bd_tray.registered = 0;
    bd_tray.visible = 0;
    bd_tray.needs_attention = 0;
    bd_tray.recording = 0;
    bd_tray.recording_paused = 0;
    snprintf(bd_tray.title, sizeof(bd_tray.title), "BloodDrive");
    bd_tray.tooltip[0] = '\0';
    /* X11 resources are owned separately and are destroyed explicitly by the
     * process which owns the fallback.  A fork child discards only its copy. */
    bd_tray.watcher_lost = 0;
    bd_tray.watcher_restarted = 0;
    bd_tray.name_lost = 0;
    bd_tray.disconnected = 0;
    bd_tray.revision = 1;
    bd_tray.activations = 0;
    bd_tray.pending_events = 0;
}

/*
 * A forked child inherits the connection object and its atexit handler, but it
 * must not release the parent's well-known name through the shared socket.
 * Close only the child's descriptor/object copy and discard all inherited
 * state.  The parent keeps its connection and registration intact.
 */
static void bd_tray_fork_child(void) {
    DBusConnection *conn = bd_tray.conn;
    bd_tray.conn = NULL;
    /* Do not call XCloseDisplay in the child: the parent still owns the X
     * connection and its embedded window.  The inherited descriptor is closed
     * by process exit without releasing the parent's X resources. */
    bd_x11.display = NULL;
    bd_x11.window = 0;
    bd_x11.owner = 0;
    bd_tray.x11_fallback = 0;
    if (conn != NULL) {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
    }
    bd_reset_state();
    bd_tray_owner_pid = getpid();
}

static int bd_shutdown_inner(int preserve_error) {
    int result = 0;
    DBusConnection *conn = bd_tray.conn;
    if (conn != NULL) {
        if (bd_tray.item_exported) {
            dbus_connection_unregister_object_path(conn, BD_TRAY_ITEM_PATH);
            bd_tray.item_exported = 0;
        }
        if (bd_tray.menu_exported) {
            dbus_connection_unregister_object_path(conn, BD_TRAY_MENU_PATH);
            bd_tray.menu_exported = 0;
        }
        if (bd_tray.filter_installed) {
            dbus_connection_remove_filter(conn, bd_connection_filter, NULL);
            bd_tray.filter_installed = 0;
        }
        if (bd_tray.match_kde) {
            DBusError error;
            dbus_error_init(&error);
            dbus_bus_remove_match(conn,
                "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                "member='NameOwnerChanged',arg0='" BD_TRAY_WATCHER_KDE "'", &error);
            if (dbus_error_is_set(&error)) {
                bd_set_error("cannot remove KDE watcher match: %s", error.message);
                result = -1;
            }
            dbus_error_free(&error);
            bd_tray.match_kde = 0;
        }
        if (bd_tray.match_freedesktop) {
            DBusError error;
            dbus_error_init(&error);
            dbus_bus_remove_match(conn,
                "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                "member='NameOwnerChanged',arg0='" BD_TRAY_WATCHER_FREEDESKTOP "'", &error);
            if (dbus_error_is_set(&error)) {
                bd_set_error("cannot remove freedesktop watcher match: %s", error.message);
                result = -1;
            }
            dbus_error_free(&error);
            bd_tray.match_freedesktop = 0;
        }
        if (bd_tray.owns_name && bd_tray.name[0] != '\0' &&
            dbus_connection_get_is_connected(conn)) {
            DBusError error;
            dbus_error_init(&error);
            (void)dbus_bus_release_name(conn, bd_tray.name, &error);
            if (dbus_error_is_set(&error)) {
                bd_set_error("cannot release StatusNotifierItem name: %s", error.message);
                result = -1;
            }
            dbus_error_free(&error);
        }
        dbus_connection_flush(conn);
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
    }
    char saved_error[sizeof(bd_tray.error)];
    if (preserve_error) snprintf(saved_error, sizeof(saved_error), "%s", bd_tray.error);
    bd_reset_state();
    if (preserve_error) snprintf(bd_tray.error, sizeof(bd_tray.error), "%s", saved_error);
    else bd_set_error("StatusNotifierItem is shut down and unavailable");
    return result;
}

static void bd_tray_at_exit(void) {
    /* Do not release a parent-owned name from an inherited child handler. */
    if (bd_tray_owner_pid != 0 && bd_tray_owner_pid != getpid()) {
        bd_reset_state();
        return;
    }
    (void)bd_shutdown_inner(1);
    bd_x11_destroy();
}

static int bd_emit_status(void) {
    if (bd_tray.conn == NULL || !dbus_connection_get_is_connected(bd_tray.conn)) return -1;
    DBusMessage *signal = dbus_message_new_signal(BD_TRAY_ITEM_PATH, BD_TRAY_SNI_INTERFACE, "NewStatus");
    if (signal == NULL) {
        bd_set_error("out of memory emitting NewStatus");
        return -1;
    }
    DBusMessageIter iter;
    dbus_message_iter_init_append(signal, &iter);
    const char *status = bd_sni_status_value();
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &status);
    dbus_bool_t ok = dbus_connection_send(bd_tray.conn, signal, NULL);
    dbus_message_unref(signal);
    if (!ok) {
        bd_set_error("could not emit StatusNotifierItem NewStatus");
        return -1;
    }
    dbus_connection_flush(bd_tray.conn);
    bd_emit_properties_changed(BD_TRAY_ITEM_PATH, BD_TRAY_SNI_INTERFACE,
                               "Status", 's', &status);
    return 0;
}

static int bd_handle_connection_changes(void) {
    if (bd_tray.conn != NULL && !dbus_connection_get_is_connected(bd_tray.conn) &&
        !bd_tray.disconnected) {
        bd_tray.disconnected = 1;
        bd_tray.registered = 0;
        bd_tray.owns_name = 0;
        bd_queue_event(BLOODDRIVE_TRAY_EVENT_WATCHER_LOST);
        bd_set_error("private session bus disconnected; StatusNotifierItem is unavailable; GNOME AppIndicator is unavailable");
    }
    if (bd_tray.name_lost) {
        bd_tray.name_lost = 0;
        bd_tray.owns_name = 0;
        bd_tray.registered = 0;
        bd_queue_event(BLOODDRIVE_TRAY_EVENT_WATCHER_LOST);
        bd_set_error("StatusNotifierItem well-known name was lost; GNOME AppIndicator is unavailable");
    }
    if (bd_tray.watcher_lost) {
        bd_tray.watcher_lost = 0;
        bd_tray.registered = 0;
        bd_queue_event(BLOODDRIVE_TRAY_EVENT_WATCHER_LOST);
        bd_set_error("StatusNotifierWatcher disappeared; StatusNotifierItem is unavailable; GNOME AppIndicator is unavailable");
    }
    if (bd_tray.watcher_restarted) {
        bd_tray.watcher_restarted = 0;
        if (bd_tray.conn != NULL && bd_tray.owns_name && !bd_tray.registered &&
            dbus_connection_get_is_connected(bd_tray.conn)) {
            (void)bd_register_watcher();
        }
    }
    return bd_tray.pending_events != 0;
}

// ---------------------------------------------------------------------------
// Dynamically loaded X11 system-tray/XEmbed fallback.

static int bd_x11_load(void) {
    if (bd_x11.loaded) return 0;
    if (bd_x11.handle == NULL) {
        bd_x11.handle = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
        if (bd_x11.handle == NULL) bd_x11.handle = dlopen("libX11.so", RTLD_LAZY | RTLD_LOCAL);
    }
    if (bd_x11.handle == NULL) {
        bd_set_error("X11 fallback unavailable: libX11 could not be loaded; GNOME AppIndicator is unavailable");
        return -1;
    }
#define BD_X11_LOAD(member, symbol) do { \
        *(void **)(&bd_x11.member) = dlsym(bd_x11.handle, symbol); \
        if (bd_x11.member == NULL) { \
            bd_set_error("X11 fallback unavailable: libX11 symbol %s is missing", symbol); \
            return -1; \
        } \
    } while (0)
    BD_X11_LOAD(open_display, "XOpenDisplay");
    BD_X11_LOAD(close_display, "XCloseDisplay");
    BD_X11_LOAD(default_screen, "XDefaultScreen");
    BD_X11_LOAD(default_root_window, "XDefaultRootWindow");
    BD_X11_LOAD(create_simple_window, "XCreateSimpleWindow");
    BD_X11_LOAD(destroy_window, "XDestroyWindow");
    BD_X11_LOAD(reparent_window, "XReparentWindow");
    BD_X11_LOAD(move_resize_window, "XMoveResizeWindow");
    BD_X11_LOAD(map_window, "XMapWindow");
    BD_X11_LOAD(unmap_window, "XUnmapWindow");
    BD_X11_LOAD(select_input, "XSelectInput");
    BD_X11_LOAD(sync, "XSync");
    BD_X11_LOAD(flush, "XFlush");
    BD_X11_LOAD(intern_atom, "XInternAtom");
    BD_X11_LOAD(change_property, "XChangeProperty");
    BD_X11_LOAD(store_name, "XStoreName");
    BD_X11_LOAD(get_selection_owner, "XGetSelectionOwner");
    BD_X11_LOAD(query_tree, "XQueryTree");
    BD_X11_LOAD(pending, "XPending");
    BD_X11_LOAD(next_event, "XNextEvent");
    BD_X11_LOAD(free_data, "XFree");
#undef BD_X11_LOAD
    bd_x11.loaded = 1;
    return 0;
}

static void bd_x11_destroy(void) {
    if (bd_x11.display != NULL) {
        if (bd_x11.owner != 0 && bd_x11.get_selection_owner != NULL) {
            char selection_name[64];
            snprintf(selection_name, sizeof(selection_name), "_NET_SYSTEM_TRAY_S%d", bd_x11.screen);
            Atom selection = bd_x11.intern_atom(bd_x11.display, selection_name, False);
            if (bd_x11.get_selection_owner(bd_x11.display, selection) != bd_x11.owner)
                bd_x11.window = 0; /* XCloseDisplay below releases the orphan. */
        }
        if (bd_x11.window != 0 && bd_x11.unmap_window != NULL &&
            bd_x11.destroy_window != NULL) {
            bd_x11.unmap_window(bd_x11.display, bd_x11.window);
            bd_x11.destroy_window(bd_x11.display, bd_x11.window);
            if (bd_x11.sync != NULL) bd_x11.sync(bd_x11.display, False);
        }
        if (bd_x11.close_display != NULL) bd_x11.close_display(bd_x11.display);
    }
    bd_x11.display = NULL;
    bd_x11.window = 0;
    bd_x11.owner = 0;
    bd_tray.x11_fallback = 0;
}

static int bd_x11_create_fallback(void) {
    if (bd_tray.registered) {
        bd_set_error("X11 fallback cannot be active while StatusNotifierItem is registered");
        return -1;
    }
    if (bd_tray.x11_fallback && bd_x11.display != NULL) return 0;
    if (bd_x11_load() != 0) return -1;

    Display *display = bd_x11.open_display(NULL);
    if (display == NULL) {
        const char *display_name = getenv("DISPLAY");
        bd_set_error("X11 fallback unavailable: cannot open DISPLAY=%s; GNOME AppIndicator is unavailable",
                     display_name != NULL ? display_name : "(unset)");
        bd_x11_destroy();
        return -1;
    }
    bd_x11.display = display;
    bd_x11.screen = bd_x11.default_screen(display);
    char selection_name[64];
    snprintf(selection_name, sizeof(selection_name), "_NET_SYSTEM_TRAY_S%d", bd_x11.screen);
    Atom selection = bd_x11.intern_atom(display, selection_name, False);
    Window owner = bd_x11.get_selection_owner(display, selection);
    if (owner == None) {
        bd_set_error("X11 fallback unavailable: no system-tray selection owner for %s; GNOME AppIndicator is unavailable",
                     selection_name);
        bd_x11_destroy();
        return -1;
    }
    bd_x11.owner = owner;
    Window root = bd_x11.default_root_window(display);
    Window window = bd_x11.create_simple_window(display, root, 0, 0, 24, 24, 0, 0, 0);
    if (window == None) {
        bd_set_error("X11 fallback unavailable: could not create 24x24 icon window");
        bd_x11_destroy();
        return -1;
    }
    bd_x11.window = window;
    bd_x11.store_name(display, window, "BloodDrive");
    Atom embed_info = bd_x11.intern_atom(display, "_XEMBED_INFO", False);
    /* XEmbed protocol version 0, flags 0: an embedded, static tray icon. */
    unsigned long embed[2] = { 0, 0 };
    bd_x11.change_property(display, window, embed_info, XA_CARDINAL, 32,
                           PropModeReplace, (const unsigned char *)embed, 2);
    bd_x11.select_input(display, window, ButtonPressMask | StructureNotifyMask);
    bd_x11.reparent_window(display, window, owner, 0, 0);
    bd_x11.move_resize_window(display, window, 0, 0, 24, 24);
    bd_x11.map_window(display, window);
    bd_x11.sync(display, False);

    /* Verify the actual parent, rather than merely asserting that a fallback
     * was requested.  This catches a stale or invalid selection owner. */
    Window query_root = None, query_parent = None;
    Window *children = NULL;
    unsigned int child_count = 0;
    int queried = bd_x11.query_tree(display, window, &query_root, &query_parent,
                                    &children, &child_count);
    if (children != NULL) bd_x11.free_data(children);
    if (!queried || query_parent != owner) {
        bd_set_error("X11 fallback unavailable: selection owner %lu did not embed the icon", (unsigned long)owner);
        bd_x11_destroy();
        return -1;
    }
    bd_tray.x11_fallback = 1;
    bd_set_error("X11 system-tray fallback active: 24x24 XEmbed window embedded in %s; GNOME AppIndicator is unavailable",
                 selection_name);
    return 0;
}

static void bd_x11_poll(void) {
    if (!bd_tray.x11_fallback || bd_x11.display == NULL) return;
    while (bd_x11.pending(bd_x11.display) > 0) {
        XEvent event;
        bd_x11.next_event(bd_x11.display, &event);
        if (event.type == ButtonPress && event.xbutton.window == bd_x11.window) {
            if (bd_tray.activations != UINT32_MAX) bd_tray.activations++;
            bd_queue_event(BLOODDRIVE_TRAY_EVENT_ACTIVATED);
        } else if (event.type == DestroyNotify && event.xdestroywindow.window == bd_x11.window) {
            /* DestroyNotify means the server has already removed the window. */
            bd_x11.window = 0;
            bd_x11_destroy();
            bd_set_error("X11 fallback icon window was destroyed");
            bd_queue_event(BLOODDRIVE_TRAY_EVENT_WATCHER_LOST);
            return;
        }
    }
    char selection_name[64];
    snprintf(selection_name, sizeof(selection_name), "_NET_SYSTEM_TRAY_S%d", bd_x11.screen);
    Atom selection = bd_x11.intern_atom(bd_x11.display, selection_name, False);
    if (bd_x11.get_selection_owner(bd_x11.display, selection) != bd_x11.owner) {
        bd_x11_destroy();
        bd_set_error("X11 system-tray selection owner disappeared; fallback is unavailable");
        bd_queue_event(BLOODDRIVE_TRAY_EVENT_WATCHER_LOST);
    }
}

int64_t blooddrive_tray_initialize(void) {
    if (bd_tray.title[0] == '\0') snprintf(bd_tray.title, sizeof(bd_tray.title), "BloodDrive");
    if (bd_tray.registered && bd_tray.conn != NULL &&
        dbus_connection_get_is_connected(bd_tray.conn)) return 0;
    if (!dbus_threads_init_default()) {
        bd_set_error("libdbus thread initialization failed");
        return -1;
    }
    if (!bd_tray_atexit_registered) {
        if (atexit(bd_tray_at_exit) != 0) {
            bd_set_error("could not register tray shutdown handler");
            return -1;
        }
        bd_tray_atexit_registered = 1;
    }
    if (!bd_tray_fork_registered) {
        if (pthread_atfork(NULL, NULL, bd_tray_fork_child) != 0) {
            bd_set_error("could not register tray fork handler");
            return -1;
        }
        bd_tray_fork_registered = 1;
    }
    int saved_fallback = bd_tray.x11_fallback;
    if (bd_tray.conn != NULL) (void)bd_shutdown_inner(1);
    bd_tray.x11_fallback = saved_fallback;
    DBusError error;
    dbus_error_init(&error);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
    if (conn == NULL) {
        bd_set_error("no private session bus (%s); StatusNotifierItem unavailable, X11 fallback may be used; GNOME AppIndicator is unavailable",
                     error.message ? error.message : "unknown D-Bus error");
        dbus_error_free(&error);
        bd_tray.x11_fallback = saved_fallback;
        return -1;
    }
    bd_tray.conn = conn;
    bd_tray_owner_pid = getpid();
    dbus_connection_set_exit_on_disconnect(conn, FALSE);
    if (!dbus_connection_add_filter(conn, bd_connection_filter, NULL, NULL)) {
        bd_set_error("could not install private D-Bus filter");
        (void)bd_shutdown_inner(1);
        bd_tray.x11_fallback = saved_fallback;
        return -1;
    }
    bd_tray.filter_installed = 1;
    unsigned long sequence = ++bd_tray_sequence;
    snprintf(bd_tray.name, sizeof(bd_tray.name), "org.kde.StatusNotifierItem-%ld-%lu",
             (long)getpid(), sequence);
    uint32_t name_result = dbus_bus_request_name(conn, bd_tray.name, DBUS_NAME_FLAG_DO_NOT_QUEUE, &error);
    if (dbus_error_is_set(&error) ||
        (name_result != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER &&
         name_result != DBUS_REQUEST_NAME_REPLY_ALREADY_OWNER)) {
        bd_set_error("could not own %s (%s)", bd_tray.name,
                     error.message ? error.message : "name already owned");
        dbus_error_free(&error);
        (void)bd_shutdown_inner(1);
        bd_tray.x11_fallback = saved_fallback;
        return -1;
    }
    dbus_error_free(&error);
    bd_tray.owns_name = 1;
    const char *unique = dbus_bus_get_unique_name(conn);
    if (unique != NULL) snprintf(bd_tray.unique_name, sizeof(bd_tray.unique_name), "%s", unique);
    if (!dbus_connection_register_object_path(conn, BD_TRAY_ITEM_PATH, &bd_object_vtable, NULL)) {
        bd_set_error("could not export %s", BD_TRAY_ITEM_PATH);
        (void)bd_shutdown_inner(1);
        bd_tray.x11_fallback = saved_fallback;
        return -1;
    }
    bd_tray.item_exported = 1;
    if (!dbus_connection_register_object_path(conn, BD_TRAY_MENU_PATH, &bd_object_vtable, NULL)) {
        bd_set_error("could not export %s", BD_TRAY_MENU_PATH);
        (void)bd_shutdown_inner(1);
        bd_tray.x11_fallback = saved_fallback;
        return -1;
    }
    bd_tray.menu_exported = 1;
    if (bd_add_match(BD_TRAY_WATCHER_KDE, &bd_tray.match_kde) != 0 ||
        bd_add_match(BD_TRAY_WATCHER_FREEDESKTOP, &bd_tray.match_freedesktop) != 0) {
        (void)bd_shutdown_inner(1);
        bd_tray.x11_fallback = saved_fallback;
        return -1;
    }
    bd_tray.revision = 1;
    bd_tray.visible = 0;
    bd_tray.needs_attention = 0;
    bd_tray.activations = 0;
    bd_tray.pending_events = 0;
    if (bd_register_watcher() != 0) {
        (void)bd_shutdown_inner(1);
        bd_tray.x11_fallback = saved_fallback;
        return -1;
    }
    bd_set_error("");
    return 0;
}

int64_t blooddrive_tray_show(int64_t visible) {
    if (!bd_intent_backend_available()) {
        bd_set_error("cannot show/hide tray: no StatusNotifierItem or live X11 fallback; GNOME AppIndicator is unavailable");
        return -1;
    }
    int new_visible = visible != 0;
    int old_visible = bd_tray.visible;
    int old_attention = bd_tray.needs_attention;
    int sni_live = bd_tray.registered && bd_tray.conn != NULL &&
                   dbus_connection_get_is_connected(bd_tray.conn);
    bd_tray.visible = new_visible;
    bd_tray.needs_attention = 0;
    if (sni_live && (old_visible != new_visible || old_attention != 0) &&
        bd_emit_status() != 0) {
        bd_tray.visible = old_visible;
        bd_tray.needs_attention = old_attention;
        return -1;
    }
    if (sni_live && (old_visible != new_visible || old_attention != 0))
        bd_mark_menu_changed();
    bd_queue_event(new_visible ? BLOODDRIVE_TRAY_EVENT_MENU_SHOW
                               : BLOODDRIVE_TRAY_EVENT_MENU_HIDE);
    return 0;
}

int64_t blooddrive_tray_hide(void) {
    return blooddrive_tray_show(0);
}

int64_t blooddrive_tray_activate(void) {
    return bd_activate_intent();
}

static int bd_simple_intent(uint32_t event, const char *name) {
    if (!bd_intent_backend_available()) {
        bd_set_error("%s intent unavailable: no StatusNotifierItem or live X11 fallback; GNOME AppIndicator is unavailable", name);
        return -1;
    }
    bd_queue_event(event);
    return 0;
}

int64_t blooddrive_tray_pause(void) {
    return bd_simple_intent(BLOODDRIVE_TRAY_EVENT_MENU_PAUSE, "Pause");
}

int64_t blooddrive_tray_resume(void) {
    return bd_simple_intent(BLOODDRIVE_TRAY_EVENT_MENU_RESUME, "Resume");
}

int64_t blooddrive_tray_recording_status(void) {
    return bd_simple_intent(BLOODDRIVE_TRAY_EVENT_MENU_RECORDING_STATUS, "Recording Status");
}

int64_t blooddrive_tray_record_start(void) {
    return bd_simple_intent(BLOODDRIVE_TRAY_EVENT_MENU_RECORD_START, "Start Recording");
}

int64_t blooddrive_tray_record_stop(void) {
    return bd_simple_intent(BLOODDRIVE_TRAY_EVENT_MENU_RECORD_STOP, "Stop Recording");
}

int64_t blooddrive_tray_menu_event(int64_t id) {
    if (id < 0 || id > INT32_MAX || bd_menu_find((int32_t)id) == NULL) {
        bd_set_error("unknown DBusMenu item id");
        return -1;
    }
    if (!bd_intent_backend_available()) {
        bd_set_error("DBusMenu intents require a live StatusNotifierItem or X11 fallback");
        return -1;
    }
    return bd_menu_action((int32_t)id);
}

static int bd_valid_sni_status(const char *status) {
    return status != NULL && (strcmp(status, "Active") == 0 ||
           strcmp(status, "Passive") == 0 || strcmp(status, "NeedsAttention") == 0);
}

int64_t blooddrive_tray_set_recording_state(int64_t recording, int64_t paused) {
    if ((recording != 0 && recording != 1) || (paused != 0 && paused != 1)) {
        bd_set_error("recording state expects boolean recording and paused values");
        return -1;
    }
    int new_recording = recording != 0;
    int new_paused = new_recording && paused != 0;
    if (bd_tray.recording == new_recording &&
        bd_tray.recording_paused == new_paused) return 0;
    bd_tray.recording = new_recording;
    bd_tray.recording_paused = new_paused;
    dbus_bool_t recording_value = new_recording ? TRUE : FALSE;
    dbus_bool_t paused_value = new_paused ? TRUE : FALSE;
    const char *status_value = bd_menu_status_value();
    bd_emit_properties_changed(BD_TRAY_MENU_PATH, BD_TRAY_MENU_INTERFACE,
                               "Recording", 'b', &recording_value);
    bd_emit_properties_changed(BD_TRAY_MENU_PATH, BD_TRAY_MENU_INTERFACE,
                               "Paused", 'b', &paused_value);
    bd_emit_properties_changed(BD_TRAY_MENU_PATH, BD_TRAY_MENU_INTERFACE,
                               "Status", 's', &status_value);
    bd_mark_menu_changed();
    return 0;
}

int64_t blooddrive_tray_get_recording_state(int64_t *recording, int64_t *paused) {
    if (recording == NULL && paused == NULL) return -1;
    if (recording != NULL) *recording = bd_tray.recording;
    if (paused != NULL) *paused = bd_tray.recording && bd_tray.recording_paused;
    return 0;
}

/* Single-value convenience ABI for owners which persist 0=stopped, 1=recording,
 * 2=paused. */
int64_t blooddrive_tray_set_recording_mode(int64_t state) {
    if (state == BLOODDRIVE_TRAY_RECORDING_STOPPED)
        return blooddrive_tray_set_recording_state(0, 0);
    if (state == BLOODDRIVE_TRAY_RECORDING_ACTIVE)
        return blooddrive_tray_set_recording_state(1, 0);
    if (state == BLOODDRIVE_TRAY_RECORDING_PAUSED)
        return blooddrive_tray_set_recording_state(1, 1);
    bd_set_error("unknown recording mode");
    return -1;
}

int64_t blooddrive_tray_recording_state(void) {
    if (!bd_tray.recording) return BLOODDRIVE_TRAY_RECORDING_STOPPED;
    return bd_tray.recording_paused ? BLOODDRIVE_TRAY_RECORDING_PAUSED
                                    : BLOODDRIVE_TRAY_RECORDING_ACTIVE;
}

int64_t blooddrive_tray_set_recording(int64_t recording) {
    if (recording != 0 && recording != 1) {
        bd_set_error("recording expects 0 or 1");
        return -1;
    }
    return blooddrive_tray_set_recording_state(recording,
                                                recording && bd_tray.recording_paused);
}

int64_t blooddrive_tray_set_paused(int64_t paused) {
    if (paused != 0 && paused != 1) {
        bd_set_error("paused expects 0 or 1");
        return -1;
    }
    if (paused && !bd_tray.recording) {
        bd_set_error("cannot pause while recording is stopped");
        return -1;
    }
    return blooddrive_tray_set_recording_state(bd_tray.recording, paused);
}

int64_t blooddrive_tray_set_tooltip(const char *tooltip) {
    if (tooltip == NULL) tooltip = "";
    char value[sizeof(bd_tray.tooltip)];
    if (bd_copy_string(value, sizeof(value), tooltip) < 0) {
        bd_set_error("tooltip is too long");
        return -1;
    }
    if (strcmp(value, bd_tray.tooltip) == 0) return 0;
    snprintf(bd_tray.tooltip, sizeof(bd_tray.tooltip), "%s", value);
    bd_emit_sni_text_signal("NewToolTip", bd_tray.tooltip);
    const char *tooltip_value = bd_tray.tooltip;
    bd_emit_properties_changed(BD_TRAY_ITEM_PATH, BD_TRAY_SNI_INTERFACE,
                               "Tooltip", 's', &tooltip_value);
    bd_emit_tooltip_properties_changed();
    bd_mark_menu_changed();
    return 0;
}

int64_t blooddrive_tray_get_tooltip(char *dst, int64_t cap) {
    return bd_copy_string(dst, cap, bd_tray.tooltip);
}

int64_t blooddrive_tray_set_title(const char *title) {
    if (title == NULL) {
        bd_set_error("title must not be NULL");
        return -1;
    }
    if (title[0] == '\0') title = "BloodDrive";
    char value[sizeof(bd_tray.title)];
    if (bd_copy_string(value, sizeof(value), title) < 0) {
        bd_set_error("title is too long");
        return -1;
    }
    if (strcmp(value, bd_tray.title) == 0) return 0;
    snprintf(bd_tray.title, sizeof(bd_tray.title), "%s", value);
    bd_emit_sni_text_signal("NewTitle", bd_tray.title);
    /* The standard ToolTip structure contains the current title as well. */
    bd_emit_sni_text_signal("NewToolTip", bd_tray.tooltip);
    const char *title_value = bd_tray.title;
    bd_emit_properties_changed(BD_TRAY_ITEM_PATH, BD_TRAY_SNI_INTERFACE,
                               "Title", 's', &title_value);
    bd_emit_tooltip_properties_changed();
    bd_mark_menu_changed();
    return 0;
}

int64_t blooddrive_tray_get_title(char *dst, int64_t cap) {
    return bd_copy_string(dst, cap, bd_tray.title);
}

int64_t blooddrive_tray_set_status(const char *status) {
    if (!bd_valid_sni_status(status)) {
        bd_set_error("SNI status must be Active, Passive, or NeedsAttention");
        return -1;
    }
    int old_visible = bd_tray.visible;
    int old_attention = bd_tray.needs_attention;
    if (strcmp(status, "Active") == 0) {
        bd_tray.visible = 1;
        bd_tray.needs_attention = 0;
    } else if (strcmp(status, "Passive") == 0) {
        bd_tray.visible = 0;
        bd_tray.needs_attention = 0;
    } else {
        bd_tray.needs_attention = 1;
    }
    int sni_live = bd_tray.registered && bd_tray.conn != NULL &&
                   dbus_connection_get_is_connected(bd_tray.conn);
    if (sni_live && bd_emit_status() != 0) {
        bd_tray.visible = old_visible;
        bd_tray.needs_attention = old_attention;
        return -1;
    }
    if (sni_live && (old_visible != bd_tray.visible || old_attention != bd_tray.needs_attention))
        bd_mark_menu_changed();
    return 0;
}

int64_t blooddrive_tray_get_status(char *dst, int64_t cap) {
    return bd_copy_string(dst, cap, bd_sni_status_value());
}

int64_t blooddrive_tray_set_x11_fallback(int64_t active) {
    if (active) bd_x11_poll();
    if (!active) {
        bd_x11_destroy();
        if (bd_tray.registered)
            bd_set_error("StatusNotifierItem is registered; X11 fallback is inactive");
        else
            bd_set_error("StatusNotifierItem unavailable; no live X11 fallback; GNOME AppIndicator is unavailable");
        return 0;
    }
    return bd_x11_create_fallback() == 0 ? 0 : -1;
}

int64_t blooddrive_tray_status(char *dst, int64_t cap) {
    bd_x11_poll();
    const char *status = "unavailable";
    if (bd_tray.registered && bd_tray.conn != NULL &&
        dbus_connection_get_is_connected(bd_tray.conn))
        status = bd_tray.visible ? "registered:visible" : "registered:hidden";
    else if (bd_tray.x11_fallback && bd_x11.display != NULL && bd_x11.window != 0)
        status = "x11-fallback";
    return bd_copy_string(dst, cap, status);
}

int64_t blooddrive_tray_service_name(char *dst, int64_t cap) {
    return bd_copy_string(dst, cap, bd_tray.owns_name ? bd_tray.name : "");
}

int64_t blooddrive_tray_error(char *dst, int64_t cap) {
    return bd_copy_string(dst, cap, bd_tray.error);
}

uint32_t blooddrive_tray_activation_count(void) {
    return bd_tray.activations;
}

int64_t blooddrive_tray_poll(int64_t timeout_ms) {
    if (timeout_ms < 0) timeout_ms = 0;
    if (timeout_ms > BD_TRAY_POLL_MAX_MS) timeout_ms = BD_TRAY_POLL_MAX_MS;
    bd_x11_poll();
    if (bd_tray.conn == NULL) {
        uint32_t events = bd_tray.pending_events;
        bd_tray.pending_events = 0;
        return events != 0 ? (int64_t)events : 0;
    }
    int64_t start = bd_now_ms();
    int64_t deadline = start + timeout_ms;
    for (;;) {
        int64_t now = bd_now_ms();
        int wait_ms = 0;
        if (now < deadline) {
            int64_t remaining = deadline - now;
            wait_ms = remaining > INT_MAX ? INT_MAX : (int)remaining;
        }
        if (!dbus_connection_read_write_dispatch(bd_tray.conn, wait_ms)) {
            bd_handle_connection_changes();
            bd_x11_poll();
            uint32_t events = bd_tray.pending_events;
            bd_tray.pending_events = 0;
            return events != 0 ? (int64_t)events : -1;
        }
        bd_handle_connection_changes();
        bd_x11_poll();
        if (bd_tray.pending_events != 0) {
            uint32_t events = bd_tray.pending_events;
            bd_tray.pending_events = 0;
            return (int64_t)events;
        }
        if (bd_now_ms() >= deadline) return 0;
    }
}

int64_t blooddrive_tray_shutdown(void) {
    int result = bd_shutdown_inner(0);
    bd_x11_destroy();
    bd_set_error("StatusNotifierItem and X11 fallback are shut down and unavailable; GNOME AppIndicator is unavailable");
    return result;
}
