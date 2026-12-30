// blooddrive_portal.c — C shim for the XDG Desktop Portal (ScreenCast +
// RemoteDesktop), ported from DeskDive's src/desktop/wayland/portal.rs and
// remote.rs.
//
// Extern-service surface for `desktop_wayland.blood` (namespace
// blooddrive.desktop, extern service PortalSys):
//
//   blooddrive_portal_error(dst, cap)
//       Copies the last error string (NUL-terminated), returns its length.
//   blooddrive_portal_screencast(dst, cap)
//       Establishes ONE combined session (upstream authorize()):
//         RemoteDesktop.CreateSession {handle_token, session_handle_token}
//         RemoteDesktop.SelectDevices(session, {handle_token, types: 3,
//             persist_mode: 2, restore_token: <cached>})
//         ScreenCast.SelectSources(session, {handle_token, types: 1,
//             multiple: true})
//         RemoteDesktop.Start(session, "", {handle_token})
//         ScreenCast.OpenPipeWireRemote(session, {})  // materializes nodes
//       Writes the stream descriptor "node=<primary> width=<w> height=<h>
//       canvas_w=<cw> canvas_h=<ch>" (the primary stream's logical geometry
//       and the composed canvas over ALL shared monitors), returns bytes
//       written; negative on error. The portal shows its consent dialog.
//   blooddrive_portal_capture(dst, cap, width, height)
//       Consumes one frame per shared monitor through gst-launch-1.0
//       (pipewiresrc fd=0 target-object=<pipewire-serial> ! videorate !
//       videoconvert ! videoscale ! video/x-raw,format=RGBA,width=<w>,height=<h>
//       ! fdsink fd=1) and
//       composes them onto the width x height canvas at each stream's
//       position. Returns bytes written (width*height*4) or negative.
//   blooddrive_portal_stream_info(dst, cap)
//       The cached primary stream: "node=<n> width=<w> height=<h>";
//       negative when no session is live.
//   blooddrive_portal_remote_ensure()
//       Establishes the combined session when none is live; 1 when live,
//       negative on error (consent dialog shown).
//   blooddrive_portal_remote_key(keysym, pressed)
//       NotifyKeyboardKeysym(o session, a{sv} options, i keysym, u state).
//   blooddrive_portal_remote_motion(x, y)
//       NotifyPointerMotionAbsolute(o session, a{sv} options, u node,
//       d x, d y) — x/y in the primary stream's LOGICAL pixels (not 0..1),
//       node = the stream's node id (not 0).
//   blooddrive_portal_remote_button(button, pressed)
//       NotifyPointerButton(o session, a{sv} options, i button, u state)
//       (evdev codes: left 0x110, middle 0x112, right 0x111).
//   blooddrive_portal_remote_wheel(delta)
//       NotifyPointerAxisDiscrete(o session, a{sv} options, u axis, i delta)
//       (axis 0 vertical; positive = up).
//   blooddrive_portal_remote_close()
//       Closes the live session (the restore token is kept for reuse).
//   blooddrive_portal_set_restore_token(src, len)
//       Seeds the cached restore token from the Blood side (loaded at
//       startup from the user-only token file). Returns 0.
//   blooddrive_portal_restore_token(dst, cap)
//       Copies the cached token (the last Start's restore_token, or the
//       seeded one) NUL-terminated; bytes written, 0 when none. The Blood
//       side persists it to a user-only file after each Start.
//
// Design notes:
//   * ONE session serves capture AND input (upstream authorize()): the
//     ScreenCast SelectSources runs on the RemoteDesktop session, so the
//     shared monitors and the virtual input devices live together.
//   * The restore token from Start is cached and re-sent in the next
//     SelectDevices (upstream token.rs), with persist_mode=2; a denied
//     SelectDevices retries once without the token (stale-token recovery).
//   * All shared monitors are handled: SelectSources multiple=true, every
//     stream parsed (node/position/size), composed onto one canvas.
//   * One persistent session-bus connection: portal sessions are tied to
//     the connection that created them (verified live).
//   * Method results arrive as org.freedesktop.portal.Request::Response
//     signals ((ua{sv}): 0 accepted, 1 cancelled, anything else denied) on
//     the returned request object path.

#define _GNU_SOURCE

#include <dbus/dbus.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>

#define BD_PORTAL_SERVICE "org.freedesktop.portal.Desktop"
#define BD_PORTAL_ROOT "/org/freedesktop/portal/desktop"
#define BD_PORTAL_CAST "org.freedesktop.portal.ScreenCast"
#define BD_PORTAL_REMOTE "org.freedesktop.portal.RemoteDesktop"
#define BD_PORTAL_REQUEST "org.freedesktop.portal.Request"
#define BD_PORTAL_SESSION "org.freedesktop.portal.Session"
#define BD_PORTAL_CALL_MS 60000 /* the consent dialog may take a while */
#define BD_PORTAL_FRAME_MS 8000 /* first PipeWire frame after Start */
#define BD_MAX_STREAMS 8

// --- Cached portal state (one combined session: capture + input) ----------

static char bd_portal_error[256] = "";
static DBusConnection *bd_conn = NULL;      /* persistent session-bus connection */
static char bd_session[256] = "";           /* combined session object path */
static char bd_restore_token[128] = "";     /* reused across sessions */
// The shared streams (all monitors selected in the consent dialog):
static uint32_t bd_stream_node[BD_MAX_STREAMS];
static int32_t bd_stream_x[BD_MAX_STREAMS];
static int32_t bd_stream_y[BD_MAX_STREAMS];
static uint32_t bd_stream_w[BD_MAX_STREAMS];
static uint32_t bd_stream_h[BD_MAX_STREAMS];
static uint64_t bd_stream_serial[BD_MAX_STREAMS];
static int bd_stream_count = 0;
static unsigned long bd_handle_seq = 0;
static int bd_cleanup_registered = 0;
static void portal_cleanup(void);
int64_t blooddrive_portal_remote_close(void);
/* Authorized PipeWire connection returned by OpenPipeWireRemote.  The
 * descriptor must remain open in the parent and be inherited by gst. */
static int bd_pw_fd = -1;

static void portal_set_error(const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    snprintf(bd_portal_error, sizeof(bd_portal_error), "%s", buf);
}

// Drop the local grant without attempting D-Bus.  This is also required when
// the session bus has disappeared: the next authorization must not inherit a
// stale stream list or authorized PipeWire descriptor.
static void portal_clear_session(void) {
    bd_session[0] = '\0';
    bd_stream_count = 0;
    if (bd_pw_fd >= 0) {
        close(bd_pw_fd);
        bd_pw_fd = -1;
    }
}

