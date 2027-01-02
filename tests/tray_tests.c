// Integration tests for blooddrive_tray.c.  The test program starts its own
// dbus-daemon, a real StatusNotifierWatcher child, and one-shot D-Bus clients.
// The parent pumps blooddrive_tray_poll() while each client waits, which is the
// same single-threaded dispatch model required by the public C ABI.

#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <dbus/dbus.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WATCHER_NAME "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define SNI_INTERFACE "org.kde.StatusNotifierItem"
#define MENU_INTERFACE "com.canonical.dbusmenu"
#define PROPERTIES_INTERFACE "org.freedesktop.DBus.Properties"
#define INTROSPECTABLE_INTERFACE "org.freedesktop.DBus.Introspectable"
#define ITEM_PATH "/StatusNotifierItem"
#define MENU_PATH "/MenuBar"
#define OTHER_NAME "org.blooddrive.TrayTest.Other"

#define MENU_ACTIVATE 1
#define MENU_SHOW 2
#define MENU_HIDE 3
#define MENU_QUIT 4
#define MENU_RECORD_START 5
#define MENU_RECORD_STOP 6
#define MENU_PAUSE 7
#define MENU_RESUME 8
#define MENU_RECORDING_STATUS 9
#define EVENT_ACTIVATED (1u << 0)
#define EVENT_MENU_OPEN (1u << 1)
#define EVENT_MENU_SHOW (1u << 2)
#define EVENT_MENU_HIDE (1u << 3)
#define EVENT_MENU_QUIT (1u << 4)
#define EVENT_WATCHER_LOST (1u << 5)
#define EVENT_MENU_RECORD_START (1u << 6)
#define EVENT_MENU_RECORD_STOP (1u << 7)
#define EVENT_MENU_PAUSE (1u << 8)
#define EVENT_MENU_RESUME (1u << 9)
#define EVENT_MENU_RECORDING_STATUS (1u << 10)
#define EVENT_SHOW EVENT_MENU_SHOW
#define EVENT_HIDE EVENT_MENU_HIDE
#define EVENT_ACTIVATE EVENT_ACTIVATED

int64_t blooddrive_tray_initialize(void);
int64_t blooddrive_tray_show(int64_t visible);
int64_t blooddrive_tray_hide(void);
int64_t blooddrive_tray_activate(void);
int64_t blooddrive_tray_menu_event(int64_t id);
int64_t blooddrive_tray_pause(void);
int64_t blooddrive_tray_resume(void);
int64_t blooddrive_tray_recording_status(void);
int64_t blooddrive_tray_record_start(void);
int64_t blooddrive_tray_record_stop(void);
int64_t blooddrive_tray_set_recording_state(int64_t recording, int64_t paused);
int64_t blooddrive_tray_get_recording_state(int64_t *recording, int64_t *paused);
int64_t blooddrive_tray_set_recording_mode(int64_t state);
int64_t blooddrive_tray_recording_state(void);
int64_t blooddrive_tray_set_recording(int64_t recording);
int64_t blooddrive_tray_set_paused(int64_t paused);
int64_t blooddrive_tray_set_tooltip(const char *tooltip);
int64_t blooddrive_tray_get_tooltip(char *dst, int64_t cap);
int64_t blooddrive_tray_set_title(const char *title);
int64_t blooddrive_tray_get_title(char *dst, int64_t cap);
int64_t blooddrive_tray_set_status(const char *status);
int64_t blooddrive_tray_get_status(char *dst, int64_t cap);
int64_t blooddrive_tray_set_x11_fallback(int64_t active);
int64_t blooddrive_tray_status(char *dst, int64_t cap);
int64_t blooddrive_tray_service_name(char *dst, int64_t cap);
int64_t blooddrive_tray_error(char *dst, int64_t cap);
uint32_t blooddrive_tray_activation_count(void);
int64_t blooddrive_tray_poll(int64_t timeout_ms);
int64_t blooddrive_tray_shutdown(void);

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

#define CLIENT_CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "client failure %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        _exit(1); \
    } \
} while (0)

static pid_t daemon_pid = -1;
static pid_t watcher_pid = -1;
static pid_t fixture_pid = -1;
static pid_t xvfb_pid = -1;
static DBusConnection *other_connection;
static uint32_t collected_events;
static char *original_bus_address;
static const char *test_program_path = "tray_tests";
static void check_status(const char *expected);
static int32_t client_property_id;
static const char *client_property_name;
static const char *client_property_expected;
static const char *client_property_title;
static int client_property_boolean;

static int64_t monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void pump_tray(int timeout_ms) {
    int64_t events = blooddrive_tray_poll(timeout_ms);
    CHECK(events >= 0);
    if (events > 0) collected_events |= (uint32_t)events;
}

static void set_bus_address(const char *address) {
    CHECK(setenv("DBUS_SESSION_BUS_ADDRESS", address, 1) == 0);
}

static void restore_bus_address(void) {
    if (original_bus_address != NULL)
        CHECK(setenv("DBUS_SESSION_BUS_ADDRESS", original_bus_address, 1) == 0);
    else
        CHECK(unsetenv("DBUS_SESSION_BUS_ADDRESS") == 0);
}

// ---------------------------------------------------------------------------
// Private dbus-daemon fixture.

static int start_daemon(void) {
    int fds[2];
    CHECK(pipe(fds) == 0);
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        close(fds[0]);
        if (dup2(fds[1], STDOUT_FILENO) < 0) _exit(127);
        close(fds[1]);
        execlp("dbus-daemon", "dbus-daemon", "--session", "--nofork", "--nopidfile",
               "--print-address=1", (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    char address[4096];
    size_t used = 0;
    int64_t deadline = monotonic_ms() + 5000;
    int eof = 0;
    while (used + 1 < sizeof(address) && monotonic_ms() < deadline) {
        struct pollfd pfd = { .fd = fds[0], .events = POLLIN, .revents = 0 };
        int ready = poll(&pfd, 1, 100);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) continue;
        ssize_t got = read(fds[0], address + used, 1);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) { eof = 1; break; }
        if (address[used++] == '\n') break;
    }
    close(fds[0]);
    if (used == 0 || eof) {
        int status = 0;
        (void)waitpid(pid, &status, 0);
        return 0; // dbus-daemon is not installed or could not start.
    }
    while (used > 0 && (address[used - 1] == '\n' || address[used - 1] == '\r')) used--;
    address[used] = '\0';
    CHECK(address[0] != '\0');
    daemon_pid = pid;
    set_bus_address(address);
    return 1;
}

static void stop_daemon(void) {
    if (daemon_pid > 0) {
        (void)kill(daemon_pid, SIGTERM);
        int status = 0;
        (void)waitpid(daemon_pid, &status, 0);
        daemon_pid = -1;
    }
}

// ---------------------------------------------------------------------------
// Real watcher child.  It owns the watcher name and implements the watcher
// method/property surface used by the tray and by the tests.

static char watcher_item[256];

