// Native fake-portal regression: a denied SelectDevices with a restore token
// must issue one prompt and remain latched until explicit remote_close().
#include "../blooddrive_portal.c"
#include <assert.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>

static DBusConnection *fake_conn = NULL;
static pthread_t fake_thread;
static int fake_stop = 0;
static int fake_select_calls = 0;
static int fake_saw_restore = 0;
static int fake_token_calls = 0;
static int fake_stale_once = 0;
static pid_t fake_bus_pid = -1;

static int fake_dict_string(DBusMessage *msg, const char *want, char *out, size_t cap) {
    DBusMessageIter iter;
    if (!dbus_message_iter_init(msg, &iter)) return 0;
    while (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_INVALID) {
        if (dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_ARRAY) {
            DBusMessageIter dict;
            dbus_message_iter_recurse(&iter, &dict);
            while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter entry, variant;
                dbus_message_iter_recurse(&dict, &entry);
                if (dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_STRING) {
                    const char *key = NULL;
                    dbus_message_iter_get_basic(&entry, &key);
                    if (key != NULL && dbus_message_iter_next(&entry) &&
                        dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_VARIANT) {
                        dbus_message_iter_recurse(&entry, &variant);
                        if (strcmp(key, want) == 0 &&
                            dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_STRING) {
                            const char *value = NULL;
                            dbus_message_iter_get_basic(&variant, &value);
                            if (value != NULL) {
                                snprintf(out, cap, "%s", value);
                                return 1;
                            }
                        }
                    }
                }
                dbus_message_iter_next(&dict);
            }
            return 0;
        }
        dbus_message_iter_next(&iter);
    }
    return 0;
}

static void fake_send_response(DBusMessage *call, const char *request_path,
                               uint32_t code, const char *session_path, const char *error) {
    DBusConnection *conn = fake_conn;
    DBusMessage *reply = dbus_message_new_method_return(call);
    assert(reply != NULL);
    DBusMessageIter iter;
    dbus_message_iter_init_append(reply, &iter);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH, &request_path);
    assert(dbus_connection_send(conn, reply, NULL));
    dbus_message_unref(reply);

    DBusMessage *response = dbus_message_new_signal(request_path, BD_PORTAL_REQUEST, "Response");
    assert(response != NULL);
    dbus_message_iter_init_append(response, &iter);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_UINT32, &code);
    DBusMessageIter dict;
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);
    if (session_path != NULL) {
        DBusMessageIter entry, variant;
        const char *key = "session_handle";
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "o", &variant);
        dbus_message_iter_append_basic(&variant, DBUS_TYPE_OBJECT_PATH, &session_path);
        dbus_message_iter_close_container(&entry, &variant);
        dbus_message_iter_close_container(&dict, &entry);
    }
    if (error != NULL) portal_dict_string(&dict, "error", error);
    dbus_message_iter_close_container(&iter, &dict);
    assert(dbus_connection_send(conn, response, NULL));
    dbus_message_unref(response);
}