// Retire a denied, closed or restarted session. The restore token survives so
// the next handshake can reuse the user's permission without another dialog.
static void portal_retire_session(void) {
    // Close the portal object as well as dropping local state. This is
    // important after a partial handshake: GNOME inhibits new sessions while
    // an earlier session remains alive on the same bus connection.
    if (bd_session[0] != '\0' && bd_conn != NULL) {
        DBusMessage *msg = dbus_message_new_method_call(BD_PORTAL_SERVICE, bd_session,
                                                         BD_PORTAL_SESSION, "Close");
        if (msg != NULL) {
            DBusError err;
            dbus_error_init(&err);
            DBusMessage *reply = dbus_connection_send_with_reply_and_block(bd_conn, msg, 1000, &err);
            if (reply != NULL) dbus_message_unref(reply);
            dbus_error_free(&err);
            dbus_message_unref(msg);
        }
    }
    portal_clear_session();
}

int64_t blooddrive_portal_error(char *dst, int64_t cap) {
    if (dst == NULL || cap <= 0) return 0;
    snprintf(dst, (size_t)cap, "%s", bd_portal_error);
    return (int64_t)strlen(dst);
}

static DBusConnection *portal_open(void) {
    // A persistent private session-bus connection: portal sessions are tied
    // to the connection that created them.  A disconnected connection and its
    // grant are both discarded before a reconnect.
    if (bd_conn != NULL) {
        if (dbus_connection_get_is_connected(bd_conn)) return bd_conn;
        dbus_connection_close(bd_conn);
        dbus_connection_unref(bd_conn);
        bd_conn = NULL;
        portal_clear_session();
    }
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (conn == NULL) {
        portal_set_error("no session bus (%s)", err.message ? err.message : "unknown");
        dbus_error_free(&err);
        return NULL;
    }
    bd_conn = conn;
    if (!bd_cleanup_registered) {
        (void)atexit(portal_cleanup);
        bd_cleanup_registered = 1;
    }
    // The bus only delivers signals to connections with a matching rule:
    // subscribe to the portal's Request::Response signals (AddMatch is
    // ordered before any later method call on this connection).
    DBusError merr;
    dbus_error_init(&merr);
    dbus_bus_add_match(conn, "type='signal',sender='org.freedesktop.portal.Desktop',interface='org.freedesktop.portal.Request',member='Response'", &merr);
    if (dbus_error_is_set(&merr)) {
        portal_set_error("AddMatch failed (%s)", merr.message ? merr.message : "unknown");
        dbus_error_free(&merr);
    }
    return conn;
}

// --- D-Bus helpers ---------------------------------------------------------

typedef struct {
    const char *path;
    const char *handle_token;
    char sender[256];
    char response_path[256];
    char response_sender[256];
    int done;
    int code;
    DBusMessage *reply;
} PortalWait;

static DBusHandlerResult portal_filter(DBusConnection *conn, DBusMessage *msg, void *user) {
    (void)conn;
    PortalWait *w = (PortalWait *)user;
    if (dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_SIGNAL) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    const char *iface = dbus_message_get_interface(msg);
    const char *member = dbus_message_get_member(msg);
    const char *path = dbus_message_get_path(msg);
    const char *sender = dbus_message_get_sender(msg);
    if (!iface || !member || !path) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    if (strcmp(iface, BD_PORTAL_REQUEST) != 0 || strcmp(member, "Response") != 0) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    if (w->path != NULL) {
        if (strcmp(path, w->path) != 0) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    } else if (w->handle_token != NULL) {
        // A portal may emit Response before returning the method reply.  The
        // unique handle token suffix rejects unrelated or stale responses.
        size_t path_len = strlen(path);
        size_t token_len = strlen(w->handle_token);
        if (path_len <= token_len || path[path_len - token_len - 1] != '/' ||
            strcmp(path + path_len - token_len, w->handle_token) != 0) {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
    }
    if (w->sender[0] != '\0' &&
        (sender == NULL || strcmp(sender, w->sender) != 0)) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    DBusMessageIter iter;
    if (!dbus_message_iter_init(msg, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_UINT32) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    uint32_t code = 2;
    dbus_message_iter_get_basic(&iter, &code);
    w->code = (int)code;
    snprintf(w->response_path, sizeof(w->response_path), "%s", path);
    snprintf(w->response_sender, sizeof(w->response_sender), "%s", sender ? sender : "");
    if (w->reply != NULL) dbus_message_unref(w->reply);
    w->reply = dbus_message_ref(msg);
    w->done = 1;
    return DBUS_HANDLER_RESULT_HANDLED;
}

// Sends one method call and waits for its matching portal Response signal.
static int portal_request(DBusConnection *conn, DBusMessage *msg, const char *handle_token,
                          DBusMessage **out_msg) {
    PortalWait w;
    memset(&w, 0, sizeof(w));
    w.code = -1;
    w.handle_token = handle_token;
    if (out_msg != NULL) *out_msg = NULL;
    if (!dbus_connection_add_filter(conn, portal_filter, &w, NULL)) {
        portal_set_error("dbus: cannot install the response filter");
        return -1;
    }
    DBusError err;
    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, BD_PORTAL_CALL_MS, &err);
    if (reply == NULL) {
        dbus_connection_remove_filter(conn, portal_filter, &w);
        if (w.reply != NULL) dbus_message_unref(w.reply);
        portal_set_error("portal method failed (%s)", err.message ? err.message : "unknown");
        dbus_error_free(&err);
        return -1;
    }
    char request_path[256];
    DBusMessageIter iter;
    if (!dbus_message_iter_init(reply, &iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_OBJECT_PATH) {
        dbus_message_unref(reply);
        dbus_connection_remove_filter(conn, portal_filter, &w);
        if (w.reply != NULL) dbus_message_unref(w.reply);
        portal_set_error("portal reply is not a request object path");
        return -1;
    }
    const char *path = NULL;
    dbus_message_iter_get_basic(&iter, &path);
    snprintf(request_path, sizeof(request_path), "%s", path ? path : "");
    const char *sender = dbus_message_get_sender(reply);
    if (sender != NULL) snprintf(w.sender, sizeof(w.sender), "%s", sender);
    w.path = request_path;
    // Validate an early response against the actual reply path and sender.
    if (w.done &&
        (strcmp(w.response_path, request_path) != 0 ||
         (w.sender[0] != '\0' && strcmp(w.response_sender, w.sender) != 0))) {
        dbus_message_unref(w.reply);
        w.reply = NULL;
        w.done = 0;
        w.response_path[0] = '\0';
        w.response_sender[0] = '\0';
    }
    dbus_message_unref(reply);
    time_t deadline = time(NULL) + (BD_PORTAL_CALL_MS / 1000);
    while (!w.done) {
        if (time(NULL) > deadline) {
            dbus_connection_remove_filter(conn, portal_filter, &w);
            if (w.reply != NULL) dbus_message_unref(w.reply);
            portal_set_error("portal response timed out (consent not given?)");
            return -1;
        }
        if (!dbus_connection_read_write_dispatch(conn, 200)) {
            dbus_connection_remove_filter(conn, portal_filter, &w);
            if (w.reply != NULL) dbus_message_unref(w.reply);
            portal_set_error("portal disconnected while waiting for a response");
            return -1;
        }
    }
    dbus_connection_remove_filter(conn, portal_filter, &w);
    DBusMessage *resp = w.reply;
    int code = w.code;
    if (resp == NULL) {
        portal_set_error("portal returned no response");
        return -1;
    }
    if (code != 0) {
        dbus_message_unref(resp);
        if (code == 1) {
            portal_set_error("portal request cancelled by the user");
            return 1;
        }
        portal_set_error("portal %s denied (response %d)", dbus_message_get_member(msg), code);
        return -1;
    }
    if (out_msg != NULL) *out_msg = resp;
    else dbus_message_unref(resp);
    return 0;
}

// Appends one a{sv} entry with a string/uint32/bool/int32 variant value.
static void portal_dict_string(DBusMessageIter *dict, const char *key, const char *value) {
    DBusMessageIter entry, variant;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &value);
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(dict, &entry);
}

static void portal_dict_uint(DBusMessageIter *dict, const char *key, uint32_t value) {
    DBusMessageIter entry, variant;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_UINT32, &value);
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(dict, &entry);
}