static DBusHandlerResult watcher_send_empty(DBusConnection *conn, DBusMessage *message) {
    DBusMessage *reply = dbus_message_new_method_return(message);
    CLIENT_CHECK(reply != NULL);
    CLIENT_CHECK(dbus_connection_send(conn, reply, NULL));
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static DBusHandlerResult watcher_send_error(DBusConnection *conn, DBusMessage *message,
                                            const char *name, const char *text) {
    DBusMessage *reply = dbus_message_new_error(message, name, text);
    CLIENT_CHECK(reply != NULL);
    CLIENT_CHECK(dbus_connection_send(conn, reply, NULL));
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static void watcher_emit_registered(DBusConnection *conn) {
    if (watcher_item[0] == '\0') return;
    DBusMessage *signal = dbus_message_new_signal(WATCHER_PATH, WATCHER_NAME,
                                                  "StatusNotifierItemRegistered");
    if (signal == NULL) return;
    DBusMessageIter iter;
    dbus_message_iter_init_append(signal, &iter);
    const char *service = watcher_item;
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &service);
    (void)dbus_connection_send(conn, signal, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(signal);
}

static DBusHandlerResult watcher_properties(DBusConnection *conn, DBusMessage *message) {
    DBusMessageIter iter;
    const char *interface = NULL, *property = NULL;
    const char *member = dbus_message_get_member(message);
    int get_all = member != NULL && strcmp(member, "GetAll") == 0;
    if (!dbus_message_iter_init(message, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING)
        return watcher_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "missing interface");
    dbus_message_iter_get_basic(&iter, &interface);
    if (!get_all) {
        if (!dbus_message_iter_next(&iter) ||
            dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING)
            return watcher_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "missing property");
        dbus_message_iter_get_basic(&iter, &property);
    }
    if (interface == NULL || strcmp(interface, WATCHER_NAME) != 0)
        return watcher_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "wrong interface");
    if (!get_all && property != NULL && strcmp(property, "ProtocolVersion") != 0 &&
        strcmp(property, "IsStatusNotifierHostRegistered") != 0 &&
        strcmp(property, "RegisteredStatusNotifierItems") != 0)
        return watcher_send_error(conn, message, DBUS_ERROR_UNKNOWN_PROPERTY, "unknown property");
    DBusMessage *reply = dbus_message_new_method_return(message);
    CLIENT_CHECK(reply != NULL);
    DBusMessageIter out;
    dbus_message_iter_init_append(reply, &out);
    if (get_all) {
        DBusMessageIter dict;
        CLIENT_CHECK(dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "{sv}", &dict));
        const char *names[] = { "RegisteredStatusNotifierItems", "IsStatusNotifierHostRegistered", "ProtocolVersion" };
        for (size_t i = 0; i < 3; i++) {
            DBusMessageIter entry, variant;
            const char *key = names[i];
            CLIENT_CHECK(dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry));
            CLIENT_CHECK(dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key));
            if (i == 0) {
                CLIENT_CHECK(dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "as", &variant));
                DBusMessageIter array;
                CLIENT_CHECK(dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "s", &array));
                if (watcher_item[0] != '\0') {
                    const char *service = watcher_item;
                    CLIENT_CHECK(dbus_message_iter_append_basic(&array, DBUS_TYPE_STRING, &service));
                }
                CLIENT_CHECK(dbus_message_iter_close_container(&variant, &array));
            } else if (i == 1) {
                dbus_bool_t value = TRUE;
                CLIENT_CHECK(dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &variant));
                CLIENT_CHECK(dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &value));
            } else {
                int32_t value = 0;
                CLIENT_CHECK(dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "i", &variant));
                CLIENT_CHECK(dbus_message_iter_append_basic(&variant, DBUS_TYPE_INT32, &value));
            }
            CLIENT_CHECK(dbus_message_iter_close_container(&entry, &variant));
            CLIENT_CHECK(dbus_message_iter_close_container(&dict, &entry));
        }
        CLIENT_CHECK(dbus_message_iter_close_container(&out, &dict));
    } else if (property != NULL && strcmp(property, "RegisteredStatusNotifierItems") == 0) {
        DBusMessageIter variant, array;
        CLIENT_CHECK(dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "as", &variant));
        CLIENT_CHECK(dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "s", &array));
        if (watcher_item[0] != '\0') {
            const char *service = watcher_item;
            CLIENT_CHECK(dbus_message_iter_append_basic(&array, DBUS_TYPE_STRING, &service));
        }
        CLIENT_CHECK(dbus_message_iter_close_container(&variant, &array));
        CLIENT_CHECK(dbus_message_iter_close_container(&out, &variant));
    } else if (property != NULL && strcmp(property, "IsStatusNotifierHostRegistered") == 0) {
        dbus_bool_t value = TRUE;
        DBusMessageIter variant;
        CLIENT_CHECK(dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "b", &variant));
        CLIENT_CHECK(dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &value));
        CLIENT_CHECK(dbus_message_iter_close_container(&out, &variant));
    } else {
        int32_t value = 0;
        DBusMessageIter variant;
        CLIENT_CHECK(dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "i", &variant));
        CLIENT_CHECK(dbus_message_iter_append_basic(&variant, DBUS_TYPE_INT32, &value));
        CLIENT_CHECK(dbus_message_iter_close_container(&out, &variant));
    }
    CLIENT_CHECK(dbus_connection_send(conn, reply, NULL));
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static DBusHandlerResult watcher_message(DBusConnection *conn, DBusMessage *message, void *user_data) {
    (void)user_data;
    const char *path = dbus_message_get_path(message);
    const char *interface = dbus_message_get_interface(message);
    const char *member = dbus_message_get_member(message);
    if (path == NULL || strcmp(path, WATCHER_PATH) != 0 || member == NULL)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    if (interface != NULL && strcmp(interface, PROPERTIES_INTERFACE) == 0)
        return watcher_properties(conn, message);
    if (interface != NULL && strcmp(interface, WATCHER_NAME) == 0 &&
        strcmp(member, "RegisterStatusNotifierItem") == 0) {
        DBusMessageIter iter;
        const char *service = NULL;
        if (!dbus_message_iter_init(message, &iter) ||
            dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING)
            return watcher_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "expected service string");
        dbus_message_iter_get_basic(&iter, &service);
        if (service == NULL || dbus_message_iter_next(&iter))
            return watcher_send_error(conn, message, DBUS_ERROR_INVALID_ARGS, "bad service");
        snprintf(watcher_item, sizeof(watcher_item), "%s", service);
        watcher_emit_registered(conn);
        return watcher_send_empty(conn, message);
    }
    return watcher_send_error(conn, message, DBUS_ERROR_UNKNOWN_METHOD, "unknown watcher method");
}

static const DBusObjectPathVTable watcher_vtable = {
    .message_function = watcher_message,
};