static DBusHandlerResult fake_portal_filter(DBusConnection *conn, DBusMessage *msg, void *data) {
    (void)data;
    if (dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_METHOD_CALL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    const char *member = dbus_message_get_member(msg);
    if (member == NULL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    if (strcmp(member, "CreateSession") == 0) {
        char handle[128] = "", session[128] = "";
        assert(fake_dict_string(msg, "handle_token", handle, sizeof(handle)));
        assert(fake_dict_string(msg, "session_handle_token", session, sizeof(session)));
        char request[256], session_path[256];
        snprintf(request, sizeof(request), "/org/freedesktop/portal/desktop/request/%s", handle);
        snprintf(session_path, sizeof(session_path), "/org/freedesktop/portal/desktop/session/%s", session);
        fake_send_response(msg, request, 0, session_path, NULL);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (strcmp(member, "SelectDevices") == 0) {
        fake_select_calls++;
        char ignored[128];
        if (fake_dict_string(msg, "restore_token", ignored, sizeof(ignored))) {
            fake_saw_restore = 1;
            fake_token_calls++;
        }
        char handle[128] = "";
        assert(fake_dict_string(msg, "handle_token", handle, sizeof(handle)));
        char request[256];
        snprintf(request, sizeof(request), "/org/freedesktop/portal/desktop/request/%s", handle);
        const char *error = fake_stale_once && fake_select_calls == 1 ? "stale restore token" : NULL;
        fake_send_response(msg, request, 2, NULL, error);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (strcmp(member, "Close") == 0) {
        DBusMessage *reply = dbus_message_new_method_return(msg);
        assert(reply != NULL && dbus_connection_send(conn, reply, NULL));
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static void *fake_service_main(void *unused) {
    (void)unused;
    while (!fake_stop) {
        if (!dbus_connection_read_write_dispatch(fake_conn, 100)) break;
    }
    return NULL;
}

static int start_fake_bus(char *address, size_t cap) {
    int fds[2];
    if (pipe(fds) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]); close(fds[1]);
        return -1;
    }
    if (pid == 0) {
        close(fds[0]);
        if (dup2(fds[1], STDOUT_FILENO) < 0) _exit(127);
        close(fds[1]);
        execlp("dbus-daemon", "dbus-daemon", "--session", "--print-address=1", (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    char buf[4096];
    size_t used = 0;
    struct pollfd pfd = { .fd = fds[0], .events = POLLIN, .revents = 0 };
    while (used + 1 < sizeof(buf)) {
        if (poll(&pfd, 1, 5000) <= 0) break;
        ssize_t n = read(fds[0], buf + used, sizeof(buf) - used - 1);
        if (n <= 0) break;
        used += (size_t)n;
        if (memchr(buf, '\n', used) != NULL) break;
    }
    close(fds[0]);
    if (used == 0) {
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        return -1;
    }
    buf[used] = '\0';
    buf[strcspn(buf, "\r\n")] = '\0';
    if (strlen(buf) >= cap) {
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        return -1;
    }
    strcpy(address, buf);
    fake_bus_pid = pid;
    return 0;
}

int main(void) {
    char address[4096];
    if (start_fake_bus(address, sizeof(address)) != 0) {
        puts("dbus-daemon unavailable; denied-with-token integration skipped");
        return 0;
    }
    assert(setenv("DBUS_SESSION_BUS_ADDRESS", address, 1) == 0);
    DBusError err;
    dbus_error_init(&err);
    fake_conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    assert(fake_conn != NULL);
    assert(dbus_connection_add_filter(fake_conn, fake_portal_filter, NULL, NULL));
    int name_rc = dbus_bus_request_name(fake_conn, BD_PORTAL_SERVICE, DBUS_NAME_FLAG_DO_NOT_QUEUE, &err);
    assert(name_rc == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER || name_rc == DBUS_REQUEST_NAME_REPLY_ALREADY_OWNER);
    assert(pthread_create(&fake_thread, NULL, fake_service_main, NULL) == 0);

    bd_conn = NULL;
    bd_session[0] = '\0';
    bd_stream_count = 0;
    bd_denied = 0;
    snprintf(bd_restore_token, sizeof(bd_restore_token), "token-with-permission");
    DBusConnection *conn = portal_open();
    assert(conn != NULL);
    assert(portal_ensure_session(conn) == 2);
    assert(fake_select_calls == 1 && fake_saw_restore);
    // The latch prevents a second automatic prompt on the next ensure.
    assert(portal_ensure_session(conn) == 2);
    assert(fake_select_calls == 1);
    assert(blooddrive_portal_remote_close() == 0);
    assert(!bd_denied);

    // An explicitly identified stale token is the only response-2 case that
    // retries, and the retry omits the token.  The following ordinary denial
    // still does not cause a third prompt.
    fake_select_calls = 0;
    fake_saw_restore = 0;
    fake_token_calls = 0;
    fake_stale_once = 1;
    snprintf(bd_restore_token, sizeof(bd_restore_token), "stale-token");
    assert(portal_ensure_session(conn) == 2);
    assert(fake_select_calls == 2 && fake_token_calls == 1);
    assert(blooddrive_portal_remote_close() == 0);
    assert(!bd_denied);

    blooddrive_portal_remote_close();
    if (bd_conn != NULL) {
        dbus_connection_close(bd_conn);
        dbus_connection_unref(bd_conn);
        bd_conn = NULL;
    }
    fake_stop = 1;
    assert(pthread_join(fake_thread, NULL) == 0);
    dbus_connection_close(fake_conn);
    dbus_connection_unref(fake_conn);
    fake_conn = NULL;
    kill(fake_bus_pid, SIGTERM);
    waitpid(fake_bus_pid, NULL, 0);
    fake_bus_pid = -1;
    assert(unsetenv("DBUS_SESSION_BUS_ADDRESS") == 0);
    puts("denied-with-token issued one prompt; stale token retried once without token");
    return 0;
}