static void portal_dict_bool(DBusMessageIter *dict, const char *key, int value) {
    DBusMessageIter entry, variant;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &value);
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(dict, &entry);
}

// Opens an empty a{sv} array container for a message iterator.
static void portal_open_dict(DBusMessageIter *iter, DBusMessageIter *out) {
    dbus_message_iter_open_container(iter, DBUS_TYPE_ARRAY, "{sv}", out);
}

// Reads the results dict (the a{sv} after the response code) of a Response
// signal. Returns the dict's first entry iterator when non-empty (.NULL
// otherwise); the caller walks entries with iter_next.
static DBusMessageIter *portal_results_dict(DBusMessage *msg, DBusMessageIter *scratch) {
    DBusMessageIter iter;
    if (!dbus_message_iter_init(msg, &iter)) return NULL;
    // First argument: the response code (uint32).
    if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_UINT32) return NULL;
    dbus_message_iter_next(&iter);
    // Second argument: a{sv}.
    if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) return NULL;
    dbus_message_iter_recurse(&iter, scratch);
    if (dbus_message_iter_get_arg_type(scratch) != DBUS_TYPE_DICT_ENTRY) return NULL;
    return scratch;
}

// Finds one string/uint property inside a results dict by key. Returns 1
// when found (*out_str / *out_uint filled), 0 when absent.
static int portal_results_property(DBusMessage *msg, const char *want, const char **out_str, uint32_t *out_uint) {
    DBusMessageIter scratch;
    DBusMessageIter *dict = portal_results_dict(msg, &scratch);
    if (dict == NULL) return 0;
    while (dbus_message_iter_get_arg_type(dict) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter entry;
        dbus_message_iter_recurse(dict, &entry);
        const char *key = NULL;
        dbus_message_iter_get_basic(&entry, &key);
        dbus_message_iter_next(&entry); // variant
        DBusMessageIter variant;
        dbus_message_iter_recurse(&entry, &variant);
        if (key != NULL && strcmp(key, want) == 0) {
            int vt = dbus_message_iter_get_arg_type(&variant);
            if (vt == DBUS_TYPE_STRING || vt == DBUS_TYPE_OBJECT_PATH) {
                const char *s = NULL;
                dbus_message_iter_get_basic(&variant, &s);
                if (out_str != NULL) *out_str = s ? s : "";
                return 1;
            }
            if (vt == DBUS_TYPE_UINT32) {
                uint32_t u = 0;
                dbus_message_iter_get_basic(&variant, &u);
                if (out_uint != NULL) *out_uint = u;
                return 1;
            }
            return 0;
        }
        dbus_message_iter_next(dict);
    }
    return 0;
}

// --- The combined session (upstream authorize()) ---------------------------

// Reads one (ii) struct out of a variant iterator (position/size pairs).
static void portal_variant_pair(DBusMessageIter *variant, int32_t *out_a, int32_t *out_b) {
    DBusMessageIter pair;
    dbus_message_iter_recurse(variant, &pair);
    if (dbus_message_iter_get_arg_type(&pair) == DBUS_TYPE_INT32) {
        dbus_message_iter_get_basic(&pair, out_a);
        dbus_message_iter_next(&pair);
        if (dbus_message_iter_get_arg_type(&pair) == DBUS_TYPE_INT32) {
            dbus_message_iter_get_basic(&pair, out_b);
        }
    }
}