static DBusHandlerResult watcher_filter(DBusConnection *conn, DBusMessage *message, void *user_data) {
    (void)conn;
    (void)user_data;
    if (dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_SIGNAL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    const char *interface = dbus_message_get_interface(message);
    const char *member = dbus_message_get_member(message);
    if (interface == NULL || member == NULL || strcmp(interface, DBUS_INTERFACE_DBUS) != 0 ||
        strcmp(member, "NameOwnerChanged") != 0 || watcher_item[0] == '\0')
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    DBusMessageIter iter;
    const char *name = NULL, *old_owner = NULL, *new_owner = NULL;
    if (!dbus_message_iter_init(message, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    dbus_message_iter_get_basic(&iter, &name);
    if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    dbus_message_iter_get_basic(&iter, &old_owner);
    (void)old_owner;
    if (!dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    dbus_message_iter_get_basic(&iter, &new_owner);
    if (name != NULL && strcmp(name, watcher_item) == 0 && new_owner != NULL && new_owner[0] == '\0')
        watcher_item[0] = '\0';
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static int start_watcher(void) {
    int ready[2];
    CHECK(pipe(ready) == 0);
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        close(ready[0]);
        watcher_item[0] = '\0';
        DBusError error;
        dbus_error_init(&error);
        DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
        if (conn == NULL) _exit(2);
        dbus_connection_set_exit_on_disconnect(conn, FALSE);
        if (!dbus_connection_add_filter(conn, watcher_filter, NULL, NULL)) _exit(3);
        if (!dbus_connection_register_object_path(conn, WATCHER_PATH, &watcher_vtable, NULL)) _exit(4);
        uint32_t result = dbus_bus_request_name(conn, WATCHER_NAME, DBUS_NAME_FLAG_DO_NOT_QUEUE, &error);
        if (dbus_error_is_set(&error) || result != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) _exit(5);
        dbus_error_free(&error);
        DBusError match_error;
        dbus_error_init(&match_error);
        dbus_bus_add_match(conn,
            "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
            "member='NameOwnerChanged'", &match_error);
        if (dbus_error_is_set(&match_error)) _exit(6);
        dbus_error_free(&match_error);
        if (write(ready[1], "R", 1) != 1) _exit(7);
        close(ready[1]);
        while (dbus_connection_get_is_connected(conn))
            if (!dbus_connection_read_write_dispatch(conn, 100)) break;
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
        exit(0);
    }
    close(ready[1]);
    char byte = 0;
    struct pollfd pfd = { .fd = ready[0], .events = POLLIN, .revents = 0 };
    int poll_result = poll(&pfd, 1, 5000);
    ssize_t got = poll_result > 0 ? read(ready[0], &byte, 1) : 0;
    close(ready[0]);
    if (got != 1 || byte != 'R') {
        int status = 0;
        (void)waitpid(pid, &status, 0);
        return -1;
    }
    watcher_pid = pid;
    return 0;
}

static void stop_watcher(void) {
    if (watcher_pid > 0) {
        (void)kill(watcher_pid, SIGTERM);
        int status = 0;
        (void)waitpid(watcher_pid, &status, 0);
        watcher_pid = -1;
    }
}

// ---------------------------------------------------------------------------
// Xvfb and dynamically loaded X11 fixture for the real XEmbed fallback.

typedef struct {
    void *handle;
    int loaded;
    Display *display;
    Window owner;
    Atom selection;
    Display *(*open_display)(const char *);
    int (*close_display)(Display *);
    int (*default_screen)(Display *);
    Window (*default_root_window)(Display *);
    Window (*create_simple_window)(Display *, Window, int, int, unsigned int,
                                   unsigned int, unsigned int, unsigned long,
                                   unsigned long);
    int (*destroy_window)(Display *, Window);
    int (*sync)(Display *, int);
    Atom (*intern_atom)(Display *, const char *, int);
    int (*set_selection_owner)(Display *, Atom, Window, unsigned long);
    Window (*get_selection_owner)(Display *, Atom);
    int (*query_tree)(Display *, Window, Window *, Window *, Window **,
                      unsigned int *);
    int (*get_window_attributes)(Display *, Window, XWindowAttributes *);
    int (*get_window_property)(Display *, Window, Atom, long, long, int, Atom,
                               Atom *, int *, unsigned long *, unsigned long *,
                               unsigned char **);
    int (*free_data)(void *);
} TestX11;

static TestX11 test_x11;

static void stop_xvfb(void);

static int test_x11_load(void) {
    if (test_x11.loaded) return 0;
    test_x11.handle = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
    if (test_x11.handle == NULL) test_x11.handle = dlopen("libX11.so", RTLD_LAZY | RTLD_LOCAL);
    if (test_x11.handle == NULL) return -1;
#define TEST_X11_LOAD(member, symbol) do { \
        *(void **)(&test_x11.member) = dlsym(test_x11.handle, symbol); \
        if (test_x11.member == NULL) return -1; \
    } while (0)
    TEST_X11_LOAD(open_display, "XOpenDisplay");
    TEST_X11_LOAD(close_display, "XCloseDisplay");
    TEST_X11_LOAD(default_screen, "XDefaultScreen");
    TEST_X11_LOAD(default_root_window, "XDefaultRootWindow");
    TEST_X11_LOAD(create_simple_window, "XCreateSimpleWindow");
    TEST_X11_LOAD(destroy_window, "XDestroyWindow");
    TEST_X11_LOAD(sync, "XSync");
    TEST_X11_LOAD(intern_atom, "XInternAtom");
    TEST_X11_LOAD(set_selection_owner, "XSetSelectionOwner");
    TEST_X11_LOAD(get_selection_owner, "XGetSelectionOwner");
    TEST_X11_LOAD(query_tree, "XQueryTree");
    TEST_X11_LOAD(get_window_attributes, "XGetWindowAttributes");
    TEST_X11_LOAD(get_window_property, "XGetWindowProperty");
    TEST_X11_LOAD(free_data, "XFree");
#undef TEST_X11_LOAD
    test_x11.loaded = 1;
    return 0;
}

static int start_xvfb(void) {
    if (test_x11_load() != 0) return 0;
    int fds[2];
    if (pipe(fds) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return 0;
    }
    if (pid == 0) {
        close(fds[0]);
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) {
            (void)dup2(nullfd, STDERR_FILENO);
            close(nullfd);
        }
        char number[32];
        snprintf(number, sizeof(number), "%d", fds[1]);
        execlp("Xvfb", "Xvfb", "-displayfd", number, "-screen", "0",
               "640x480x24", "-nolisten", "tcp", (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    char number[64] = {0};
    size_t used = 0;
    int64_t deadline = monotonic_ms() + 5000;
    while (used + 1 < sizeof(number) && monotonic_ms() < deadline) {
        struct pollfd pfd = { .fd = fds[0], .events = POLLIN, .revents = 0 };
        int ready = poll(&pfd, 1, 100);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) continue;
        ssize_t got = read(fds[0], number + used, 1);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        if (number[used++] == '\n') break;
    }
    close(fds[0]);
    while (used > 0 && (number[used - 1] == '\n' || number[used - 1] == '\r')) used--;
    number[used] = '\0';
    char *end = NULL;
    long display_number = strtol(number, &end, 10);
    if (used == 0 || end == number || display_number < 0 || display_number > 9999) {
        int status = 0;
        (void)kill(pid, SIGTERM);
        (void)waitpid(pid, &status, 0);
        return 0;
    }
    xvfb_pid = pid;
    char display[64];
    snprintf(display, sizeof(display), ":%ld", display_number);
    if (setenv("DISPLAY", display, 1) != 0) {
        stop_xvfb();
        return 0;
    }
    test_x11.display = test_x11.open_display(NULL);
    if (test_x11.display == NULL) {
        stop_xvfb();
        return 0;
    }
    return 1;
}

static void stop_xvfb(void) {
    if (test_x11.display != NULL) {
        if (test_x11.owner != 0 && test_x11.destroy_window != NULL) {
            test_x11.destroy_window(test_x11.display, test_x11.owner);
            test_x11.sync(test_x11.display, False);
        }
        test_x11.close_display(test_x11.display);
        test_x11.display = NULL;
    }
    test_x11.owner = 0;
    test_x11.selection = 0;
    if (xvfb_pid > 0) {
        (void)kill(xvfb_pid, SIGTERM);
        int status = 0;
        (void)waitpid(xvfb_pid, &status, 0);
        xvfb_pid = -1;
    }
}

static int embedded_icon_count(void) {
    if (test_x11.display == NULL || test_x11.owner == 0) return -1;
    Window root = 0, parent = 0;
    Window *children = NULL;
    unsigned int count = 0;
    if (!test_x11.query_tree(test_x11.display, test_x11.owner, &root, &parent,
                             &children, &count)) return -1;
    int found = 0;
    Atom embed_info = test_x11.intern_atom(test_x11.display, "_XEMBED_INFO", False);
    for (unsigned int i = 0; i < count; i++) {
        XWindowAttributes attributes;
        if (!test_x11.get_window_attributes(test_x11.display, children[i], &attributes))
            continue;
        if (attributes.width != 24 || attributes.height != 24) continue;
        Atom actual_type = 0;
        int actual_format = 0;
        unsigned long items = 0, bytes_after = 0;
        unsigned char *property = NULL;
        int property_status = test_x11.get_window_property(test_x11.display, children[i], embed_info,
                                         0, 2, False, XA_CARDINAL, &actual_type,
                                         &actual_format, &items, &bytes_after, &property);
        /* XGetWindowProperty returns Success (0), not a boolean. */
        if (property_status == 0) {
            if (property != NULL) {
                if (actual_format == 32 && items >= 2) found++;
                test_x11.free_data(property);
            }
        }
    }
    if (children != NULL) test_x11.free_data(children);
    return found;
}

static void test_x11_fallback(void) {
    const char *old_display = getenv("DISPLAY");
    char *saved_display = old_display != NULL ? strdup(old_display) : NULL;
    CHECK(old_display == NULL || saved_display != NULL);
    if (!start_xvfb()) {
        fprintf(stderr, "tray_tests: Xvfb/X11 unavailable; real fallback test skipped\n");
        stop_xvfb();
        if (saved_display != NULL) CHECK(setenv("DISPLAY", saved_display, 1) == 0);
        else CHECK(unsetenv("DISPLAY") == 0);
        free(saved_display);
        return;
    }

    /* A display without a selection owner is not a fallback. */
    CHECK(blooddrive_tray_set_x11_fallback(1) == -1);
    check_status("unavailable");
    char error[512];
    CHECK(blooddrive_tray_error(error, sizeof(error)) >= 0);
    CHECK(strstr(error, "selection owner") != NULL);

    int screen = test_x11.default_screen(test_x11.display);
    Window root = test_x11.default_root_window(test_x11.display);
    test_x11.owner = test_x11.create_simple_window(test_x11.display, root, 0, 0,
                                                   64, 64, 0, 0, 0);
    CHECK(test_x11.owner != 0);
    char selection_name[64];
    snprintf(selection_name, sizeof(selection_name), "_NET_SYSTEM_TRAY_S%d", screen);
    test_x11.selection = test_x11.intern_atom(test_x11.display, selection_name, False);
    test_x11.set_selection_owner(test_x11.display, test_x11.selection, test_x11.owner,
                                 CurrentTime);
    test_x11.sync(test_x11.display, False);
    CHECK(test_x11.get_selection_owner(test_x11.display, test_x11.selection) ==
          test_x11.owner);

    CHECK(blooddrive_tray_set_x11_fallback(1) == 0);
    check_status("x11-fallback");
    CHECK(embedded_icon_count() == 1);
    CHECK(blooddrive_tray_error(error, sizeof(error)) >= 0);
    CHECK(strstr(error, "XEmbed") != NULL);

    collected_events = 0;
    CHECK(blooddrive_tray_menu_event(MENU_SHOW) == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_SHOW) != 0);
    CHECK((collected_events & (EVENT_ACTIVATED | EVENT_MENU_HIDE)) == 0);
    collected_events = 0;
    CHECK(blooddrive_tray_menu_event(MENU_HIDE) == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_HIDE) != 0);
    CHECK((collected_events & (EVENT_ACTIVATED | EVENT_MENU_SHOW)) == 0);
    collected_events = 0;
    CHECK(blooddrive_tray_menu_event(MENU_ACTIVATE) == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_ACTIVATED) != 0);
    CHECK((collected_events & (EVENT_MENU_SHOW | EVENT_MENU_HIDE)) == 0);
    collected_events = 0;
    CHECK(blooddrive_tray_menu_event(MENU_PAUSE) == 0);
    CHECK(blooddrive_tray_menu_event(MENU_RESUME) == 0);
    CHECK(blooddrive_tray_menu_event(MENU_RECORDING_STATUS) == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_PAUSE) != 0);
    CHECK((collected_events & EVENT_MENU_RESUME) != 0);
    CHECK((collected_events & EVENT_MENU_RECORDING_STATUS) != 0);

    CHECK(blooddrive_tray_set_x11_fallback(0) == 0);
    check_status("unavailable");
    CHECK(embedded_icon_count() == 0);

    /* Losing the selection owner also destroys the embedded window. */
    CHECK(blooddrive_tray_set_x11_fallback(1) == 0);
    CHECK(embedded_icon_count() == 1);
    test_x11.set_selection_owner(test_x11.display, test_x11.selection, None, CurrentTime);
    test_x11.sync(test_x11.display, False);
    collected_events = 0;
    pump_tray(0);
    CHECK((collected_events & EVENT_WATCHER_LOST) != 0);
    check_status("unavailable");
    CHECK(embedded_icon_count() == 0);

    /* Shutdown also destroys a live fallback, not just the D-Bus registration. */
    test_x11.set_selection_owner(test_x11.display, test_x11.selection, test_x11.owner,
                                 CurrentTime);
    test_x11.sync(test_x11.display, False);
    CHECK(blooddrive_tray_set_x11_fallback(1) == 0);
    CHECK(embedded_icon_count() == 1);
    test_x11.destroy_window(test_x11.display, test_x11.owner);
    test_x11.sync(test_x11.display, False);
    test_x11.owner = 0;
    collected_events = 0;
    pump_tray(0);
    CHECK((collected_events & EVENT_WATCHER_LOST) != 0);
    check_status("unavailable");

    test_x11.owner = test_x11.create_simple_window(test_x11.display, root, 0, 0,
                                                   64, 64, 0, 0, 0);
    CHECK(test_x11.owner != 0);
    test_x11.set_selection_owner(test_x11.display, test_x11.selection, test_x11.owner,
                                 CurrentTime);
    test_x11.sync(test_x11.display, False);
    CHECK(blooddrive_tray_set_x11_fallback(1) == 0);
    CHECK(embedded_icon_count() == 1);
    CHECK(blooddrive_tray_shutdown() == 0);
    check_status("unavailable");
    CHECK(embedded_icon_count() == 0);

    stop_xvfb();
    if (saved_display != NULL) CHECK(setenv("DISPLAY", saved_display, 1) == 0);
    else CHECK(unsetenv("DISPLAY") == 0);
    free(saved_display);
}

static void cleanup_fixture(void) {
    /* atexit handlers are inherited by forked children.  Only the process
     * which created the fixture may stop its children.  Every process closes
     * its own inherited connection copy before releasing libdbus globals. */
    int owner = fixture_pid == getpid();
    if (owner) {
        (void)blooddrive_tray_shutdown();
        stop_watcher();
        stop_xvfb();
    } else if (test_x11.display != NULL) {
        test_x11.close_display(test_x11.display);
        test_x11.display = NULL;
    }
    if (other_connection != NULL) {
        dbus_connection_close(other_connection);
        dbus_connection_unref(other_connection);
        other_connection = NULL;
    }
    if (owner) stop_daemon();
    free(original_bus_address);
    original_bus_address = NULL;
    /* Release libdbus process-global allocations after every private
     * connection has been closed.  The tray shim itself never calls this. */
    dbus_shutdown();
}