// The combined handshake: RemoteDesktop CreateSession -> SelectDevices ->
// ScreenCast SelectSources (same session) -> RemoteDesktop Start ->
// OpenPipeWireRemote. Caches session + streams + restore token.
static int portal_ensure_session_inner(DBusConnection *conn) {
    if (bd_session[0] != '\0') return 0; // cached
    // Each portal call gets its OWN handle_token: the portal derives the
    // request object path from it, and one shared token across calls
    // collides ("An object is already exported ..." — observed with
    // xdg-desktop-portal-gnome 50 on every run).
    long stamp = (long)time(NULL);
    unsigned long seq = ++bd_handle_seq;
    int pid = (int)getpid();
    char h_create[64];
    char h_devices[64];
    char h_sources[64];
    char h_start[64];
    char session_token[64];
    snprintf(h_create, sizeof(h_create), "blooddrive_%d_%ld_%lu_create", pid, stamp, seq);
    snprintf(h_devices, sizeof(h_devices), "blooddrive_%d_%ld_%lu_devices", pid, stamp, seq);
    snprintf(h_sources, sizeof(h_sources), "blooddrive_%d_%ld_%lu_sources", pid, stamp, seq);
    snprintf(h_start, sizeof(h_start), "blooddrive_%d_%ld_%lu_start", pid, stamp, seq);
    snprintf(session_token, sizeof(session_token), "blooddrive_sess_%d_%ld_%lu", pid, stamp, seq);

    // 1. RemoteDesktop.CreateSession — options MUST carry handle_token and
    //    session_handle_token (missing session_handle_token trips the
    //    portal's xdp-session.c assertion).
    DBusMessage *msg = dbus_message_new_method_call(BD_PORTAL_SERVICE, BD_PORTAL_ROOT, BD_PORTAL_REMOTE, "CreateSession");
    if (msg == NULL) {
        portal_set_error("out of memory");
        return -1;
    }
    DBusMessageIter iter;
    dbus_message_iter_init_append(msg, &iter);
    DBusMessageIter dict;
    portal_open_dict(&iter, &dict);
    portal_dict_string(&dict, "handle_token", h_create);
    portal_dict_string(&dict, "session_handle_token", session_token);
    dbus_message_iter_close_container(&iter, &dict);
    DBusMessage *resp = NULL;
    int rc = portal_request(conn, msg, h_create, &resp);
    dbus_message_unref(msg);
    if (rc != 0) return rc < 0 ? -1 : 1;
    char session_path[256];
    session_path[0] = '\0';
    if (resp != NULL) {
        const char *s = NULL;
        uint32_t u = 0;
        if (portal_results_property(resp, "session_handle", &s, &u)) {
            snprintf(session_path, sizeof(session_path), "%s", s ? s : "");
        }
        dbus_message_unref(resp);
    }
    if (session_path[0] == '\0') {
        portal_set_error("RemoteDesktop CreateSession returned no session handle");
        return -1;
    }
    // Publish the path immediately so the failure wrapper can Close a
    // partially-created session on every later error return.
    snprintf(bd_session, sizeof(bd_session), "%s", session_path);
    DBusError path_err;
    dbus_error_init(&path_err);
    if (!dbus_validate_path(session_path, &path_err)) {
        portal_set_error("RemoteDesktop CreateSession returned an invalid session handle");
        dbus_error_free(&path_err);
        return -1;
    }
    dbus_error_free(&path_err);
    // CreateSession must honor session_handle_token.  Checking the returned
    // path prevents a stale or malformed response from authorizing a different
    // session on the shared bus connection.
    size_t session_path_len = strlen(session_path);
    size_t session_token_len = strlen(session_token);
    if (session_path_len <= session_token_len ||
        session_path[session_path_len - session_token_len - 1] != '/' ||
        strcmp(session_path + session_path_len - session_token_len, session_token) != 0) {
        portal_set_error("RemoteDesktop CreateSession session handle does not match session_handle_token");
        return -1;
    }

    // 2. RemoteDesktop.SelectDevices (types=3: keyboard | pointer) on the
    //    SAME session. A remote-desktop session's persistence options
    //    (persist_mode + restore_token) belong here; ScreenCast.SelectSources
    //    rejects them for remote-desktop sessions. Reuse the cached restore
    //    token; a stale one retries once without it.
    const char *spath = session_path;
    for (int attempt = 0; attempt < 2; attempt++) {
        msg = dbus_message_new_method_call(BD_PORTAL_SERVICE, BD_PORTAL_ROOT, BD_PORTAL_REMOTE, "SelectDevices");
        if (msg == NULL) {
            portal_set_error("out of memory");
            return -1;
        }
        dbus_message_iter_init_append(msg, &iter);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH, &spath);
        portal_open_dict(&iter, &dict);
        char h_devices_attempt[80];
        snprintf(h_devices_attempt, sizeof(h_devices_attempt), "%s_%d", h_devices, attempt);
        portal_dict_string(&dict, "handle_token", h_devices_attempt);
        portal_dict_uint(&dict, "types", 3);
        portal_dict_uint(&dict, "persist_mode", 2);
        if (attempt == 0 && bd_restore_token[0] != '\0') {
            portal_dict_string(&dict, "restore_token", bd_restore_token);
        }
        dbus_message_iter_close_container(&iter, &dict);
        resp = NULL;
        rc = portal_request(conn, msg, h_devices_attempt, &resp);
        dbus_message_unref(msg);
        if (rc == 0) {
            if (resp != NULL) dbus_message_unref(resp);
            break;
        }
        // A cancelled request is a user decision, not a stale token failure.
        if (rc == 1 || attempt == 1 || bd_restore_token[0] == '\0') return rc;
        // Stale restore token: retry without it.
        portal_set_error("");
    }

    // 3. ScreenCast.SelectSources on the SAME session (all monitors:
    //    multiple=true). Persistence is configured in SelectDevices above —
    //    a remote-desktop session cannot persist through SelectSources.
    msg = dbus_message_new_method_call(BD_PORTAL_SERVICE, BD_PORTAL_ROOT, BD_PORTAL_CAST, "SelectSources");
    if (msg == NULL) {
        portal_set_error("out of memory");
        return -1;
    }
    dbus_message_iter_init_append(msg, &iter);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH, &spath);
    portal_open_dict(&iter, &dict);
    portal_dict_string(&dict, "handle_token", h_sources);
    portal_dict_uint(&dict, "types", 1);
    portal_dict_bool(&dict, "multiple", 1);
    dbus_message_iter_close_container(&iter, &dict);
    resp = NULL;
    rc = portal_request(conn, msg, h_sources, &resp);
    dbus_message_unref(msg);
    if (rc != 0) return rc;
    if (resp != NULL) dbus_message_unref(resp);

    // 4. RemoteDesktop.Start (parent window "") on the SAME session.
    msg = dbus_message_new_method_call(BD_PORTAL_SERVICE, BD_PORTAL_ROOT, BD_PORTAL_REMOTE, "Start");
    if (msg == NULL) {
        portal_set_error("out of memory");
        return -1;
    }
    dbus_message_iter_init_append(msg, &iter);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH, &spath);
    const char *empty = "";
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &empty);
    portal_open_dict(&iter, &dict);
    portal_dict_string(&dict, "handle_token", h_start);
    dbus_message_iter_close_container(&iter, &dict);
    resp = NULL;
    rc = portal_request(conn, msg, h_start, &resp);
    dbus_message_unref(msg);
    if (rc != 0) return rc;

    // 5. Parse the Start results: devices, streams (all shared monitors),
    //    restore_token (cached for the next SelectSources).
    bd_stream_count = 0;
    if (resp != NULL) {
        const char *token = NULL;
        uint32_t dummy = 0;
        if (portal_results_property(resp, "restore_token", &token, &dummy) && token != NULL && token[0] != '\0') {
            snprintf(bd_restore_token, sizeof(bd_restore_token), "%s", token);
        }
        DBusMessageIter scratch;
        DBusMessageIter *dict2 = portal_results_dict(resp, &scratch);
        if (dict2 != NULL) {
            while (dbus_message_iter_get_arg_type(dict2) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter entry;
                dbus_message_iter_recurse(dict2, &entry);
                const char *key = NULL;
                dbus_message_iter_get_basic(&entry, &key);
                dbus_message_iter_next(&entry);
                DBusMessageIter variant;
                dbus_message_iter_recurse(&entry, &variant);
                if (key != NULL && strcmp(key, "streams") == 0) {
                    // Variant containing an array of (u, a{sv}) structs
                    // (GNOME's xdg-desktop-portal-gnome shape, verified
                    // live): node id + {id, source_type, position, size}.
                    DBusMessageIter arr;
                    dbus_message_iter_recurse(&variant, &arr);
                    while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_STRUCT && bd_stream_count < BD_MAX_STREAMS) {
                        DBusMessageIter stream;
                        dbus_message_iter_recurse(&arr, &stream); // (u, a{sv})
                        uint32_t snode = 0;
                        if (dbus_message_iter_get_arg_type(&stream) == DBUS_TYPE_UINT32) {
                            dbus_message_iter_get_basic(&stream, &snode);
                        }
                        dbus_message_iter_next(&stream); // to a{sv}
                        int32_t sx = 0, sy = 0, sw = 0, sh = 0;
                        uint64_t serial = 0;
                        if (dbus_message_iter_get_arg_type(&stream) == DBUS_TYPE_ARRAY) {
                            DBusMessageIter sprops;
                            dbus_message_iter_recurse(&stream, &sprops);
                            while (dbus_message_iter_get_arg_type(&sprops) == DBUS_TYPE_DICT_ENTRY) {
                                DBusMessageIter pentry;
                                dbus_message_iter_recurse(&sprops, &pentry);
                                const char *pkey = NULL;
                                dbus_message_iter_get_basic(&pentry, &pkey);
                                dbus_message_iter_next(&pentry);
                                DBusMessageIter pvariant;
                                dbus_message_iter_recurse(&pentry, &pvariant);
                                if (pkey != NULL && strcmp(pkey, "position") == 0) {
                                    portal_variant_pair(&pvariant, &sx, &sy);
                                } else if (pkey != NULL && strcmp(pkey, "size") == 0) {
                                    portal_variant_pair(&pvariant, &sw, &sh);
                                } else if (pkey != NULL && strcmp(pkey, "pipewire-serial") == 0 &&
                                           dbus_message_iter_get_arg_type(&pvariant) == DBUS_TYPE_UINT64) {
                                    dbus_message_iter_get_basic(&pvariant, &serial);
                                }
                                dbus_message_iter_next(&sprops);
                            }
                        }
                        if (snode != 0) {
                            bd_stream_node[bd_stream_count] = snode;
                            bd_stream_x[bd_stream_count] = sx;
                            bd_stream_y[bd_stream_count] = sy;
                            bd_stream_w[bd_stream_count] = sw > 0 ? (uint32_t)sw : 1920;
                            bd_stream_h[bd_stream_count] = sh > 0 ? (uint32_t)sh : 1080;
                            bd_stream_serial[bd_stream_count] = serial;
                            bd_stream_count++;
                        }
                        dbus_message_iter_next(&arr);
                    }
                }
                dbus_message_iter_next(dict2);
            }
        }
        dbus_message_unref(resp);
    }
    if (bd_stream_count == 0) {
        portal_set_error("portal Start returned no streams");
        return -1;
    }
    snprintf(bd_session, sizeof(bd_session), "%s", session_path);

    // 6. OpenPipeWireRemote materializes the streams' PipeWire nodes and
    //    returns the authorized PipeWire connection.  Keep a duplicated fd:
    //    gst must connect through this descriptor (fd=0 in the child), not
    //    through a new default-context connection.
    msg = dbus_message_new_method_call(BD_PORTAL_SERVICE, BD_PORTAL_ROOT, BD_PORTAL_CAST, "OpenPipeWireRemote");
    if (msg == NULL) {
        portal_set_error("out of memory");
        return -1;
    }
    dbus_message_iter_init_append(msg, &iter);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH, &spath);
    portal_open_dict(&iter, &dict);
    dbus_message_iter_close_container(&iter, &dict);
    DBusError oerr;
    dbus_error_init(&oerr);
    DBusMessage *oreply = dbus_connection_send_with_reply_and_block(conn, msg, BD_PORTAL_CALL_MS, &oerr);
    dbus_message_unref(msg);
    if (oreply == NULL) {
        portal_set_error("OpenPipeWireRemote failed (%s)", oerr.message ? oerr.message : "unknown");
        portal_retire_session();
        dbus_error_free(&oerr);
        return -1;
    }
    DBusMessageIter oiter;
    int remote_fd = -1;
    int retained_fd = -1;
    if (dbus_message_iter_init(oreply, &oiter) &&
        dbus_message_iter_get_arg_type(&oiter) == DBUS_TYPE_UNIX_FD) {
        dbus_message_iter_get_basic(&oiter, &remote_fd);
    }
    if (remote_fd >= 0) {
        // libdbus owns the fd attached to oreply and closes it on unref.
        // Duplicate while the reply is alive, then mark the retained fd
        // close-on-exec; the child dup2()s it to stdin for pipewiresrc.
        retained_fd = dup(remote_fd);
        if (retained_fd >= 0) {
            int flags = fcntl(retained_fd, F_GETFD);
            if (flags < 0 || fcntl(retained_fd, F_SETFD, flags | FD_CLOEXEC) < 0) {
                close(retained_fd);
                retained_fd = -1;
            }
        }
    }
    dbus_message_unref(oreply);
    if (remote_fd < 0) {
        portal_set_error("OpenPipeWireRemote returned no PipeWire fd");
        portal_retire_session();
        return -1;
    }
    if (retained_fd < 0) {
        portal_set_error("cannot retain PipeWire fd (%s)", strerror(errno));
        portal_retire_session();
        return -1;
    }
    if (bd_pw_fd >= 0) close(bd_pw_fd);
    bd_pw_fd = retained_fd;
    return 0;
}