// ---------------------------------------------------------------------------
// One-shot clients.  Each child owns only its own private connection; the
// parent dispatches the tray while the child waits for its reply.

typedef enum {
    CLIENT_NAME_HAS_OWNER,
    CLIENT_NAME_HAS_NO_OWNER,
    CLIENT_LIST_NO_SNI,
    CLIENT_WATCHER_ITEMS_EMPTY,
    CLIENT_WATCHER_ITEMS_PRESENT,
    CLIENT_OTHER_NAME,
    CLIENT_SNI_TITLE,
    CLIENT_SNI_STATUS_ACTIVE,
    CLIENT_SNI_STATUS_PASSIVE,
    CLIENT_SNI_MENU,
    CLIENT_SNI_GET_ALL,
    CLIENT_MENU_GET_ALL,
    CLIENT_SNI_INTROSPECT,
    CLIENT_MENU_LAYOUT,
    CLIENT_MENU_GET_PROPERTY,
    CLIENT_MENU_GET_GROUP,
    CLIENT_MENU_ABOUT_TO_SHOW,
    CLIENT_MENU_EVENT_GROUP_EMPTY,
    CLIENT_MENU_ABOUT_GROUP_EMPTY,
    CLIENT_MENU_EVENT_ACTIVATE,
    CLIENT_MENU_EVENT_SHOW,
    CLIENT_MENU_EVENT_HIDE,
    CLIENT_MENU_EVENT_QUIT,
    CLIENT_MENU_EVENT_RECORD_START,
    CLIENT_MENU_EVENT_RECORD_STOP,
    CLIENT_MENU_EVENT_PAUSE,
    CLIENT_MENU_EVENT_RESUME,
    CLIENT_MENU_EVENT_RECORDING_STATUS,
    CLIENT_MENU_PROPERTY,
    CLIENT_MENU_INTERFACE_PROPERTY,
    CLIENT_SNI_STRING,
    CLIENT_SNI_TOOLTIP,
    CLIENT_SNI_ACTIVATE,
    CLIENT_SNI_CONTEXT_MENU,
} ClientOperation;

static DBusMessage *client_new_call(const char *destination, const char *path,
                                    const char *interface, const char *member) {
    DBusMessage *message = dbus_message_new_method_call(destination, path, interface, member);
    CLIENT_CHECK(message != NULL);
    return message;
}

static DBusMessage *client_call_block(DBusConnection *conn, DBusMessage *message) {
    DBusError error;
    dbus_error_init(&error);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, message, 2500, &error);
    if (reply == NULL) {
        fprintf(stderr, "client D-Bus call %s failed: %s\n", dbus_message_get_member(message),
                error.message ? error.message : "unknown error");
        dbus_error_free(&error);
        dbus_message_unref(message);
        _exit(1);
    }
    dbus_error_free(&error);
    dbus_message_unref(message);
    CLIENT_CHECK(dbus_message_get_type(reply) == DBUS_MESSAGE_TYPE_METHOD_RETURN);
    return reply;
}

static void client_append_string(DBusMessageIter *iter, const char *value) {
    CLIENT_CHECK(dbus_message_iter_append_basic(iter, DBUS_TYPE_STRING, &value));
}

static void client_append_int(DBusMessageIter *iter, int32_t value) {
    CLIENT_CHECK(dbus_message_iter_append_basic(iter, DBUS_TYPE_INT32, &value));
}

static void client_append_uint(DBusMessageIter *iter, uint32_t value) {
    CLIENT_CHECK(dbus_message_iter_append_basic(iter, DBUS_TYPE_UINT32, &value));
}

static void client_empty_string_array(DBusMessageIter *iter) {
    DBusMessageIter array;
    CLIENT_CHECK(dbus_message_iter_open_container(iter, DBUS_TYPE_ARRAY, "s", &array));
    CLIENT_CHECK(dbus_message_iter_close_container(iter, &array));
}

static void client_name_owner(DBusConnection *conn, const char *name, int expected) {
    DBusMessage *message = client_new_call(DBUS_SERVICE_DBUS, DBUS_PATH_DBUS,
                                           DBUS_INTERFACE_DBUS, "NameHasOwner");
    DBusMessageIter iter;
    dbus_message_iter_init_append(message, &iter);
    client_append_string(&iter, name);
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out;
    dbus_bool_t owned = FALSE;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_BOOLEAN);
    dbus_message_iter_get_basic(&out, &owned);
    CLIENT_CHECK(owned == (dbus_bool_t)expected);
    dbus_message_unref(reply);
}

static void client_list_no_sni(DBusConnection *conn) {
    DBusMessage *message = client_new_call(DBUS_SERVICE_DBUS, DBUS_PATH_DBUS,
                                           DBUS_INTERFACE_DBUS, "ListNames");
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out, names;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_ARRAY);
    dbus_message_iter_recurse(&out, &names);
    while (dbus_message_iter_get_arg_type(&names) == DBUS_TYPE_STRING) {
        const char *name = NULL;
        dbus_message_iter_get_basic(&names, &name);
        CLIENT_CHECK(name == NULL || strncmp(name, "org.kde.StatusNotifierItem-", 27) != 0);
        if (!dbus_message_iter_next(&names)) break;
    }
    dbus_message_unref(reply);
}

static void client_watcher_items(DBusConnection *conn, const char *expected, int present) {
    DBusMessage *message = client_new_call(WATCHER_NAME, WATCHER_PATH, PROPERTIES_INTERFACE, "Get");
    DBusMessageIter append;
    dbus_message_iter_init_append(message, &append);
    client_append_string(&append, WATCHER_NAME);
    client_append_string(&append, "RegisteredStatusNotifierItems");
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out, variant, strings;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_VARIANT);
    dbus_message_iter_recurse(&out, &variant);
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_ARRAY);
    dbus_message_iter_recurse(&variant, &strings);
    int count = 0;
    while (dbus_message_iter_get_arg_type(&strings) == DBUS_TYPE_STRING) {
        const char *service = NULL;
        dbus_message_iter_get_basic(&strings, &service);
        count++;
        if (present) {
            CLIENT_CHECK(expected != NULL && service != NULL && strcmp(service, expected) == 0);
            client_name_owner(conn, service, 1);
        }
        if (!dbus_message_iter_next(&strings)) break;
    }
    CLIENT_CHECK(present ? count == 1 : count == 0);
    dbus_message_unref(reply);
}

static void client_sni_string(DBusConnection *conn, const char *service, const char *property,
                              const char *expected) {
    DBusMessage *message = client_new_call(service, ITEM_PATH, PROPERTIES_INTERFACE, "Get");
    DBusMessageIter append;
    dbus_message_iter_init_append(message, &append);
    client_append_string(&append, SNI_INTERFACE);
    client_append_string(&append, property);
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out, variant;
    const char *value = NULL;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_VARIANT);
    dbus_message_iter_recurse(&out, &variant);
    int value_type = dbus_message_iter_get_arg_type(&variant);
    CLIENT_CHECK(value_type == DBUS_TYPE_STRING || value_type == DBUS_TYPE_OBJECT_PATH);
    dbus_message_iter_get_basic(&variant, &value);
    CLIENT_CHECK(value != NULL && strcmp(value, expected) == 0);
    dbus_message_unref(reply);
}

static void client_sni_tooltip(DBusConnection *conn, const char *service) {
    DBusMessage *message = client_new_call(service, ITEM_PATH, PROPERTIES_INTERFACE, "Get");
    DBusMessageIter append;
    dbus_message_iter_init_append(message, &append);
    client_append_string(&append, SNI_INTERFACE);
    client_append_string(&append, "ToolTip");
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out, variant, tooltip, pixmaps;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_VARIANT);
    dbus_message_iter_recurse(&out, &variant);
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_STRUCT);
    dbus_message_iter_recurse(&variant, &tooltip);
    const char *icon = NULL;
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&tooltip) == DBUS_TYPE_STRING);
    dbus_message_iter_get_basic(&tooltip, &icon);
    CLIENT_CHECK(icon != NULL && strcmp(icon, "blooddrive") == 0);
    CLIENT_CHECK(dbus_message_iter_next(&tooltip));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&tooltip) == DBUS_TYPE_ARRAY);
    dbus_message_iter_recurse(&tooltip, &pixmaps);
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&pixmaps) != DBUS_TYPE_STRUCT);
    CLIENT_CHECK(dbus_message_iter_next(&tooltip));
    const char *title = NULL, *description = NULL;
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&tooltip) == DBUS_TYPE_STRING);
    dbus_message_iter_get_basic(&tooltip, &title);
    CLIENT_CHECK(title != NULL && strcmp(title, client_property_title) == 0);
    CLIENT_CHECK(dbus_message_iter_next(&tooltip));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&tooltip) == DBUS_TYPE_STRING);
    dbus_message_iter_get_basic(&tooltip, &description);
    CLIENT_CHECK(description != NULL && strcmp(description, client_property_expected) == 0);
    CLIENT_CHECK(!dbus_message_iter_next(&tooltip));
    dbus_message_unref(reply);
}