static int portal_ensure_session(DBusConnection *conn) {
    int rc = portal_ensure_session_inner(conn);
    if (rc != 0) portal_retire_session();
    return rc;
}

// The composed canvas over all shared streams (union of their rectangles).
static void portal_canvas(uint32_t *out_w, uint32_t *out_h, int32_t *out_min_x, int32_t *out_min_y) {
    int32_t min_x = bd_stream_x[0], min_y = bd_stream_y[0];
    int32_t max_x = min_x + (int32_t)bd_stream_w[0], max_y = min_y + (int32_t)bd_stream_h[0];
    for (int i = 1; i < bd_stream_count; i++) {
        if (bd_stream_x[i] < min_x) min_x = bd_stream_x[i];
        if (bd_stream_y[i] < min_y) min_y = bd_stream_y[i];
        if (bd_stream_x[i] + (int32_t)bd_stream_w[i] > max_x) max_x = bd_stream_x[i] + (int32_t)bd_stream_w[i];
        if (bd_stream_y[i] + (int32_t)bd_stream_h[i] > max_y) max_y = bd_stream_y[i] + (int32_t)bd_stream_h[i];
    }
    *out_min_x = min_x;
    *out_min_y = min_y;
    *out_w = (uint32_t)(max_x - min_x);
    *out_h = (uint32_t)(max_y - min_y);
}

int64_t blooddrive_portal_screencast(char *dst, int64_t cap) {
    if (dst == NULL || cap <= 0) {
        portal_set_error("portal descriptor buffer is empty");
        return -1;
    }
    DBusConnection *conn = portal_open();
    if (conn == NULL) return -1;
    int rc = portal_ensure_session(conn);
    if (rc == 0 && cap > 0) {
        uint32_t cw = 0, ch = 0;
        int32_t min_x = 0, min_y = 0;
        portal_canvas(&cw, &ch, &min_x, &min_y);
        snprintf(dst, (size_t)cap, "node=%u width=%u height=%u canvas_w=%u canvas_h=%u", bd_stream_node[0], bd_stream_w[0], bd_stream_h[0], cw, ch);
    }
    return rc == 0 ? (int64_t)strlen(dst) : -1;
}