static void client_properties_get_all(DBusConnection *conn, const char *service,
                                      const char *path, const char *interface) {
    DBusMessage *message = client_new_call(service, path, PROPERTIES_INTERFACE, "GetAll");
    DBusMessageIter append;
    dbus_message_iter_init_append(message, &append);
    client_append_string(&append, interface);
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out, entries;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_ARRAY);
    dbus_message_iter_recurse(&out, &entries);
    int count = 0;
    while (dbus_message_iter_get_arg_type(&entries) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter key, value;
        dbus_message_iter_recurse(&entries, &key);
        const char *name = NULL;
        dbus_message_iter_get_basic(&key, &name);
        CLIENT_CHECK(dbus_message_iter_next(&key));
        dbus_message_iter_recurse(&key, &value);
        CLIENT_CHECK(dbus_message_iter_get_arg_type(&value) != 0);
        if (interface != NULL && strcmp(interface, SNI_INTERFACE) == 0 && name != NULL &&
            strcmp(name, "ItemIsMenu") == 0) {
            dbus_bool_t item_is_menu = TRUE;
            CLIENT_CHECK(dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_BOOLEAN);
            dbus_message_iter_get_basic(&value, &item_is_menu);
            CLIENT_CHECK(!item_is_menu);
        }
        count++;
        if (!dbus_message_iter_next(&entries)) break;
    }
    CLIENT_CHECK(count > 0);
    dbus_message_unref(reply);
}

static void client_sni_introspect(DBusConnection *conn, const char *service) {
    DBusMessage *message = client_new_call(service, ITEM_PATH, INTROSPECTABLE_INTERFACE, "Introspect");
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out;
    const char *xml = NULL;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_STRING);
    dbus_message_iter_get_basic(&out, &xml);
    CLIENT_CHECK(xml != NULL && strstr(xml, "StatusNotifierItem") != NULL &&
                 strstr(xml, "Activate") != NULL);
    dbus_message_unref(reply);
}

static void client_menu_introspect_and_layout(DBusConnection *conn, const char *service) {
    DBusMessage *intro = client_new_call(service, MENU_PATH, INTROSPECTABLE_INTERFACE, "Introspect");
    DBusMessage *intro_reply = client_call_block(conn, intro);
    DBusMessageIter io;
    const char *xml = NULL;
    CLIENT_CHECK(dbus_message_iter_init(intro_reply, &io));
    dbus_message_iter_get_basic(&io, &xml);
    CLIENT_CHECK(xml != NULL && strstr(xml, "GetLayout") != NULL && strstr(xml, "Event") != NULL);
    dbus_message_unref(intro_reply);

    DBusMessage *message = client_new_call(service, MENU_PATH, MENU_INTERFACE, "GetLayout");
    DBusMessageIter append;
    dbus_message_iter_init_append(message, &append);
    client_append_int(&append, 0);
    client_append_int(&append, -1);
    client_empty_string_array(&append);
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out, layout;
    uint32_t revision = 0;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_UINT32);
    dbus_message_iter_get_basic(&out, &revision);
    CLIENT_CHECK(revision >= 1);
    CLIENT_CHECK(dbus_message_iter_next(&out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_STRUCT);
    dbus_message_iter_recurse(&out, &layout);
    int32_t root = -1;
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&layout) == DBUS_TYPE_INT32);
    dbus_message_iter_get_basic(&layout, &root);
    CLIENT_CHECK(root == 0);
    CLIENT_CHECK(dbus_message_iter_next(&layout));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&layout) == DBUS_TYPE_ARRAY);
    DBusMessageIter root_props;
    dbus_message_iter_recurse(&layout, &root_props);
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&root_props) != DBUS_TYPE_DICT_ENTRY);
    CLIENT_CHECK(dbus_message_iter_next(&layout));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&layout) == DBUS_TYPE_ARRAY);
    DBusMessageIter children;
    dbus_message_iter_recurse(&layout, &children);
    uint32_t seen = 0;
    int count = 0;
    while (dbus_message_iter_get_arg_type(&children) == DBUS_TYPE_VARIANT) {
        DBusMessageIter variant, node;
        dbus_message_iter_recurse(&children, &variant);
        dbus_message_iter_recurse(&variant, &node);
        int32_t id = 0;
        CLIENT_CHECK(dbus_message_iter_get_arg_type(&node) == DBUS_TYPE_INT32);
        dbus_message_iter_get_basic(&node, &id);
        CLIENT_CHECK(id >= MENU_ACTIVATE && id <= MENU_RECORDING_STATUS);
        seen |= 1u << id;
        count++;
        CLIENT_CHECK(dbus_message_iter_next(&node));
        DBusMessageIter entries;
        CLIENT_CHECK(dbus_message_iter_get_arg_type(&node) == DBUS_TYPE_ARRAY);
        dbus_message_iter_recurse(&node, &entries);
        int saw_label = 0;
        while (dbus_message_iter_get_arg_type(&entries) == DBUS_TYPE_DICT_ENTRY) {
            DBusMessageIter entry = entries, key, value;
            dbus_message_iter_recurse(&entry, &key);
            const char *key_string = NULL;
            dbus_message_iter_get_basic(&key, &key_string);
            CLIENT_CHECK(dbus_message_iter_next(&key));
            dbus_message_iter_recurse(&key, &value);
            if (key_string != NULL && strcmp(key_string, "label") == 0) {
                const char *label = NULL;
                CLIENT_CHECK(dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_STRING);
                dbus_message_iter_get_basic(&value, &label);
                if (label == NULL || strstr(label, "BloodDrive") == NULL)
                    fprintf(stderr, "layout label for id %d key %s: '%s'\\n", id, key_string, label ? label : "(null)");
                CLIENT_CHECK(label != NULL && strstr(label, "BloodDrive") != NULL);
                saw_label = 1;
            }
            if (!dbus_message_iter_next(&entries)) break;
        }
        CLIENT_CHECK(saw_label);
        CLIENT_CHECK(dbus_message_iter_next(&node));
        DBusMessageIter no_children;
        CLIENT_CHECK(dbus_message_iter_get_arg_type(&node) == DBUS_TYPE_ARRAY);
        dbus_message_iter_recurse(&node, &no_children);
        CLIENT_CHECK(dbus_message_iter_get_arg_type(&no_children) != DBUS_TYPE_VARIANT);
        if (!dbus_message_iter_next(&children)) break;
    }
    CLIENT_CHECK(count == 9 && seen == ((1u << MENU_ACTIVATE) | (1u << MENU_SHOW) |
                                        (1u << MENU_HIDE) | (1u << MENU_QUIT) |
                                        (1u << MENU_RECORD_START) | (1u << MENU_RECORD_STOP) |
                                        (1u << MENU_PAUSE) | (1u << MENU_RESUME) |
                                        (1u << MENU_RECORDING_STATUS)));
    dbus_message_unref(reply);
}

static void client_menu_get_property(DBusConnection *conn, const char *service) {
    DBusMessage *message = client_new_call(service, MENU_PATH, MENU_INTERFACE, "GetProperty");
    DBusMessageIter append;
    dbus_message_iter_init_append(message, &append);
    client_append_int(&append, MENU_ACTIVATE);
    client_append_string(&append, "label");
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out, variant;
    const char *label = NULL;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_VARIANT);
    dbus_message_iter_recurse(&out, &variant);
    dbus_message_iter_get_basic(&variant, &label);
    CLIENT_CHECK(label != NULL && strcmp(label, "Activate BloodDrive") == 0);
    dbus_message_unref(reply);
}

static void client_menu_property(DBusConnection *conn, const char *service, int interface_property) {
    DBusMessage *message;
    DBusMessageIter append;
    if (interface_property) {
        message = client_new_call(service, MENU_PATH, PROPERTIES_INTERFACE, "Get");
        dbus_message_iter_init_append(message, &append);
        client_append_string(&append, MENU_INTERFACE);
        client_append_string(&append, client_property_name);
    } else {
        message = client_new_call(service, MENU_PATH, MENU_INTERFACE, "GetProperty");
        dbus_message_iter_init_append(message, &append);
        client_append_int(&append, client_property_id);
        client_append_string(&append, client_property_name);
    }
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out, variant;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_VARIANT);
    dbus_message_iter_recurse(&out, &variant);
    if (client_property_boolean) {
        dbus_bool_t value = FALSE;
        CLIENT_CHECK(dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_BOOLEAN);
        dbus_message_iter_get_basic(&variant, &value);
        if (value != (dbus_bool_t)(client_property_expected[0] == '1'))
            fprintf(stderr, "boolean property %d/%s: got %d expected %s\n", client_property_id,
                    client_property_name, (int)value, client_property_expected);
        CLIENT_CHECK(value == (dbus_bool_t)(client_property_expected[0] == '1'));
    } else {
        const char *value = NULL;
        CLIENT_CHECK(dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_STRING);
        dbus_message_iter_get_basic(&variant, &value);
        CLIENT_CHECK(value != NULL && strcmp(value, client_property_expected) == 0);
    }
    dbus_message_unref(reply);
}

static void client_menu_get_group(DBusConnection *conn, const char *service) {
    DBusMessage *message = client_new_call(service, MENU_PATH, MENU_INTERFACE, "GetGroupProperties");
    DBusMessageIter append, ids;
    dbus_message_iter_init_append(message, &append);
    CLIENT_CHECK(dbus_message_iter_open_container(&append, DBUS_TYPE_ARRAY, "i", &ids));
    client_append_int(&ids, MENU_ACTIVATE);
    client_append_int(&ids, 999);
    CLIENT_CHECK(dbus_message_iter_close_container(&append, &ids));
    client_empty_string_array(&append);
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out, result, node;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_ARRAY);
    dbus_message_iter_recurse(&out, &result);
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&result) == DBUS_TYPE_STRUCT);
    dbus_message_iter_recurse(&result, &node);
    int32_t id = 0;
    dbus_message_iter_get_basic(&node, &id);
    CLIENT_CHECK(id == MENU_ACTIVATE);
    CLIENT_CHECK(!dbus_message_iter_next(&result));
    dbus_message_unref(reply);
}

static void client_menu_about(DBusConnection *conn, const char *service) {
    DBusMessage *message = client_new_call(service, MENU_PATH, MENU_INTERFACE, "AboutToShow");
    DBusMessageIter append;
    dbus_message_iter_init_append(message, &append);
    client_append_int(&append, 0);
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out;
    dbus_bool_t needed = TRUE;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&out) == DBUS_TYPE_BOOLEAN);
    dbus_message_iter_get_basic(&out, &needed);
    CLIENT_CHECK(!needed);
    dbus_message_unref(reply);
}