int64_t blooddrive_portal_stream_info(char *dst, int64_t cap) {
    if (dst == NULL || cap <= 0) {
        portal_set_error("portal stream descriptor buffer is empty");
        return -1;
    }
    if (bd_session[0] == '\0') {
        portal_set_error("no portal session live");
        return -1;
    }
    if (cap > 0) {
        snprintf(dst, (size_t)cap, "node=%u width=%u height=%u", bd_stream_node[0], bd_stream_w[0], bd_stream_h[0]);
    }
    return (int64_t)strlen(dst);
}

// Consumes one frame of one stream through gst-launch-1.0 into `dst`
// (width*height*4 RGBA). Returns bytes written or negative. The child uses
// the authorized OpenPipeWireRemote descriptor and the stream's serial.
static int64_t portal_consume_gst(uint32_t node, uint32_t width, uint32_t height, uint8_t *dst, int64_t cap) {
    if (dst == NULL || width == 0 || height == 0 || cap < 0 ||
        width > INT32_MAX || height > INT32_MAX) {
        portal_set_error("invalid portal frame geometry or buffer");
        return -1;
    }
    uint64_t need64 = (uint64_t)width * 4u * (uint64_t)height;
    if (need64 > (uint64_t)SIZE_MAX || need64 > (uint64_t)cap) {
        portal_set_error("capture buffer too small for %ux%u RGBA", width, height);
        return -1;
    }
    size_t need = (size_t)need64;
    // pipe() for gst's stdout (fdsink fd=1).
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        portal_set_error("pipe failed (%s)", strerror(errno));
        return -1;
    }
    // Keep both pipe descriptors above stdin/stdout/stderr.  This makes the
    // child's dup2/close sequence safe even when the caller had a closed
    // standard descriptor before forking.
    for (int i = 0; i < 2; i++) {
        if (pipefd[i] < 3) {
            int moved = fcntl(pipefd[i], F_DUPFD_CLOEXEC, 3);
            if (moved < 0) {
                int saved = errno;
                close(pipefd[0]);
                close(pipefd[1]);
                portal_set_error("cannot relocate capture pipe (%s)", strerror(saved));
                return -1;
            }
            close(pipefd[i]);
            pipefd[i] = moved;
        }
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        portal_set_error("fork failed (%s)", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        // Child: stdin = the authorized PipeWire connection; stdout = pipe.
        if (bd_pw_fd >= 0) {
            if (dup2(bd_pw_fd, 0) < 0) _exit(127);
            if (bd_pw_fd > 2) close(bd_pw_fd);
        } else {
            int devnull = open("/dev/null", O_RDONLY);
            if (devnull >= 0) {
                dup2(devnull, 0);
                if (devnull > 2) close(devnull);
            }
        }
        dup2(pipefd[1], 1);
        if (pipefd[0] != 0) close(pipefd[0]);
        if (pipefd[1] != 1) close(pipefd[1]);
        // dup2 clears CLOEXEC on the new descriptor, except when the source
        // already happened to be fd 0 or 1.
        fcntl(0, F_SETFD, 0);
        fcntl(1, F_SETFD, 0);
        uint64_t serial = 0;
        for (int i = 0; i < bd_stream_count; i++) {
            if (bd_stream_node[i] == node) serial = bd_stream_serial[i];
        }
        char src_arg[96];
        if (serial != 0) {
            snprintf(src_arg, sizeof(src_arg), "target-object=%llu", (unsigned long long)serial);
        } else {
            snprintf(src_arg, sizeof(src_arg), "path=%u", node);
        }
        char caps_arg[160];
        snprintf(caps_arg, sizeof(caps_arg), "video/x-raw,format=RGBA,width=%u,height=%u", width, height);
        char *args[] = {
            "gst-launch-1.0", "-q",
            "pipewiresrc", "fd=0", src_arg, "keepalive-time=250", "num-buffers=1",
            "!", "videorate", "drop-only=true", "max-rate=8",
            "!", "videoconvert",
            "!", "videoscale",
            "!", caps_arg,
            "!", "fdsink", "fd=1", "sync=false",
            NULL,
        };
        execvp("gst-launch-1.0", args);
        _exit(127);
    }
    close(pipefd[1]);

    // Read one frame (width*height*4 RGBA bytes) with a deadline.
    size_t got = 0;
    time_t deadline = time(NULL) + (BD_PORTAL_FRAME_MS / 1000);
    int64_t result = -1;
    while (got < need) {
        struct pollfd pfd;
        pfd.fd = pipefd[0];
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, 500);
        if (pr == 0) {
            if (time(NULL) > deadline) {
                portal_set_error("timed out waiting for the portal frame");
                break;
            }
            continue;
        }
        if (pr < 0) {
            if (errno == EINTR) continue;
            portal_set_error("poll failed (%s)", strerror(errno));
            break;
        }
        ssize_t r = read(pipefd[0], dst + got, need - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            portal_set_error("frame read failed (%s)", strerror(errno));
            break;
        }
        if (r == 0) {
            if (got > 0 && (int64_t)got >= (int64_t)need) break;
            portal_set_error("gst-launch exited before delivering a frame (is GStreamer + pipewiresrc installed?)");
            break;
        }
        got += (size_t)r;
    }
    kill(pid, 9);
    int status = 0;
    (void)status;
    waitpid(pid, &status, 0);
    close(pipefd[0]);
    if (got >= need) {
        result = (int64_t)got;
    } else if (result < 0 && bd_portal_error[0] == '\0') {
        portal_set_error("portal frame delivery failed");
    }
    return result;
}