static void client_expect_empty_int_array(DBusMessageIter *iter) {
    DBusMessageIter entries;
    CLIENT_CHECK(dbus_message_iter_get_arg_type(iter) == DBUS_TYPE_ARRAY);
    dbus_message_iter_recurse(iter, &entries);
    CLIENT_CHECK(dbus_message_iter_get_arg_type(&entries) != DBUS_TYPE_INT32);
}

static void client_menu_event_group_empty(DBusConnection *conn, const char *service) {
    DBusMessage *message = client_new_call(service, MENU_PATH, MENU_INTERFACE, "EventGroup");
    DBusMessageIter append, events;
    dbus_message_iter_init_append(message, &append);
    CLIENT_CHECK(dbus_message_iter_open_container(&append, DBUS_TYPE_ARRAY, "(isvu)", &events));
    CLIENT_CHECK(dbus_message_iter_close_container(&append, &events));
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    client_expect_empty_int_array(&out);
    dbus_message_unref(reply);
}

static void client_menu_about_group_empty(DBusConnection *conn, const char *service) {
    DBusMessage *message = client_new_call(service, MENU_PATH, MENU_INTERFACE, "AboutToShowGroup");
    DBusMessageIter append, ids;
    dbus_message_iter_init_append(message, &append);
    CLIENT_CHECK(dbus_message_iter_open_container(&append, DBUS_TYPE_ARRAY, "i", &ids));
    CLIENT_CHECK(dbus_message_iter_close_container(&append, &ids));
    DBusMessage *reply = client_call_block(conn, message);
    DBusMessageIter out;
    CLIENT_CHECK(dbus_message_iter_init(reply, &out));
    client_expect_empty_int_array(&out);
    CLIENT_CHECK(dbus_message_iter_next(&out));
    client_expect_empty_int_array(&out);
    dbus_message_unref(reply);
}

static void client_menu_event(DBusConnection *conn, const char *service, int32_t id) {
    DBusMessage *message = client_new_call(service, MENU_PATH, MENU_INTERFACE, "Event");
    DBusMessageIter append, data;
    dbus_message_iter_init_append(message, &append);
    client_append_int(&append, id);
    client_append_string(&append, "clicked");
    CLIENT_CHECK(dbus_message_iter_open_container(&append, DBUS_TYPE_VARIANT, "s", &data));
    const char *empty = "";
    CLIENT_CHECK(dbus_message_iter_append_basic(&data, DBUS_TYPE_STRING, &empty));
    CLIENT_CHECK(dbus_message_iter_close_container(&append, &data));
    client_append_uint(&append, 0);
    DBusMessage *reply = client_call_block(conn, message);
    dbus_message_unref(reply);
}

static void client_sni_activate(DBusConnection *conn, const char *service, int context_menu) {
    DBusMessage *message = client_new_call(service, ITEM_PATH, SNI_INTERFACE,
                                           context_menu ? "ContextMenu" : "Activate");
    DBusMessageIter append;
    dbus_message_iter_init_append(message, &append);
    client_append_int(&append, 12);
    client_append_int(&append, 34);
    DBusMessage *reply = client_call_block(conn, message);
    dbus_message_unref(reply);
}

static int client_operation(ClientOperation operation, const char *argument) {
    DBusError error;
    dbus_error_init(&error);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
    if (conn == NULL) {
        fprintf(stderr, "client cannot connect: %s\n", error.message ? error.message : "unknown");
        dbus_error_free(&error);
        return 1;
    }
    dbus_error_free(&error);
    dbus_connection_set_exit_on_disconnect(conn, FALSE);
    const char *service = argument != NULL ? argument : WATCHER_NAME;
    switch (operation) {
        case CLIENT_NAME_HAS_OWNER: client_name_owner(conn, service, 1); break;
        case CLIENT_NAME_HAS_NO_OWNER: client_name_owner(conn, service, 0); break;
        case CLIENT_LIST_NO_SNI: client_list_no_sni(conn); break;
        case CLIENT_WATCHER_ITEMS_EMPTY: client_watcher_items(conn, NULL, 0); break;
        case CLIENT_WATCHER_ITEMS_PRESENT: client_watcher_items(conn, service, 1); break;
        case CLIENT_OTHER_NAME: client_name_owner(conn, OTHER_NAME, 1); break;
        case CLIENT_SNI_TITLE: client_sni_string(conn, service, "Title", "BloodDrive"); break;
        case CLIENT_SNI_STATUS_ACTIVE: client_sni_string(conn, service, "Status", "Active"); break;
        case CLIENT_SNI_STATUS_PASSIVE: client_sni_string(conn, service, "Status", "Passive"); break;
        case CLIENT_SNI_MENU: client_sni_string(conn, service, "Menu", MENU_PATH); break;
        case CLIENT_SNI_GET_ALL: client_properties_get_all(conn, service, ITEM_PATH, SNI_INTERFACE); break;
        case CLIENT_MENU_GET_ALL: client_properties_get_all(conn, service, MENU_PATH, MENU_INTERFACE); break;
        case CLIENT_SNI_INTROSPECT: client_sni_introspect(conn, service); break;
        case CLIENT_MENU_LAYOUT: client_menu_introspect_and_layout(conn, service); break;
        case CLIENT_MENU_GET_PROPERTY: client_menu_get_property(conn, service); break;
        case CLIENT_MENU_GET_GROUP: client_menu_get_group(conn, service); break;
        case CLIENT_MENU_ABOUT_TO_SHOW: client_menu_about(conn, service); break;
        case CLIENT_MENU_EVENT_GROUP_EMPTY: client_menu_event_group_empty(conn, service); break;
        case CLIENT_MENU_ABOUT_GROUP_EMPTY: client_menu_about_group_empty(conn, service); break;
        case CLIENT_MENU_EVENT_ACTIVATE: client_menu_event(conn, service, MENU_ACTIVATE); break;
        case CLIENT_MENU_EVENT_SHOW: client_menu_event(conn, service, MENU_SHOW); break;
        case CLIENT_MENU_EVENT_HIDE: client_menu_event(conn, service, MENU_HIDE); break;
        case CLIENT_MENU_EVENT_QUIT: client_menu_event(conn, service, MENU_QUIT); break;
        case CLIENT_MENU_EVENT_RECORD_START: client_menu_event(conn, service, MENU_RECORD_START); break;
        case CLIENT_MENU_EVENT_RECORD_STOP: client_menu_event(conn, service, MENU_RECORD_STOP); break;
        case CLIENT_MENU_EVENT_PAUSE: client_menu_event(conn, service, MENU_PAUSE); break;
        case CLIENT_MENU_EVENT_RESUME: client_menu_event(conn, service, MENU_RESUME); break;
        case CLIENT_MENU_EVENT_RECORDING_STATUS: client_menu_event(conn, service, MENU_RECORDING_STATUS); break;
        case CLIENT_MENU_PROPERTY: client_menu_property(conn, service, 0); break;
        case CLIENT_MENU_INTERFACE_PROPERTY: client_menu_property(conn, service, 1); break;
        case CLIENT_SNI_STRING: client_sni_string(conn, service, client_property_name, client_property_expected); break;
        case CLIENT_SNI_TOOLTIP: client_sni_tooltip(conn, service); break;
        case CLIENT_SNI_ACTIVATE: client_sni_activate(conn, service, 0); break;
        case CLIENT_SNI_CONTEXT_MENU: client_sni_activate(conn, service, 1); break;
    }
    dbus_connection_close(conn);
    dbus_connection_unref(conn);
    return 0;
}

static int run_client_status(ClientOperation operation, const char *argument) {
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) exit(client_operation(operation, argument));
    int status = 0;
    pid_t waited;
    do {
        pump_tray(10);
        waited = waitpid(pid, &status, WNOHANG);
    } while (waited == 0);
    CHECK(waited == pid);
    pump_tray(0);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) fprintf(stderr, "client operation %d killed by signal %d\n", operation, WTERMSIG(status));
    return 128;
}

static void run_client(ClientOperation operation, const char *argument) {
    int status = run_client_status(operation, argument);
    if (status != 0) fprintf(stderr, "client operation %d exited %d\n", operation, status);
    CHECK(status == 0);
}

static void expect_menu_property(int32_t id, const char *name, const char *expected,
                                 int boolean, const char *service) {
    client_property_id = id;
    client_property_name = name;
    client_property_expected = expected;
    client_property_boolean = boolean;
    run_client(CLIENT_MENU_PROPERTY, service);
}

static void expect_menu_interface_property(const char *name, const char *expected,
                                           int boolean, const char *service) {
    client_property_id = 0;
    client_property_name = name;
    client_property_expected = expected;
    client_property_boolean = boolean;
    run_client(CLIENT_MENU_INTERFACE_PROPERTY, service);
}

static void expect_sni_string(const char *name, const char *expected, const char *service) {
    client_property_name = name;
    client_property_expected = expected;
    run_client(CLIENT_SNI_STRING, service);
}

static void expect_sni_tooltip(const char *title, const char *description,
                               const char *service) {
    client_property_title = title;
    client_property_expected = description;
    run_client(CLIENT_SNI_TOOLTIP, service);
}

// ---------------------------------------------------------------------------
// Public ABI and lifecycle tests.

static void check_status(const char *expected) {
    char buffer[128];
    int64_t written = blooddrive_tray_status(buffer, sizeof(buffer));
    CHECK(written == (int64_t)strlen(expected));
    CHECK(strcmp(buffer, expected) == 0);
}

static void check_bounded_buffers(void) {
    char tiny[4];
    memset(tiny, 'X', sizeof(tiny));
    CHECK(blooddrive_tray_status(tiny, sizeof(tiny)) == -1);
    CHECK(tiny[3] == '\0');
    CHECK(blooddrive_tray_status(NULL, 0) == -1);
    char error[4];
    memset(error, 'Y', sizeof(error));
    (void)blooddrive_tray_error(error, sizeof(error));
    CHECK(error[3] == '\0');
}