static int64_t portal_capture_region(uint8_t *dst, int64_t cap, int64_t width, int64_t height, int64_t origin_x, int64_t origin_y) {
    if (dst == NULL || width <= 0 || height <= 0 || cap < 0 ||
        width > INT32_MAX || height > INT32_MAX ||
        origin_x < INT32_MIN || origin_x > INT32_MAX ||
        origin_y < INT32_MIN || origin_y > INT32_MAX) {
        portal_set_error("invalid portal capture geometry, origin, or buffer");
        return -1;
    }
    size_t w = (size_t)width;
    size_t h = (size_t)height;
    uint64_t canvas_need64 = (uint64_t)w * 4u * (uint64_t)h;
    if (canvas_need64 > (uint64_t)SIZE_MAX) {
        portal_set_error("portal capture dimensions overflow");
        return -1;
    }
    if (canvas_need64 > (uint64_t)cap) {
        portal_set_error("capture buffer too small for %lldx%lld RGBA", (long long)width, (long long)height);
        return -1;
    }
    size_t canvas_need = (size_t)canvas_need64;
    DBusConnection *conn = portal_open();
    if (conn == NULL) return -1;
    if (portal_ensure_session(conn) != 0) return -1;
    // Portal positions and sizes are logical pixels.  Use 64-bit offsets so
    // negative desktop origins and large monitor layouts cannot wrap int32_t.
    memset(dst, 0, canvas_need);
    int captured_streams = 0;
    for (int i = 0; i < bd_stream_count; i++) {
        int64_t dx = (int64_t)bd_stream_x[i] - origin_x;
        int64_t dy = (int64_t)bd_stream_y[i] - origin_y;
        if (dx >= width || dy >= height ||
            dx + (int64_t)bd_stream_w[i] <= 0 || dy + (int64_t)bd_stream_h[i] <= 0) {
            continue;
        }
        captured_streams = 1;
        if (bd_stream_w[i] == 0 || bd_stream_h[i] == 0 ||
            bd_stream_w[i] > INT32_MAX || bd_stream_h[i] > INT32_MAX) {
            portal_set_error("invalid portal stream geometry");
            return -1;
        }
        uint64_t frame_need64 = (uint64_t)bd_stream_w[i] * 4u * (uint64_t)bd_stream_h[i];
        if (frame_need64 > (uint64_t)SIZE_MAX || frame_need64 > (uint64_t)INT64_MAX) {
            portal_set_error("portal stream geometry overflow");
            return -1;
        }
        size_t frame_need = (size_t)frame_need64;
        uint8_t *frame = (uint8_t *)malloc(frame_need);
        if (frame == NULL) {
            portal_set_error("out of memory for the stream frame");
            return -1;
        }
        int64_t got = portal_consume_gst(bd_stream_node[i], bd_stream_w[i], bd_stream_h[i], frame, (int64_t)frame_need);
        if (got < 0) {
            free(frame);
            portal_retire_session();
            return -1;
        }
        for (uint32_t y = 0; y < bd_stream_h[i]; y++) {
            int64_t cy = dy + (int64_t)y;
            if (cy < 0 || cy >= height) continue;
            for (uint32_t x = 0; x < bd_stream_w[i]; x++) {
                int64_t cx = dx + (int64_t)x;
                if (cx < 0 || cx >= width) continue;
                size_t src_i = ((size_t)y * bd_stream_w[i] + x) * 4;
                size_t dst_i = ((size_t)cy * w + (size_t)cx) * 4;
                if (src_i + 3 < (size_t)got && dst_i + 3 < canvas_need) {
                    dst[dst_i] = frame[src_i];
                    dst[dst_i + 1] = frame[src_i + 1];
                    dst[dst_i + 2] = frame[src_i + 2];
                    dst[dst_i + 3] = frame[src_i + 3];
                }
            }
        }
        free(frame);
    }
    // A region outside every shared stream is not a frame-delivery error;
    // the Blood layer can skip that monitor and retain a black gap.
    if (captured_streams == 0) return 0;
    return (int64_t)canvas_need;
}


int64_t blooddrive_portal_capture(uint8_t *dst, int64_t cap, int64_t width, int64_t height) {
    DBusConnection *conn = portal_open();
    if (conn == NULL) return -1;
    if (portal_ensure_session(conn) < 0) return -1;
    uint32_t cw = 0, ch = 0;
    int32_t min_x = 0, min_y = 0;
    portal_canvas(&cw, &ch, &min_x, &min_y);
    return portal_capture_region(dst, cap, width, height, min_x, min_y);
}

// Capture exactly the requested desktop rectangle, including negative origins.
// Returns the RGBA byte count, 0 when no shared stream intersects the region,
// or negative on a portal/frame error.
int64_t blooddrive_portal_capture_region(uint8_t *dst, int64_t cap, int64_t width, int64_t height,
                                         int64_t origin_x, int64_t origin_y) {
    return portal_capture_region(dst, cap, width, height, origin_x, origin_y);
}

// --- RemoteDesktop input (same combined session) ----------------------------

int64_t blooddrive_portal_remote_live(void) {
    // Release paths must not create a portal session or wait for consent.
    return bd_session[0] != '\0' ? 1 : 0;
}

int64_t blooddrive_portal_remote_ensure(void) {
    DBusConnection *conn = portal_open();
    if (conn == NULL) return -1;
    int rc = portal_ensure_session(conn);
    return rc == 0 ? 1 : -1;
}

// Builds + sends one Notify method (o session, a{sv} empty options, then
// the caller's tail arguments appended through *out_iter).
static int64_t portal_notify_send(DBusMessage *msg) {
    DBusConnection *conn = portal_open();
    if (conn == NULL) {
        dbus_message_unref(msg);
        portal_clear_session();
        return -1;
    }
    DBusError err;
    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, BD_PORTAL_CALL_MS, &err);
    dbus_message_unref(msg);
    if (reply == NULL) {
        portal_set_error("portal session closed, denied or restarted (%s); reconnect and authorize again",
                         err.message ? err.message : "unknown");
        portal_retire_session();
        dbus_error_free(&err);
        return -1;
    }
    dbus_message_unref(reply);
    return 0;
}

// The shared Notify prefix: (o session, a{sv} options). The caller's
// iterator (*out_iter) is positioned for the tail arguments.
static DBusMessage *portal_notify_begin(const char *method, DBusMessageIter *out_tail) {
    DBusMessage *msg = dbus_message_new_method_call(BD_PORTAL_SERVICE, BD_PORTAL_ROOT, BD_PORTAL_REMOTE, method);
    if (msg == NULL) {
        portal_set_error("out of memory");
        return NULL;
    }
    DBusMessageIter iter;
    dbus_message_iter_init_append(msg, &iter);
    const char *spath = bd_session;
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH, &spath);
    DBusMessageIter dict;
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);
    dbus_message_iter_close_container(&iter, &dict);
    *out_tail = iter;
    return msg;
}

int64_t blooddrive_portal_remote_key(int64_t keysym, int64_t pressed) {
    if (bd_session[0] == '\0') {
        portal_set_error("no portal session live");
        return -1;
    }
    DBusMessageIter tail;
    DBusMessage *msg = portal_notify_begin("NotifyKeyboardKeysym", &tail);
    if (msg == NULL) return -1;
    // (o a{sv} i u): the keysym is an int32, the state a uint32.
    int32_t key = (int32_t)keysym;
    uint32_t state = pressed ? 1u : 0u;
    dbus_message_iter_append_basic(&tail, DBUS_TYPE_INT32, &key);
    dbus_message_iter_append_basic(&tail, DBUS_TYPE_UINT32, &state);
    return portal_notify_send(msg);
}

int64_t blooddrive_portal_remote_button(int64_t button, int64_t pressed) {
    if (bd_session[0] == '\0') {
        portal_set_error("no portal session live");
        return -1;
    }
    DBusMessageIter tail;
    DBusMessage *msg = portal_notify_begin("NotifyPointerButton", &tail);
    if (msg == NULL) return -1;
    // (o a{sv} i u): the evdev button code is an int32, the state uint32.
    int32_t btn = (int32_t)button;
    uint32_t state = pressed ? 1u : 0u;
    dbus_message_iter_append_basic(&tail, DBUS_TYPE_INT32, &btn);
    dbus_message_iter_append_basic(&tail, DBUS_TYPE_UINT32, &state);
    return portal_notify_send(msg);
}