static void test_unavailable_bus(void) {
    char missing[256];
    snprintf(missing, sizeof(missing), "unix:path=/tmp/opencode/blooddrive-tray-missing-%ld",
             (long)getpid());
    set_bus_address(missing);
    collected_events = 0;
    CHECK(blooddrive_tray_initialize() == -1);
    check_status("unavailable");
    CHECK(blooddrive_tray_show(1) == -1);
    CHECK(blooddrive_tray_hide() == -1);
    CHECK(blooddrive_tray_activate() == -1);
    CHECK(blooddrive_tray_menu_event(MENU_ACTIVATE) == -1);
    CHECK(blooddrive_tray_service_name(NULL, 0) == -1);
    CHECK(setenv("DISPLAY", ":59999", 1) == 0);
    CHECK(blooddrive_tray_set_x11_fallback(1) == -1);
    check_status("unavailable");
    char fallback_error[512];
    CHECK(blooddrive_tray_error(fallback_error, sizeof(fallback_error)) >= 0);
    CHECK(strstr(fallback_error, "DISPLAY") != NULL);
    CHECK(strstr(fallback_error, "AppIndicator") != NULL);
    CHECK(blooddrive_tray_set_x11_fallback(0) == 0);
    check_status("unavailable");
    check_bounded_buffers();
    CHECK(blooddrive_tray_shutdown() == 0);
    check_status("unavailable");
}

static void run_unavailable_test(void) {
    // libdbus caches the session-bus address after its first connection attempt.
    // Probe the missing bus in a child so that this cache cannot hide the real
    // private daemon started later in the parent.
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        execlp(test_program_path, "tray_tests", "--unavailable-only", (char *)NULL);
        _exit(127);
    }
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static void test_watcher_absent(void) {
    collected_events = 0;
    CHECK(blooddrive_tray_initialize() == -1);
    check_status("unavailable");
    char name[160];
    CHECK(blooddrive_tray_service_name(name, sizeof(name)) == 0 && name[0] == '\0');
    char error[512];
    CHECK(blooddrive_tray_error(error, sizeof(error)) >= 0);
    CHECK(strstr(error, "StatusNotifierWatcher unavailable") != NULL);
    run_client(CLIENT_LIST_NO_SNI, NULL);
    CHECK(setenv("DISPLAY", ":59999", 1) == 0);
    CHECK(blooddrive_tray_set_x11_fallback(1) == -1);
    check_status("unavailable");
    CHECK(blooddrive_tray_set_x11_fallback(0) == 0);
    CHECK(blooddrive_tray_shutdown() == 0);
}

static void wait_for_other_name(void) {
    int status = 1;
    for (int i = 0; i < 20; i++) {
        status = run_client_status(CLIENT_OTHER_NAME, NULL);
        if (status == 0) return;
        usleep(20000);
    }
    CHECK(status == 0);
}

static void test_registered_host(void) {
    collected_events = 0;
    CHECK(blooddrive_tray_initialize() == 0);
    CHECK(blooddrive_tray_initialize() == 0); // idempotent initialization
    check_status("registered:hidden");
    char service[160];
    int64_t name_length = blooddrive_tray_service_name(service, sizeof(service));
    CHECK(name_length > 0 && (size_t)name_length == strlen(service));
    CHECK(strncmp(service, "org.kde.StatusNotifierItem-", 27) == 0);
    run_client(CLIENT_NAME_HAS_OWNER, service);
    run_client(CLIENT_WATCHER_ITEMS_PRESENT, service);
    run_client(CLIENT_SNI_TITLE, service);
    run_client(CLIENT_SNI_MENU, service);
    run_client(CLIENT_SNI_GET_ALL, service);
    run_client(CLIENT_MENU_GET_ALL, service);
    run_client(CLIENT_SNI_STATUS_PASSIVE, service);
    run_client(CLIENT_SNI_INTROSPECT, service);
    run_client(CLIENT_MENU_LAYOUT, service);
    run_client(CLIENT_MENU_GET_PROPERTY, service);
    run_client(CLIENT_MENU_GET_GROUP, service);
    run_client(CLIENT_MENU_ABOUT_TO_SHOW, service);
    run_client(CLIENT_MENU_EVENT_GROUP_EMPTY, service);
    run_client(CLIENT_MENU_ABOUT_GROUP_EMPTY, service);

    /* Initial menu enabled state is derived from visible/recording state. */
    expect_menu_property(MENU_SHOW, "enabled", "1", 1, service);
    expect_menu_property(MENU_HIDE, "enabled", "0", 1, service);
    expect_menu_property(MENU_RECORD_START, "enabled", "1", 1, service);
    expect_menu_property(MENU_RECORD_STOP, "enabled", "0", 1, service);
    expect_menu_property(MENU_PAUSE, "enabled", "0", 1, service);
    expect_menu_property(MENU_RESUME, "enabled", "0", 1, service);
    expect_menu_property(MENU_RECORDING_STATUS, "enabled", "1", 1, service);
    expect_menu_interface_property("Status", "normal", 0, service);
    expect_menu_interface_property("Recording", "0", 1, service);
    expect_menu_interface_property("Paused", "0", 1, service);

    CHECK(blooddrive_tray_set_recording_state(1, 0) == 0);
    int64_t recording = 0, paused = 1;
    CHECK(blooddrive_tray_get_recording_state(&recording, &paused) == 0);
    CHECK(recording == 1 && paused == 0);
    CHECK(blooddrive_tray_recording_state() == 1);
    expect_menu_property(MENU_RECORD_START, "enabled", "0", 1, service);
    expect_menu_property(MENU_RECORD_STOP, "enabled", "1", 1, service);
    expect_menu_property(MENU_PAUSE, "enabled", "1", 1, service);
    expect_menu_property(MENU_RESUME, "enabled", "0", 1, service);
    expect_menu_interface_property("Status", "recording", 0, service);
    expect_menu_interface_property("Recording", "1", 1, service);
    CHECK(blooddrive_tray_set_recording_mode(2) == 0);
    CHECK(blooddrive_tray_recording_state() == 2);
    expect_menu_property(MENU_PAUSE, "enabled", "0", 1, service);
    expect_menu_property(MENU_RESUME, "enabled", "1", 1, service);
    expect_menu_interface_property("Status", "paused", 0, service);
    expect_menu_interface_property("Paused", "1", 1, service);
    CHECK(blooddrive_tray_set_recording(0) == 0);
    CHECK(blooddrive_tray_recording_state() == 0);
    CHECK(blooddrive_tray_set_recording_state(2, 0) == -1);

    CHECK(blooddrive_tray_set_tooltip("Recording is paused") == 0);
    char text[1024];
    CHECK(blooddrive_tray_get_tooltip(text, sizeof(text)) == (int64_t)strlen("Recording is paused"));
    CHECK(strcmp(text, "Recording is paused") == 0);
    expect_sni_string("Tooltip", "Recording is paused", service);
    expect_sni_tooltip("BloodDrive", "Recording is paused", service);
    expect_menu_property(MENU_PAUSE, "tooltip", "Recording is paused", 0, service);
    CHECK(blooddrive_tray_set_title("BloodDrive Test") == 0);
    CHECK(blooddrive_tray_get_title(text, sizeof(text)) == (int64_t)strlen("BloodDrive Test"));
    expect_sni_string("Title", "BloodDrive Test", service);
    expect_menu_property(MENU_ACTIVATE, "label", "Activate BloodDrive Test", 0, service);
    expect_menu_property(MENU_RECORDING_STATUS, "label", "Recording Status BloodDrive Test", 0, service);
    expect_sni_tooltip("BloodDrive Test", "Recording is paused", service);
    CHECK(blooddrive_tray_set_status("NeedsAttention") == 0);
    expect_sni_string("Status", "NeedsAttention", service);
    CHECK(blooddrive_tray_get_status(text, sizeof(text)) == (int64_t)strlen("NeedsAttention"));
    CHECK(strcmp(text, "NeedsAttention") == 0);
    CHECK(blooddrive_tray_set_status("Passive") == 0);
    CHECK(blooddrive_tray_set_title("BloodDrive") == 0);
    CHECK(blooddrive_tray_set_tooltip(NULL) == 0);
    expect_sni_string("Tooltip", "", service);
    expect_sni_tooltip("BloodDrive", "", service);

    collected_events = 0;
    CHECK(blooddrive_tray_show(1) == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_SHOW) != 0);
    CHECK((collected_events & (EVENT_HIDE | EVENT_ACTIVATE)) == 0);
    check_status("registered:visible");
    run_client(CLIENT_SNI_STATUS_ACTIVE, service);
    collected_events = 0;
    CHECK(blooddrive_tray_hide() == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_HIDE) != 0);
    CHECK((collected_events & (EVENT_SHOW | EVENT_ACTIVATE)) == 0);
    check_status("registered:hidden");
    run_client(CLIENT_SNI_STATUS_PASSIVE, service);
    collected_events = 0;
    CHECK(blooddrive_tray_show(1) == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_SHOW) != 0);
    CHECK(blooddrive_tray_set_x11_fallback(1) == -1);

    collected_events = 0;
    run_client(CLIENT_MENU_EVENT_ACTIVATE, service);
    CHECK(blooddrive_tray_activation_count() == 1);
    CHECK((collected_events & EVENT_ACTIVATED) != 0);
    collected_events = 0;
    run_client(CLIENT_SNI_ACTIVATE, service);
    CHECK(blooddrive_tray_activation_count() == 2);
    CHECK((collected_events & EVENT_ACTIVATED) != 0);
    collected_events = 0;
    run_client(CLIENT_SNI_CONTEXT_MENU, service);
    CHECK((collected_events & EVENT_MENU_OPEN) != 0);

    collected_events = 0;
    run_client(CLIENT_MENU_EVENT_SHOW, service);
    CHECK((collected_events & EVENT_MENU_SHOW) != 0);
    CHECK((collected_events & (EVENT_ACTIVATED | EVENT_MENU_HIDE)) == 0);
    check_status("registered:visible");
    collected_events = 0;
    run_client(CLIENT_MENU_EVENT_HIDE, service);
    CHECK((collected_events & EVENT_MENU_HIDE) != 0);
    CHECK((collected_events & (EVENT_ACTIVATED | EVENT_MENU_SHOW)) == 0);
    check_status("registered:hidden");
    collected_events = 0;
    run_client(CLIENT_MENU_EVENT_QUIT, service);
    CHECK((collected_events & EVENT_MENU_QUIT) != 0);
    collected_events = 0;
    run_client(CLIENT_MENU_EVENT_RECORD_START, service);
    CHECK((collected_events & EVENT_MENU_RECORD_START) != 0);
    collected_events = 0;
    run_client(CLIENT_MENU_EVENT_RECORD_STOP, service);
    CHECK((collected_events & EVENT_MENU_RECORD_STOP) != 0);
    collected_events = 0;
    run_client(CLIENT_MENU_EVENT_PAUSE, service);
    CHECK((collected_events & EVENT_MENU_PAUSE) != 0);
    CHECK((collected_events & (EVENT_MENU_RESUME | EVENT_MENU_RECORDING_STATUS)) == 0);
    collected_events = 0;
    run_client(CLIENT_MENU_EVENT_RESUME, service);
    CHECK((collected_events & EVENT_MENU_RESUME) != 0);
    collected_events = 0;
    run_client(CLIENT_MENU_EVENT_RECORDING_STATUS, service);
    CHECK((collected_events & EVENT_MENU_RECORDING_STATUS) != 0);

    // The public menu ABI uses the same actions as the D-Bus Event method.
    collected_events = 0;
    CHECK(blooddrive_tray_menu_event(MENU_ACTIVATE) == 0);
    pump_tray(0);
    CHECK(blooddrive_tray_activation_count() == 3);
    CHECK((collected_events & EVENT_ACTIVATED) != 0);
    collected_events = 0;
    CHECK(blooddrive_tray_menu_event(MENU_RECORD_START) == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_RECORD_START) != 0);
    collected_events = 0;
    CHECK(blooddrive_tray_menu_event(MENU_RECORD_STOP) == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_RECORD_STOP) != 0);
    collected_events = 0;
    CHECK(blooddrive_tray_menu_event(MENU_PAUSE) == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_PAUSE) != 0);
    collected_events = 0;
    CHECK(blooddrive_tray_menu_event(MENU_RESUME) == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_RESUME) != 0);
    collected_events = 0;
    CHECK(blooddrive_tray_menu_event(MENU_RECORDING_STATUS) == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_RECORDING_STATUS) != 0);
    CHECK(blooddrive_tray_menu_event(999) == -1);
    collected_events = 0;
    CHECK(blooddrive_tray_record_start() == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_RECORD_START) != 0);
    collected_events = 0;
    CHECK(blooddrive_tray_record_stop() == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_RECORD_STOP) != 0);
    collected_events = 0;
    CHECK(blooddrive_tray_pause() == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_PAUSE) != 0);
    collected_events = 0;
    CHECK(blooddrive_tray_resume() == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_RESUME) != 0);
    collected_events = 0;
    CHECK(blooddrive_tray_recording_status() == 0);
    pump_tray(0);
    CHECK((collected_events & EVENT_MENU_RECORDING_STATUS) != 0);
    collected_events = 0;
    CHECK(blooddrive_tray_activate() == 0);
    pump_tray(0);
    CHECK(blooddrive_tray_activation_count() == 4);
    CHECK((collected_events & EVENT_ACTIVATED) != 0);
    CHECK((collected_events & (EVENT_SHOW | EVENT_HIDE)) == 0);
}