static int64_t portal_remote_motion(uint32_t node, double x, double y) {
    if (bd_session[0] == '\0') {
        portal_set_error("no portal session live");
        return -1;
    }
    DBusMessageIter tail;
    DBusMessage *msg = portal_notify_begin("NotifyPointerMotionAbsolute", &tail);
    if (msg == NULL) return -1;
    // (o a{sv} u d d): the stream's node id, then x/y in the stream's
    // LOGICAL pixels (not 0..1 normalized).
    dbus_message_iter_append_basic(&tail, DBUS_TYPE_UINT32, &node);
    dbus_message_iter_append_basic(&tail, DBUS_TYPE_DOUBLE, &x);
    dbus_message_iter_append_basic(&tail, DBUS_TYPE_DOUBLE, &y);
    return portal_notify_send(msg);
}

int64_t blooddrive_portal_remote_motion(double x, double y) {
    return portal_remote_motion(bd_stream_node[0], x, y);
}

// Select the shared stream under a desktop-grid point. Portal positions and
// sizes use the same logical desktop grid as the Wayland backend; clamp at
// the stream edge for points in the small gaps between monitors.
int64_t blooddrive_portal_remote_motion_desktop(double x, double y) {
    if (bd_session[0] == '\0' || bd_stream_count == 0) {
        portal_set_error("no portal session live");
        return -1;
    }
    int selected = 0;
    for (int i = 0; i < bd_stream_count; i++) {
        if (x >= bd_stream_x[i] && x < bd_stream_x[i] + (double)bd_stream_w[i] &&
            y >= bd_stream_y[i] && y < bd_stream_y[i] + (double)bd_stream_h[i]) {
            selected = i;
            break;
        }
    }
    double lx = x - bd_stream_x[selected];
    double ly = y - bd_stream_y[selected];
    if (lx < 0) lx = 0;
    if (ly < 0) ly = 0;
    if (lx > bd_stream_w[selected]) lx = bd_stream_w[selected];
    if (ly > bd_stream_h[selected]) ly = bd_stream_h[selected];
    return portal_remote_motion(bd_stream_node[selected], lx, ly);
}

int64_t blooddrive_portal_remote_wheel(int64_t delta) {
    if (bd_session[0] == '\0') {
        portal_set_error("no portal session live");
        return -1;
    }
    DBusMessageIter tail;
    DBusMessage *msg = portal_notify_begin("NotifyPointerAxisDiscrete", &tail);
    if (msg == NULL) return -1;
    // (o a{sv} u i): axis 0 (vertical), discrete delta.
    uint32_t axis = 0;
    int32_t d = (int32_t)delta;
    dbus_message_iter_append_basic(&tail, DBUS_TYPE_UINT32, &axis);
    dbus_message_iter_append_basic(&tail, DBUS_TYPE_INT32, &d);
    return portal_notify_send(msg);
}

int64_t blooddrive_portal_remote_close(void) {
    int had_state = bd_session[0] != '\0' || bd_stream_count > 0 || bd_pw_fd >= 0;
    if (!had_state) return 0;
    DBusConnection *conn = portal_open();
    if (conn == NULL) {
        // A dead bus cannot Close the remote object, but local state must not
        // survive into the next authorization attempt.
        portal_clear_session();
        return -1;
    }
    // portal_retire_session sends Close, drops the streams and PipeWire fd,
    // and deliberately keeps the restore token for the next session.
    portal_retire_session();
    return 0;
}

// Process-exit cleanup is required: GNOME inhibits new remote-desktop sessions
// while earlier sessions are still live. Close the portal session first, then
// release the private bus connection and authorized PipeWire fd.
static void portal_cleanup(void) {
    if (bd_session[0] != '\0' || bd_stream_count > 0 || bd_pw_fd >= 0) {
        (void)blooddrive_portal_remote_close();
    }
    if (bd_conn != NULL) {
        dbus_connection_close(bd_conn);
        dbus_connection_unref(bd_conn);
        bd_conn = NULL;
    }
    portal_retire_session();
}

// Capability probe. Bits: 1 ScreenCast interface, 2 RemoteDesktop interface,
// 4 combined session live, 8 session unavailable/inhibited. The combined
// session is ensured so a successful probe also covers consent/restore; a
// locked GNOME session returns bit 8 instead of advertising usable capture.
int64_t blooddrive_portal_capabilities(void) {
    int64_t caps = 0;
    if (bd_session[0] != '\0') caps |= 4;
    DBusConnection *conn = portal_open();
    if (conn == NULL) return -1;
    const char *interfaces[2] = { BD_PORTAL_CAST, BD_PORTAL_REMOTE };
    const char *properties[2] = { "AvailableSourceTypes", "AvailableDeviceTypes" };
    for (int i = 0; i < 2; i++) {
        DBusMessage *msg = dbus_message_new_method_call(BD_PORTAL_SERVICE, BD_PORTAL_ROOT,
                                                         "org.freedesktop.DBus.Properties", "Get");
        if (msg == NULL) return -1;
        DBusMessageIter iter;
        dbus_message_iter_init_append(msg, &iter);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &interfaces[i]);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &properties[i]);
        DBusError err;
        dbus_error_init(&err);
        DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, 3000, &err);
        dbus_message_unref(msg);
        if (reply == NULL) {
            dbus_error_free(&err);
            continue;
        }
        DBusMessageIter outer, variant;
        if (dbus_message_iter_init(reply, &outer) &&
            dbus_message_iter_get_arg_type(&outer) == DBUS_TYPE_VARIANT) {
            dbus_message_iter_recurse(&outer, &variant);
            if (dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_UINT32) {
                uint32_t value = 0;
                dbus_message_iter_get_basic(&variant, &value);
                if (i == 0 && (value & 1u)) caps |= 1;
                if (i == 1 && (value & 3u)) caps |= 2;
            }
        }
        dbus_message_unref(reply);
    }
    if (portal_ensure_session(conn) == 0) caps |= 7;
    else caps |= 8;
    return caps;
}

// --- Restore-token handoff ------------------------------------------------
// The shim caches the token in memory only; the Blood side owns the durable
// user-only file (load at startup, replace after each Start).

// Seeds the cached restore token from the Blood side. NUL-terminated copy,
// truncated to the buffer. Returns 0.
int64_t blooddrive_portal_set_restore_token(const char *src, int64_t len) {
    if (src == NULL || len <= 0) {
        bd_restore_token[0] = '\0';
        return 0;
    }
    size_t n = (size_t)len;
    if (n > sizeof(bd_restore_token) - 1) n = sizeof(bd_restore_token) - 1;
    memcpy(bd_restore_token, src, n);
    bd_restore_token[n] = '\0';
    return 0;
}

// Copies the cached restore token (the last Start's, or the seeded one) into
// dst, NUL-terminated. Returns bytes written; 0 when no token is cached.
int64_t blooddrive_portal_restore_token(char *dst, int64_t cap) {
    if (dst == NULL || cap <= 0) return 0;
    snprintf(dst, (size_t)cap, "%s", bd_restore_token);
    return (int64_t)strlen(dst);
}