static void test_forked_child_exit(void) {
    char service[160];
    CHECK(blooddrive_tray_service_name(service, sizeof(service)) > 0);
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        /* Deliberately run inherited atexit handlers.  The child must not
         * release the parent's SNI name or stop the fixture's children. */
        exit(0);
    }
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    pump_tray(0);
    run_client(CLIENT_NAME_HAS_OWNER, service);
    run_client(CLIENT_SNI_TITLE, service);
}

static void test_watcher_loss_and_restart(void) {
    stop_watcher();
    collected_events = 0;
    int saw_loss = 0;
    for (int i = 0; i < 50; i++) {
        pump_tray(20);
        if ((collected_events & EVENT_WATCHER_LOST) != 0) {
            saw_loss = 1;
            break;
        }
    }
    CHECK(saw_loss);
    check_status("unavailable");
    CHECK(blooddrive_tray_show(1) == -1);

    CHECK(start_watcher() == 0);
    collected_events = 0;
    int registered = 0;
    for (int i = 0; i < 50; i++) {
        pump_tray(20);
        char status[128];
        if (blooddrive_tray_status(status, sizeof(status)) >= 0 &&
            strncmp(status, "registered:", 11) == 0) {
            registered = 1;
            break;
        }
    }
    CHECK(registered);
    char service[160];
    CHECK(blooddrive_tray_service_name(service, sizeof(service)) > 0);
    run_client(CLIENT_WATCHER_ITEMS_PRESENT, service);
}

static void test_repeated_lifecycle(void) {
    for (int i = 0; i < 100; i++) {
        CHECK(blooddrive_tray_initialize() == 0);
        char service[160];
        CHECK(blooddrive_tray_service_name(service, sizeof(service)) > 0);
        CHECK(blooddrive_tray_show(1) == 0);
        run_client(CLIENT_SNI_STATUS_ACTIVE, service);
        CHECK(blooddrive_tray_menu_event(MENU_SHOW) == 0);
        CHECK(blooddrive_tray_menu_event(MENU_HIDE) == 0);
        uint32_t before = blooddrive_tray_activation_count();
        run_client(CLIENT_MENU_EVENT_ACTIVATE, service);
        CHECK(blooddrive_tray_activation_count() == before + 1);
        CHECK(blooddrive_tray_shutdown() == 0);
    }
    /* Leave a live registration for the watcher-loss and shutdown tests. */
    CHECK(blooddrive_tray_initialize() == 0);
}

static void test_shutdown(void) {
    char service[160], owned_name[160];
    CHECK(blooddrive_tray_service_name(service, sizeof(service)) > 0);
    strcpy(owned_name, service);
    collected_events = 0;
    CHECK(blooddrive_tray_shutdown() == 0);
    check_status("unavailable");
    CHECK(blooddrive_tray_service_name(service, sizeof(service)) == 0);
    CHECK(blooddrive_tray_activation_count() == 0);
    pump_tray(0);
    CHECK(collected_events == 0);
    CHECK(blooddrive_tray_shutdown() == 0); // idempotent shutdown

    run_client(CLIENT_NAME_HAS_NO_OWNER, owned_name);
    int empty = 1;
    for (int i = 0; i < 30; i++) {
        empty = run_client_status(CLIENT_WATCHER_ITEMS_EMPTY, NULL);
        if (empty == 0) break;
        usleep(20000);
    }
    CHECK(empty == 0);
    run_client(CLIENT_LIST_NO_SNI, NULL);
    wait_for_other_name();
    CHECK(other_connection != NULL && dbus_connection_get_is_connected(other_connection));
}

static void test_empty_watcher_items(void) {
    // The watcher is live but has no registered SNI after test_shutdown().
    // Recurse into the empty array explicitly; never treat it as a failure.
    run_client(CLIENT_WATCHER_ITEMS_EMPTY, NULL);
}

static void open_other_client(void) {
    DBusError error;
    dbus_error_init(&error);
    other_connection = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
    if (other_connection == NULL)
        fprintf(stderr, "other client bus error: %s (address %s)\n",
                error.message ? error.message : "unknown", getenv("DBUS_SESSION_BUS_ADDRESS"));
    CHECK(other_connection != NULL);
    dbus_connection_set_exit_on_disconnect(other_connection, FALSE);
    uint32_t result = dbus_bus_request_name(other_connection, OTHER_NAME,
                                            DBUS_NAME_FLAG_DO_NOT_QUEUE, &error);
    CHECK(!dbus_error_is_set(&error));
    CHECK(result == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER);
    dbus_error_free(&error);
}

int main(int argc, char **argv) {
    fixture_pid = getpid();
    if (argc > 0 && argv[0] != NULL) test_program_path = argv[0];
    if (argc == 2 && strcmp(argv[1], "--unavailable-only") == 0) {
        CHECK(atexit(cleanup_fixture) == 0);
        test_unavailable_bus();
        return 0;
    }
    const char *address = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (address != NULL) original_bus_address = strdup(address);
    CHECK(original_bus_address != NULL || address == NULL);
    CHECK(atexit(cleanup_fixture) == 0);

    run_unavailable_test();
    CHECK(start_daemon() == 1);
    open_other_client();
    test_watcher_absent();
    test_x11_fallback();
    CHECK(start_watcher() == 0);
    test_registered_host();
    test_forked_child_exit();
    test_watcher_loss_and_restart();
    test_repeated_lifecycle();
    test_shutdown();
    test_empty_watcher_items();

    // A bus which disappears after a successful lifecycle is also honest.  Use
    // another child because the parent's libdbus address cache is now valid.
    run_unavailable_test();

    stop_watcher();
    if (other_connection != NULL) {
        dbus_connection_close(other_connection);
        dbus_connection_unref(other_connection);
        other_connection = NULL;
    }
    stop_daemon();
    restore_bus_address();
    puts("tray_tests: private bus, watcher registration, SNI, DBusMenu, cleanup, and unavailable paths passed");
    return 0;
}
