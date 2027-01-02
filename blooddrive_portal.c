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
//         RemoteDesktop.Start(session, "<x11:root-or-empty>", {handle_token})
//         ScreenCast.OpenPipeWireRemote(session, {})  // materializes nodes
//       Writes the primary stream plus every authorized "stream=node:x:y:w:h"
//       record and the actual canvas origin/size. Returns bytes written;
//       negative on error. The portal shows its consent dialog.
//   blooddrive_portal_capture(dst, cap, width, height)
//       Consumes one frame per shared monitor through gst-launch-1.0
//       (pipewiresrc fd=0 target-object=<pipewire-serial> ! videorate !
//       videoconvert ! videoscale ! video/x-raw,format=RGBA,width=<w>,height=<h>
//       ! fdsink fd=1).  Full-canvas captures start the one-shot pipelines
//       concurrently, each with its own authorized PipeWire remote, then
//       composes them onto the width x height canvas at each stream's
//       position. Returns bytes written (width*height*4) or negative.
//   blooddrive_portal_capture_canvas(dst, cap, width, height)
//       Full-canvas variant for an already-zeroed destination; avoids the
//       duplicate native memset used by blooddrive_portal_capture.
//   blooddrive_portal_stream_info(dst, cap)
//       The complete cached stream/canvas descriptor; negative when no session
//       is live or its geometry is malformed.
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
//     SelectDevices (upstream token.rs), with persist_mode=2. Response 2 is a
//     denial/cancellation and never retries; only an explicitly identified
//     stale-token error retries once without the token.
//   * All shared monitors are handled: SelectSources multiple=true, every
//     stream parsed (node/position/size), composed onto one canvas.
//   * One persistent session-bus connection: portal sessions are tied to
//     the connection that created them (verified live).  PipeWire remotes are
//     retained separately per monitor for concurrent one-shot acquisition;
//     independent children never share a PipeWire socket.
//   * Method results arrive as org.freedesktop.portal.Request::Response
//     signals ((ua{sv}): 0 accepted, 1 cancelled, anything else denied) on
//     the returned request object path.

#define _GNU_SOURCE

#include <dbus/dbus.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <emmintrin.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>
#include <errno.h>

#define BD_PORTAL_SERVICE "org.freedesktop.portal.Desktop"
#define BD_PORTAL_ROOT "/org/freedesktop/portal/desktop"
#define BD_PORTAL_CAST "org.freedesktop.portal.ScreenCast"
#define BD_PORTAL_REMOTE "org.freedesktop.portal.RemoteDesktop"
#define BD_PORTAL_REQUEST "org.freedesktop.portal.Request"
#define BD_PORTAL_SESSION "org.freedesktop.portal.Session"
#define BD_PORTAL_CALL_MS 60000 /* the consent dialog may take a while */
#define BD_PORTAL_METHOD_MS 5000 /* method replies are immediate; consent is not */
#define BD_PORTAL_FRAME_MS 8000 /* first PipeWire frame after Start */
#define BD_MAX_STREAMS 8

// --- Per-call stage timing (BLOODDRIVE_TIMING=1) ----------------------------
// The gate validation harness enables this and captures each phase's stderr
// as evidence; when unset the overhead is one cached getenv per call. Lines
// look like "[timing] <stage> ms=<milliseconds>".

static int bd_timing_enabled(void) {
    static int cached = -1;
    if (cached < 0) {
        const char *v = getenv("BLOODDRIVE_TIMING");
        cached = (v != NULL && v[0] != '\0' && strcmp(v, "0") != 0) ? 1 : 0;
    }
    return cached;
}

static double bd_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static void bd_timing_done(const char *stage, double started) {
    fprintf(stderr, "[timing] %s ms=%.3f\n", stage, bd_now_ms() - started);
    fflush(stderr);
}

// --- Cached portal state (one combined session: capture + input) ----------

static char bd_portal_error[256] = "";
static DBusConnection *bd_conn = NULL;      /* persistent session-bus connection */
static char bd_session[256] = "";           /* combined session object path */
static char bd_restore_token[128] = "";     /* reused across sessions */
/* Every failed authorization handshake is latched until the owner explicitly
 * closes the session.  This includes malformed Start responses, PipeWire
 * remote failures, transport errors and user denial/cancellation. */
static int bd_denied = 0;
static int bd_restore_token_seeded = 0;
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
static void bd_persistent_stop_all(void);
static void bd_persistent_stop_one(int index);
static void bd_reap_child(pid_t pid);
static void bd_persistent_mark_scope(void);
static void portal_png_buffers_release(void);
static int bd_persistent_ensure(DBusConnection *conn, const int *indices, int count);
static int64_t bd_persistent_copy(int index, uint8_t *dst, int64_t cap);
int64_t blooddrive_portal_remote_close(void);
/* Authorized PipeWire connection returned by OpenPipeWireRemote.  The
 * descriptor must remain open in the parent and be inherited by gst. */
static int bd_pw_fd = -1;
/* Additional monitors get their own OpenPipeWireRemote connection.  Each
 * concurrent acquisition child inherits only its own connection as stdin;
 * no PipeWire socket is shared between independent children. */
static int bd_pw_extra_fd[BD_MAX_STREAMS];
static int bd_pw_extra_initialized = 0;
static int bd_pw_remote_settle = 0;

// Blood's scaled-output path requests one logical monitor region at a time.
// Cache a concurrent one-shot batch only while consecutive calls follow the
// portal's logical monitor order.  This avoids both shared-fd children and
// stale frames for unrelated region requests.
static uint8_t *bd_region_cache_frames[BD_MAX_STREAMS];
static size_t bd_region_cache_needs[BD_MAX_STREAMS];
static int64_t bd_region_cache_got[BD_MAX_STREAMS];
static uint32_t bd_region_cache_mask = 0;
static int bd_region_cache_order[BD_MAX_STREAMS];
static int bd_region_cache_next = 0;
static int bd_region_cache_count = 0;
static int bd_region_batch_enabled = 0;

static void portal_region_cache_clear(void) {
    for (int i = 0; i < BD_MAX_STREAMS; i++) {
        free(bd_region_cache_frames[i]);
        bd_region_cache_frames[i] = NULL;
        bd_region_cache_needs[i] = 0;
        bd_region_cache_got[i] = 0;
    }
    bd_region_cache_mask = 0;
    bd_region_cache_next = 0;
    bd_region_cache_count = 0;
}

// The Blood owner opens a scope only for the intersecting monitor set
// of one observation. A scope boundary always drops leftover pixels.
int64_t blooddrive_portal_batch_scope(int64_t regions) {
    portal_region_cache_clear();
    bd_persistent_mark_scope();
    bd_region_batch_enabled = regions > 1;
    return 0;
}

static void portal_pw_extras_reset(void) {
    if (bd_pw_extra_initialized) {
        for (int i = 1; i < BD_MAX_STREAMS; i++) {
            if (bd_pw_extra_fd[i] >= 0) close(bd_pw_extra_fd[i]);
        }
    }
    for (int i = 0; i < BD_MAX_STREAMS; i++) bd_pw_extra_fd[i] = -1;
    bd_pw_extra_initialized = 1;
}

static int portal_pw_fd_for_stream(int index) {
    if (index == 0) return bd_pw_fd;
    if (!bd_pw_extra_initialized || index < 0 || index >= bd_stream_count) return -1;
    return bd_pw_extra_fd[index];
}

static void portal_set_error(const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    snprintf(bd_portal_error, sizeof(bd_portal_error), "%s", buf);
}

// Reusable per-stream scratch frames for the composition path.  Warm captures
// would otherwise malloc several megabytes per stream per call; keeping the
// buffers resident avoids the repeated mmap/page-fault cost.  Only the
// single-threaded capture path touches them, and portal_clear_session releases
// them when the grant goes idle.
static uint8_t *bd_capture_frames[BD_MAX_STREAMS];
static size_t bd_capture_frame_needs[BD_MAX_STREAMS];

static void portal_capture_buffers_release(void) {
    for (int i = 0; i < BD_MAX_STREAMS; i++) {
        free(bd_capture_frames[i]);
        bd_capture_frames[i] = NULL;
        bd_capture_frame_needs[i] = 0;
    }
}

static uint8_t *portal_capture_frame_buffer(int index, size_t need) {
    if (bd_capture_frames[index] != NULL && bd_capture_frame_needs[index] >= need) {
        return bd_capture_frames[index];
    }
    free(bd_capture_frames[index]);
    bd_capture_frames[index] = (uint8_t *)malloc(need);
    if (bd_capture_frames[index] == NULL) {
        bd_capture_frame_needs[index] = 0;
        portal_set_error("out of memory for the stream frame");
        return NULL;
    }
    bd_capture_frame_needs[index] = need;
    return bd_capture_frames[index];
}

// Drop the local grant without attempting D-Bus.  This is also required when
// the session bus has disappeared: the next authorization must not inherit a
// stale stream list or authorized PipeWire descriptor.
static void portal_clear_session(void) {
    bd_persistent_stop_all();
    blooddrive_portal_batch_scope(0);
    portal_capture_buffers_release();
    bd_session[0] = '\0';
    bd_stream_count = 0;
    if (bd_pw_extra_initialized) {
        for (int i = 1; i < BD_MAX_STREAMS; i++) {
            if (bd_pw_extra_fd[i] >= 0) close(bd_pw_extra_fd[i]);
        }
    }
    bd_pw_extra_initialized = 0;
    bd_pw_remote_settle = 0;
    for (int i = 0; i < BD_MAX_STREAMS; i++) bd_pw_extra_fd[i] = -1;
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
        if (bd_session[0] != '\0') bd_denied = 1;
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

// The daemon's control latch is also the cancellation channel while a portal
// request is blocked.  Stop/Emergency Stop writes it before waiting for IPC,
// so a consent dialog cannot leave the resident loop unresponsive.
static int portal_stop_requested(void) {
    const char *path = getenv("BLOODDRIVE_PORTAL_CANCEL_FILE");
    if (path == NULL || path[0] == '\0') return 0;
    FILE *file = fopen(path, "rb");
    if (file == NULL) return 0;
    char command[16] = {0};
    size_t count = fread(command, 1, sizeof(command) - 1, file);
    fclose(file);
    return count >= 4 && memcmp(command, "stop", 4) == 0;
}

static void portal_abort_wait(DBusConnection *conn, PortalWait *w, DBusPendingCall *pending) {
    if (pending != NULL) dbus_pending_call_unref(pending);
    dbus_connection_remove_filter(conn, portal_filter, w);
    if (w->reply != NULL) {
        dbus_message_unref(w->reply);
        w->reply = NULL;
    }
}

static int portal_stale_token_response(DBusMessage *msg);

// A stale restore token is a specific, retryable error.  In particular, a
// normal response 2 is a user denial/cancellation and must never cause a
// second automatic consent prompt.
static int portal_stale_token_text(const char *text) {
    if (text == NULL) return 0;
    if (strcasestr(text, "restore token") == NULL &&
        strcasestr(text, "restore_token") == NULL) return 0;
    return strcasestr(text, "stale") != NULL ||
           strcasestr(text, "invalid") != NULL ||
           strcasestr(text, "expired") != NULL;
}

static int portal_stale_token_error(DBusMessage *msg) {
    if (msg == NULL || dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_ERROR) return 0;
    const char *name = dbus_message_get_error_name(msg);
    if (name != NULL && strstr(name, "RestoreToken") != NULL &&
        (strstr(name, "Invalid") != NULL || strstr(name, "Stale") != NULL ||
         strstr(name, "Expired") != NULL)) return 1;
    DBusMessageIter iter;
    if (!dbus_message_iter_init(msg, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING) return 0;
    const char *text = NULL;
    dbus_message_iter_get_basic(&iter, &text);
    return portal_stale_token_text(text);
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
    if (portal_stop_requested()) {
        portal_abort_wait(conn, &w, NULL);
        portal_set_error("portal authorization cancelled by session stop");
        return -1;
    }
    DBusPendingCall *pending = NULL;
    if (!dbus_connection_send_with_reply(conn, msg, &pending, BD_PORTAL_CALL_MS) || pending == NULL) {
        portal_abort_wait(conn, &w, pending);
        portal_set_error("portal method could not be sent");
        return -1;
    }
    time_t method_deadline = time(NULL) + (BD_PORTAL_METHOD_MS / 1000);
    DBusMessage *reply = NULL;
    while (reply == NULL) {
        if (portal_stop_requested()) {
            portal_abort_wait(conn, &w, pending);
            portal_set_error("portal authorization cancelled by session stop");
            return -1;
        }
        if (time(NULL) > method_deadline) {
            portal_abort_wait(conn, &w, pending);
            portal_set_error("portal method response timed out");
            return -1;
        }
        if (!dbus_connection_read_write_dispatch(conn, 200)) {
            portal_abort_wait(conn, &w, pending);
            portal_set_error("portal disconnected while waiting for the method reply");
            return -1;
        }
        if (dbus_pending_call_get_completed(pending)) {
            reply = dbus_pending_call_steal_reply(pending);
            if (reply == NULL) {
                portal_abort_wait(conn, &w, pending);
                portal_set_error("portal method returned no reply");
                return -1;
            }
        }
    }
    dbus_pending_call_unref(pending);
    char request_path[256];
    DBusMessageIter iter;
    int stale_token = portal_stale_token_error(reply);
    if (stale_token || !dbus_message_iter_init(reply, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_OBJECT_PATH) {
        dbus_message_unref(reply);
        dbus_connection_remove_filter(conn, portal_filter, &w);
        if (w.reply != NULL) dbus_message_unref(w.reply);
        if (stale_token) {
            portal_set_error("portal restore token is stale");
            return 3;
        }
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
        if (portal_stop_requested()) {
            dbus_connection_remove_filter(conn, portal_filter, &w);
            if (w.reply != NULL) dbus_message_unref(w.reply);
            portal_set_error("portal authorization cancelled by session stop");
            return -1;
        }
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
        int stale_token = code == 2 && portal_stale_token_response(resp);
        dbus_message_unref(resp);
        if (code == 1) {
            portal_set_error("portal request cancelled by the user");
            return 1;
        }
        if (stale_token) {
            portal_set_error("portal restore token is stale");
            return 3;
        }
        portal_set_error("portal %s denied (response %d)", dbus_message_get_member(msg), code);
        return 2;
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

// GNOME 50 warns when the empty parent-window string is passed to Start.
// Prefer a real X11 root handle when XWayland is available; this is only a
// window-handle lookup, not a capture or a permission request.  Keep X11
// dynamic so the portal shim retains its existing link interface.
typedef struct _XDisplay BdXDisplay;
typedef unsigned long BdXWindow;
static void portal_parent_window(char *dst, size_t cap) {
    if (dst == NULL || cap == 0) return;
    dst[0] = '\0';
    const char *override = getenv("BLOODDRIVE_PORTAL_PARENT_WINDOW");
    if (override != NULL && override[0] != '\0') {
        snprintf(dst, cap, "%s", override);
        return;
    }
    void *x11 = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
    if (x11 == NULL) return;
    BdXDisplay *(*open_display)(const char *) = NULL;
    BdXWindow (*default_root)(BdXDisplay *) = NULL;
    int (*close_display)(BdXDisplay *) = NULL;
    *(void **)(&open_display) = dlsym(x11, "XOpenDisplay");
    *(void **)(&default_root) = dlsym(x11, "XDefaultRootWindow");
    *(void **)(&close_display) = dlsym(x11, "XCloseDisplay");
    if (open_display != NULL && default_root != NULL && close_display != NULL) {
        BdXDisplay *display = open_display(NULL);
        if (display != NULL) {
            snprintf(dst, cap, "x11:%lx", default_root(display));
            (void)close_display(display);
        }
    }
    dlclose(x11);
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

// Some portals report an invalid restore token in the response results rather
// than as a D-Bus method error.  Accept only an explicit restore-token error;
// an ordinary denied response with an empty results dictionary remains a
// denial and is never retried automatically.
static int portal_stale_token_response(DBusMessage *msg) {
    if (msg == NULL || dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_SIGNAL) return 0;
    DBusMessageIter iter;
    if (!dbus_message_iter_init(msg, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_UINT32) return 0;
    if (!dbus_message_iter_next(&iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) return 0;
    DBusMessageIter dict;
    dbus_message_iter_recurse(&iter, &dict);
    while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter entry;
        dbus_message_iter_recurse(&dict, &entry);
        if (dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_STRING) {
            const char *key = NULL;
            dbus_message_iter_get_basic(&entry, &key);
            if (key != NULL && dbus_message_iter_next(&entry) &&
                dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_VARIANT) {
                DBusMessageIter variant;
                dbus_message_iter_recurse(&entry, &variant);
                if (dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_STRING) {
                    const char *value = NULL;
                    dbus_message_iter_get_basic(&variant, &value);
                    if (portal_stale_token_text(value)) return 1;
                }
            }
        }
        dbus_message_iter_next(&dict);
    }
    return 0;
}

// Opens and retains one authorized PipeWire connection.  The caller owns the
// returned descriptor; libdbus owns the descriptor attached to the reply.
static int portal_open_pipewire_remote(DBusConnection *conn) {
    DBusMessage *msg = dbus_message_new_method_call(BD_PORTAL_SERVICE, BD_PORTAL_ROOT,
                                                      BD_PORTAL_CAST, "OpenPipeWireRemote");
    if (msg == NULL) {
        portal_set_error("out of memory");
        return -1;
    }
    DBusMessageIter iter;
    dbus_message_iter_init_append(msg, &iter);
    const char *spath = bd_session;
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH, &spath);
    DBusMessageIter dict;
    portal_open_dict(&iter, &dict);
    dbus_message_iter_close_container(&iter, &dict);
    DBusError err;
    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, BD_PORTAL_CALL_MS, &err);
    dbus_message_unref(msg);
    if (reply == NULL) {
        portal_set_error("OpenPipeWireRemote failed (%s)", err.message ? err.message : "unknown");
        dbus_error_free(&err);
        return -1;
    }
    DBusMessageIter remote;
    int remote_fd = -1;
    if (dbus_message_iter_init(reply, &remote) &&
        dbus_message_iter_get_arg_type(&remote) == DBUS_TYPE_UNIX_FD) {
        dbus_message_iter_get_basic(&remote, &remote_fd);
    }
    int retained_fd = -1;
    if (remote_fd >= 0) {
        // Duplicate while the reply is alive, then mark the retained fd
        // close-on-exec; each acquisition child dup2()s its own fd to stdin.
        retained_fd = dup(remote_fd);
        if (retained_fd >= 0) {
            int flags = fcntl(retained_fd, F_GETFD);
            if (flags < 0 || fcntl(retained_fd, F_SETFD, flags | FD_CLOEXEC) < 0) {
                close(retained_fd);
                retained_fd = -1;
            }
        }
    }
    dbus_message_unref(reply);
    if (remote_fd < 0) {
        portal_set_error("OpenPipeWireRemote returned no PipeWire fd");
        return -1;
    }
    if (retained_fd < 0) {
        portal_set_error("cannot retain PipeWire fd (%s)", strerror(errno));
        return -1;
    }
    return retained_fd;
}

// --- The combined session (upstream authorize()) ---------------------------

static int portal_select_devices_retry(int rc, int attempt) {
    return rc == 3 && attempt == 0 && bd_restore_token[0] != '\0';
}

// Reads exactly one (ii) struct out of a variant iterator.  Portal stream
// positions and sizes are mandatory; silently defaulting either one can make
// a partial authorization look like a valid monitor layout.
static int portal_variant_pair(DBusMessageIter *variant, int32_t *out_a, int32_t *out_b) {
    if (variant == NULL || dbus_message_iter_get_arg_type(variant) != DBUS_TYPE_STRUCT) return -1;
    DBusMessageIter pair;
    dbus_message_iter_recurse(variant, &pair);
    if (dbus_message_iter_get_arg_type(&pair) != DBUS_TYPE_INT32) return -1;
    dbus_message_iter_get_basic(&pair, out_a);
    if (!dbus_message_iter_next(&pair) ||
        dbus_message_iter_get_arg_type(&pair) != DBUS_TYPE_INT32) return -1;
    dbus_message_iter_get_basic(&pair, out_b);
    if (dbus_message_iter_next(&pair)) return -1;
    return 0;
}

// Parse and validate the complete Start stream array before publishing any of
// it.  Unknown stream properties are allowed for forward compatibility, but
// node, position, size, their D-Bus types, duplicates and array bounds are
// strict.  In particular, missing middle streams and malformed (ii) records
// fail the handshake instead of being replaced by fabricated geometry.
static int portal_parse_start_streams(DBusMessage *resp) {
    uint32_t nodes[BD_MAX_STREAMS];
    int32_t xs[BD_MAX_STREAMS], ys[BD_MAX_STREAMS];
    uint32_t widths[BD_MAX_STREAMS], heights[BD_MAX_STREAMS];
    uint64_t serials[BD_MAX_STREAMS];
    int count = 0;
    int have_streams = 0;
    DBusMessageIter iter;
    if (resp == NULL || !dbus_message_iter_init(resp, &iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_UINT32) return -1;
    if (!dbus_message_iter_next(&iter) ||
        dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) return -1;
    DBusMessageIter dict;
    dbus_message_iter_recurse(&iter, &dict);
    while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter entry;
        dbus_message_iter_recurse(&dict, &entry);
        if (dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_STRING) return -1;
        const char *key = NULL;
        dbus_message_iter_get_basic(&entry, &key);
        if (key == NULL || !dbus_message_iter_next(&entry) ||
            dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_VARIANT) return -1;
        DBusMessageIter variant;
        dbus_message_iter_recurse(&entry, &variant);
        if (strcmp(key, "streams") == 0) {
            if (have_streams || dbus_message_iter_get_arg_type(&variant) != DBUS_TYPE_ARRAY) return -1;
            have_streams = 1;
            DBusMessageIter arr;
            dbus_message_iter_recurse(&variant, &arr);
            for (;;) {
                int arr_type = dbus_message_iter_get_arg_type(&arr);
                if (arr_type == DBUS_TYPE_INVALID) break;
                if (arr_type != DBUS_TYPE_STRUCT || count >= BD_MAX_STREAMS) return -1;
                DBusMessageIter stream;
                dbus_message_iter_recurse(&arr, &stream);
                if (dbus_message_iter_get_arg_type(&stream) != DBUS_TYPE_UINT32) return -1;
                uint32_t node = 0;
                dbus_message_iter_get_basic(&stream, &node);
                if (node == 0 || !dbus_message_iter_next(&stream) ||
                    dbus_message_iter_get_arg_type(&stream) != DBUS_TYPE_ARRAY) return -1;
                for (int old = 0; old < count; old++) {
                    if (nodes[old] == node) return -1;
                }
                int have_position = 0, have_size = 0;
                int32_t sx = 0, sy = 0, sw = 0, sh = 0;
                uint64_t serial = 0;
                DBusMessageIter props;
                dbus_message_iter_recurse(&stream, &props);
                while (dbus_message_iter_get_arg_type(&props) == DBUS_TYPE_DICT_ENTRY) {
                    DBusMessageIter pentry;
                    dbus_message_iter_recurse(&props, &pentry);
                    if (dbus_message_iter_get_arg_type(&pentry) != DBUS_TYPE_STRING) return -1;
                    const char *pkey = NULL;
                    dbus_message_iter_get_basic(&pentry, &pkey);
                    if (pkey == NULL || !dbus_message_iter_next(&pentry) ||
                        dbus_message_iter_get_arg_type(&pentry) != DBUS_TYPE_VARIANT) return -1;
                    DBusMessageIter pvariant;
                    dbus_message_iter_recurse(&pentry, &pvariant);
                    if (strcmp(pkey, "position") == 0) {
                        if (have_position || portal_variant_pair(&pvariant, &sx, &sy) != 0) return -1;
                        have_position = 1;
                    } else if (strcmp(pkey, "size") == 0) {
                        if (have_size || portal_variant_pair(&pvariant, &sw, &sh) != 0) return -1;
                        have_size = 1;
                    } else if (strcmp(pkey, "pipewire-serial") == 0) {
                        if (dbus_message_iter_get_arg_type(&pvariant) != DBUS_TYPE_UINT64) return -1;
                        dbus_message_iter_get_basic(&pvariant, &serial);
                    }
                    dbus_message_iter_next(&props);
                }
                if (dbus_message_iter_get_arg_type(&props) != DBUS_TYPE_INVALID ||
                    dbus_message_iter_next(&stream) ||
                    !have_position || !have_size || sw <= 0 || sh <= 0) return -1;
                nodes[count] = node;
                xs[count] = sx;
                ys[count] = sy;
                widths[count] = (uint32_t)sw;
                heights[count] = (uint32_t)sh;
                serials[count] = serial;
                count++;
                dbus_message_iter_next(&arr);
            }
        }
        dbus_message_iter_next(&dict);
    }
    if (dbus_message_iter_get_arg_type(&dict) != DBUS_TYPE_INVALID ||
        !have_streams || count == 0) return -1;
    for (int i = 0; i < count; i++) {
        bd_stream_node[i] = nodes[i];
        bd_stream_x[i] = xs[i];
        bd_stream_y[i] = ys[i];
        bd_stream_w[i] = widths[i];
        bd_stream_h[i] = heights[i];
        bd_stream_serial[i] = serials[i];
    }
    bd_stream_count = count;
    return 0;
}

// The combined handshake: RemoteDesktop CreateSession -> SelectDevices ->
// ScreenCast SelectSources (same session) -> RemoteDesktop Start ->
// OpenPipeWireRemote. Caches session + streams + restore token.
static int portal_ensure_session_inner(DBusConnection *conn) {
    // The latch takes precedence even if a transport failure left a stale
    // cached session behind.  Only the explicit close clears it.
    if (bd_denied) {
        portal_set_error("portal authorization or handshake failed; explicit retry required");
        return 2;
    }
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
        // Response 2 is a denial/cancellation, never a stale-token retry.
        // Only the explicit stale-token result (3) may retry, and only when a
        // token was actually supplied on this attempt.
        if (!portal_select_devices_retry(rc, attempt)) return rc;
        bd_restore_token[0] = '\0';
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
    char parent_window[64];
    portal_parent_window(parent_window, sizeof(parent_window));
    const char *parent = parent_window;
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &parent);
    portal_open_dict(&iter, &dict);
    portal_dict_string(&dict, "handle_token", h_start);
    dbus_message_iter_close_container(&iter, &dict);
    resp = NULL;
    rc = portal_request(conn, msg, h_start, &resp);
    dbus_message_unref(msg);
    if (rc != 0) return rc;

    // 5. Parse the Start results: devices, streams (all shared monitors),
    //    restore_token (cached for the next SelectSources).
    if (resp != NULL) {
        const char *token = NULL;
        uint32_t dummy = 0;
        if (portal_results_property(resp, "restore_token", &token, &dummy) && token != NULL && token[0] != '\0') {
            snprintf(bd_restore_token, sizeof(bd_restore_token), "%s", token);
        }
    }
    if (portal_parse_start_streams(resp) != 0) {
        portal_set_error("portal Start returned malformed or missing stream records");
        if (resp != NULL) dbus_message_unref(resp);
        return -1;
    }
    if (resp != NULL) dbus_message_unref(resp);
    portal_pw_extras_reset();
    snprintf(bd_session, sizeof(bd_session), "%s", session_path);

    // 6. OpenPipeWireRemote materializes the streams' PipeWire nodes.  Keep
    //    the primary connection for the proven one-shot path; additional
    //    connections are opened lazily only when a multi-monitor capture needs
    //    them.  Every child receives a distinct authorized descriptor.
    int retained_fd = portal_open_pipewire_remote(conn);
    if (retained_fd < 0) return -1;
    if (bd_pw_fd >= 0) close(bd_pw_fd);
    bd_pw_fd = retained_fd;
    return 0;
}

static int portal_ensure_session_finish(int rc) {
    if (rc == 0) {
        bd_denied = 0;
    } else {
        // Malformed Start data, missing streams, PipeWire failures and bus
        // transport errors all require the same explicit close/retry boundary
        // as a user denial.
        bd_denied = 1;
        portal_retire_session();
    }
    return rc;
}

static int portal_ensure_session(DBusConnection *conn) {
    if (conn == NULL) {
        portal_set_error("no session bus for portal handshake");
        return portal_ensure_session_finish(-1);
    }
    return portal_ensure_session_finish(portal_ensure_session_inner(conn));
}

static int portal_ensure_stream_remote(DBusConnection *conn, int index) {
    if (index < 0 || index >= bd_stream_count) {
        portal_set_error("invalid portal stream index");
        return -1;
    }
    if (portal_pw_fd_for_stream(index) >= 0) return 0;
    int fd = portal_open_pipewire_remote(conn);
    if (fd < 0) return -1;
    bd_pw_remote_settle = 1;
    if (index == 0) {
        if (bd_pw_fd >= 0) close(bd_pw_fd);
        bd_pw_fd = fd;
    } else {
        if (!bd_pw_extra_initialized) portal_pw_extras_reset();
        if (bd_pw_extra_fd[index] >= 0) close(bd_pw_extra_fd[index]);
        bd_pw_extra_fd[index] = fd;
    }
    return 0;
}

static void portal_pw_wait_settle(void) {
    // A newly opened remote can still be discovering its PipeWire nodes when
    // OpenPipeWireRemote's D-Bus reply arrives. Warm remotes need no delay.
    if (bd_pw_remote_settle) {
        usleep(50000);
        bd_pw_remote_settle = 0;
    }
}

// The composed canvas over all shared streams (union of their rectangles).
// All extent arithmetic is 64-bit: int32 positions plus positive sizes can
// exceed int32 even though each individual portal record is valid.
static int portal_canvas(uint32_t *out_w, uint32_t *out_h, int64_t *out_min_x, int64_t *out_min_y) {
    if (out_w == NULL || out_h == NULL || out_min_x == NULL || out_min_y == NULL ||
        bd_stream_count <= 0 || bd_stream_count > BD_MAX_STREAMS) return -1;
    int64_t min_x = bd_stream_x[0], min_y = bd_stream_y[0];
    int64_t max_x = min_x + (int64_t)bd_stream_w[0];
    int64_t max_y = min_y + (int64_t)bd_stream_h[0];
    for (int i = 0; i < bd_stream_count; i++) {
        if (bd_stream_w[i] == 0 || bd_stream_h[i] == 0 ||
            bd_stream_w[i] > INT32_MAX || bd_stream_h[i] > INT32_MAX) return -1;
        int64_t x = bd_stream_x[i], y = bd_stream_y[i];
        int64_t right = x + (int64_t)bd_stream_w[i];
        int64_t bottom = y + (int64_t)bd_stream_h[i];
        if (x < min_x) min_x = x;
        if (y < min_y) min_y = y;
        if (right > max_x) max_x = right;
        if (bottom > max_y) max_y = bottom;
    }
    int64_t width = max_x - min_x, height = max_y - min_y;
    if (width <= 0 || height <= 0 || width > UINT32_MAX || height > UINT32_MAX) return -1;
    *out_min_x = min_x;
    *out_min_y = min_y;
    *out_w = (uint32_t)width;
    *out_h = (uint32_t)height;
    return 0;
}

static int portal_descriptor_append(char *dst, size_t cap, size_t *used, const char *fmt, ...) {
    if (*used >= cap) return -1;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(dst + *used, cap - *used, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - *used) return -1;
    *used += (size_t)n;
    return 0;
}

// The descriptor carries both the primary stream and every authorized stream
// rectangle.  Blood uses the records to match native logical outputs exactly;
// canvas_x/canvas_y are the actual union origin, not an inferred (0, 0).
static int64_t portal_write_descriptor(char *dst, int64_t cap) {
    if (dst == NULL || cap <= 0 || (uint64_t)cap > (uint64_t)SIZE_MAX) return -1;
    size_t capacity = (size_t)cap;
    uint32_t cw = 0, ch = 0;
    int64_t min_x = 0, min_y = 0;
    if (portal_canvas(&cw, &ch, &min_x, &min_y) != 0) {
        portal_set_error("portal canvas geometry overflow or invalid stream");
        return -1;
    }
    size_t used = 0;
    dst[0] = '\0';
    if (portal_descriptor_append(dst, capacity, &used,
            "node=%u serial=%llu width=%u height=%u canvas_w=%u canvas_h=%u canvas_x=%lld canvas_y=%lld",
            bd_stream_node[0], (unsigned long long)bd_stream_serial[0],
            bd_stream_w[0], bd_stream_h[0], cw, ch,
            (long long)min_x, (long long)min_y) != 0) goto too_small;
    for (int i = 0; i < bd_stream_count; i++) {
        if (portal_descriptor_append(dst, capacity, &used,
                " stream=%u:%d:%d:%u:%u", bd_stream_node[i], bd_stream_x[i],
                bd_stream_y[i], bd_stream_w[i], bd_stream_h[i]) != 0) goto too_small;
    }
    return (int64_t)used;

too_small:
    dst[0] = '\0';
    portal_set_error("portal stream descriptor buffer is too small");
    return -1;
}

int64_t blooddrive_portal_screencast(char *dst, int64_t cap) {
    int timing = bd_timing_enabled();
    double started = bd_now_ms();
    blooddrive_portal_batch_scope(0);
    if (dst == NULL || cap <= 0) {
        portal_set_error("portal descriptor buffer is empty");
        if (timing) bd_timing_done("portal_screencast", started);
        return -1;
    }
    dst[0] = '\0';
    DBusConnection *conn = portal_open();
    if (conn == NULL) {
        bd_denied = 1;
        if (timing) bd_timing_done("portal_screencast", started);
        return -1;
    }
    int rc = portal_ensure_session(conn);
    int64_t written = -1;
    if (rc == 0) {
        written = portal_write_descriptor(dst, cap);
        if (written < 0) {
            rc = -1;
            bd_denied = 1;
            portal_retire_session();
        }
    }
    if (timing) bd_timing_done("portal_screencast", started);
    return rc == 0 ? (int64_t)written : -1;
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
    int64_t written = portal_write_descriptor(dst, cap);
    if (written < 0) {
        bd_denied = 1;
        portal_retire_session();
    }
    return (int64_t)written;
}

// Start one one-shot GStreamer pipeline. The caller retains ownership of
// pw_fd; only a temporary duplicate is closed here. posix_spawnp keeps all
// argument formatting in the parent and avoids fork()'s child-side libc calls.
static int portal_gst_spawn_child_mode(uint32_t node, uint32_t width, uint32_t height,
                                       int pw_fd, pid_t *out_pid, int *out_read_fd,
                                       int persistent) {
    if (out_pid == NULL || out_read_fd == NULL || width == 0 || height == 0 ||
        width > INT32_MAX || height > INT32_MAX) {
        portal_set_error("invalid gst spawn geometry or output");
        return -1;
    }
    int pipefd[2];
    if (pipe2(pipefd, O_CLOEXEC) != 0) {
        portal_set_error("pipe failed (%s)", strerror(errno));
        return -1;
    }
    // A 1 MiB pipe buffer carries multi-megabyte frames with far fewer read
    // wake-ups than the 64 KiB default.  A restrictive pipe-max-size only
    // costs throughput, never correctness.
#if defined(F_SETPIPE_SZ)
    (void)fcntl(pipefd[0], F_SETPIPE_SZ, 1 << 20);
#endif
    // posix_spawn's dup2 actions need distinct source and destination fds so
    // they clear CLOEXEC on the new stdin/stdout descriptors.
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

    int input_fd = pw_fd;
    int temporary_fd = -1;
    if (input_fd < 0) {
        // Preserve the single-stream fallback when no remote is available.
        // Batch callers reject a missing authorized remote before spawning.
        temporary_fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
        input_fd = temporary_fd;
    }
    if (input_fd >= 0 && input_fd < 3) {
        int moved = fcntl(input_fd, F_DUPFD_CLOEXEC, 3);
        if (moved >= 0) {
            if (temporary_fd >= 0) close(temporary_fd);
            temporary_fd = moved;
            input_fd = moved;
        } else {
            int saved = errno;
            if (temporary_fd >= 0) close(temporary_fd);
            temporary_fd = -1;
            input_fd = -1;
            errno = saved;
        }
    }
    if (input_fd < 0) {
        int saved = errno;
        close(pipefd[0]);
        close(pipefd[1]);
        portal_set_error("cannot open gst input (%s)", strerror(saved));
        return -1;
    }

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
        "pipewiresrc", "fd=0", src_arg, "keepalive-time=250", persistent ? "num-buffers=-1" : "num-buffers=1",
        "!", "videorate", "drop-only=true", persistent ? "max-rate=60" : "max-rate=8",
        "!", "videoconvert",
        "!", "videoscale",
        "!", caps_arg,
        "!", "fdsink", "fd=1", "sync=false",
        NULL,
    };

    posix_spawn_file_actions_t actions;
    int actions_ready = 0;
    int rc = posix_spawn_file_actions_init(&actions);
    if (rc == 0) {
        actions_ready = 1;
        rc = posix_spawn_file_actions_adddup2(&actions, input_fd, 0);
    }
    if (rc == 0) rc = posix_spawn_file_actions_adddup2(&actions, pipefd[1], 1);
    if (rc == 0) rc = posix_spawn_file_actions_addclose(&actions, pipefd[0]);
    if (rc == 0) rc = posix_spawn_file_actions_addclose(&actions, pipefd[1]);
    if (rc == 0) rc = posix_spawn_file_actions_addclose(&actions, input_fd);
    pid_t pid = -1;
    if (rc == 0) rc = posix_spawnp(&pid, "gst-launch-1.0", &actions, NULL, args, environ);
    if (actions_ready) posix_spawn_file_actions_destroy(&actions);
    if (temporary_fd >= 0) close(temporary_fd);
    if (rc != 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        portal_set_error("cannot start gst-launch-1.0 (%s)", strerror(rc));
        return -1;
    }
    close(pipefd[1]);
    *out_pid = pid;
    *out_read_fd = pipefd[0];
    return 0;
}

static int portal_gst_spawn_child(uint32_t node, uint32_t width, uint32_t height,
                                  int pw_fd, pid_t *out_pid, int *out_read_fd) {
    return portal_gst_spawn_child_mode(node, width, height, pw_fd, out_pid, out_read_fd, 0);
}

// Consumes one frame of one stream through gst-launch-1.0 into `dst`
// (width*height*4 RGBA). Returns bytes written or negative. The child uses
// this stream's authorized OpenPipeWireRemote descriptor and serial.
static int64_t portal_consume_gst(uint32_t node, uint32_t width, uint32_t height,
                                  int pw_fd, uint8_t *dst, int64_t cap) {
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
    portal_pw_wait_settle();
    pid_t pid = -1;
    int read_fd = -1;
    if (portal_gst_spawn_child(node, width, height, pw_fd, &pid, &read_fd) != 0) return -1;

    // Read one complete frame (width*height*4 RGBA bytes) with a deadline.
    size_t got = 0;
    time_t deadline = time(NULL) + (BD_PORTAL_FRAME_MS / 1000);
    int64_t result = -1;
    while (got < need) {
        struct pollfd pfd;
        pfd.fd = read_fd;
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
        ssize_t r = read(read_fd, dst + got, need - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            portal_set_error("frame read failed (%s)", strerror(errno));
            break;
        }
        if (r == 0) {
            portal_set_error("gst-launch exited before delivering a frame (is GStreamer + pipewiresrc installed?)");
            break;
        }
        got += (size_t)r;
    }
    kill(pid, 9);
    int status = 0;
    (void)waitpid(pid, &status, 0);
    close(read_fd);
    if (got >= need) {
        result = (int64_t)got;
    } else if (bd_portal_error[0] == '\0') {
        portal_set_error("portal frame delivery failed");
    }
    return result;
}

typedef struct {
    pid_t pid;
    int read_fd;
    size_t got;
    int done;
} PortalGstBatchChild;

// Start all requested one-shot pipelines before reading any of them.  Each
// child has a distinct PipeWire remote fd, so their PipeWire protocol streams
// cannot interleave on a shared socket.  Poll the output pipes concurrently to
// hide GStreamer startup and conversion latency across monitors.
static int portal_consume_gst_batch(const int *indices, int count, uint8_t **frames,
                                    size_t *frame_needs, int64_t *frame_got) {
    if (indices == NULL || frames == NULL || frame_needs == NULL || frame_got == NULL ||
        count < 2 || count > BD_MAX_STREAMS) {
        portal_set_error("invalid portal capture batch");
        return -1;
    }
    // Let newly opened remotes discover nodes before any child starts. All
    // children then overlap their independent GStreamer startups.
    portal_pw_wait_settle();
    PortalGstBatchChild children[BD_MAX_STREAMS];
    for (int i = 0; i < BD_MAX_STREAMS; i++) {
        children[i].pid = -1;
        children[i].read_fd = -1;
        children[i].got = 0;
        children[i].done = 0;
    }
    int spawned = 0;
    int failed = 0;
    for (int n = 0; n < count; n++) {
        int index = indices[n];
        if (index < 0 || index >= bd_stream_count || frames[index] == NULL) {
            portal_set_error("invalid portal capture batch stream");
            failed = 1;
            break;
        }
        pid_t pid = -1;
        int read_fd = -1;
        int pw_fd = portal_pw_fd_for_stream(index);
        if (pw_fd < 0) {
            portal_set_error("no authorized PipeWire fd for portal stream");
            failed = 1;
            break;
        }
        if (portal_gst_spawn_child(bd_stream_node[index], bd_stream_w[index], bd_stream_h[index],
                                   pw_fd, &pid, &read_fd) != 0) {
            failed = 1;
            break;
        }
        children[n].pid = pid;
        children[n].read_fd = read_fd;
        spawned++;
    }
    if (!failed) {
        time_t deadline = time(NULL) + (BD_PORTAL_FRAME_MS / 1000);
        int remaining = spawned;
        while (remaining > 0 && !failed) {
            if (time(NULL) > deadline) {
                portal_set_error("timed out waiting for the portal frames");
                failed = 1;
                break;
            }
            struct pollfd pfds[BD_MAX_STREAMS];
            int slots[BD_MAX_STREAMS];
            nfds_t nfds = 0;
            for (int n = 0; n < spawned; n++) {
                if (children[n].done) continue;
                pfds[nfds].fd = children[n].read_fd;
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                slots[nfds] = n;
                nfds++;
            }
            if (nfds == 0) break;
            int pr = poll(pfds, nfds, 500);
            if (pr == 0) continue;
            if (pr < 0) {
                if (errno == EINTR) continue;
                portal_set_error("poll failed (%s)", strerror(errno));
                failed = 1;
                break;
            }
            for (nfds_t p = 0; p < nfds; p++) {
                if (pfds[p].revents == 0) continue;
                int n = slots[p];
                int index = indices[n];
                ssize_t r = read(children[n].read_fd, frames[index] + children[n].got,
                                 frame_needs[index] - children[n].got);
                if (r < 0) {
                    if (errno == EINTR || errno == EAGAIN) continue;
                    portal_set_error("frame read failed (%s)", strerror(errno));
                    failed = 1;
                    break;
                }
                if (r == 0) {
                    portal_set_error("gst-launch exited before delivering a portal frame");
                    failed = 1;
                    break;
                }
                children[n].got += (size_t)r;
                frame_got[index] = (int64_t)children[n].got;
                if (children[n].got >= frame_needs[index]) {
                    children[n].done = 1;
                    remaining--;
                }
            }
        }
        if (!failed && remaining > 0) {
            portal_set_error("portal frame delivery failed");
            failed = 1;
        }
    }
    for (int n = 0; n < spawned; n++) {
        if (children[n].read_fd >= 0) close(children[n].read_fd);
        if (children[n].pid > 0) {
            kill(children[n].pid, 9);
            bd_reap_child(children[n].pid);
        }
    }
    return failed ? -1 : 0;
}

static int portal_region_cache_expected(int index) {
    return bd_region_batch_enabled && bd_region_cache_mask != 0 &&
           bd_region_cache_next < bd_region_cache_count &&
           bd_region_cache_order[bd_region_cache_next] == index &&
           (bd_region_cache_mask & (1u << index)) != 0;
}

static void portal_region_cache_consume(int index) {
    if (!portal_region_cache_expected(index)) return;
    bd_region_cache_mask &= ~(1u << index);
    bd_region_cache_next++;
    if (bd_region_cache_next >= bd_region_cache_count || bd_region_cache_mask == 0) {
        portal_region_cache_clear();
    }
}

// Capture every stream once for an ordered sequence of per-monitor region
// calls.  The first call starts all children; later calls in the same logical
// order consume these already-captured one-shot frames without another fork.
static int portal_region_cache_prepare(DBusConnection *conn, int first) {
    portal_region_cache_clear();
    int count = bd_stream_count;
    if (count < 2 || count > BD_MAX_STREAMS || first < 0 || first >= count) {
        portal_set_error("invalid portal region batch");
        return -1;
    }
    int indices[BD_MAX_STREAMS];
    for (int i = 0; i < count; i++) {
        if (bd_stream_w[i] == 0 || bd_stream_h[i] == 0 ||
            bd_stream_w[i] > INT32_MAX || bd_stream_h[i] > INT32_MAX) {
            portal_set_error("invalid portal stream geometry");
            goto fail;
        }
        uint64_t need = (uint64_t)bd_stream_w[i] * 4u * (uint64_t)bd_stream_h[i];
        if (need > (uint64_t)SIZE_MAX || need > (uint64_t)INT64_MAX) {
            portal_set_error("portal stream geometry overflow");
            goto fail;
        }
        bd_region_cache_needs[i] = (size_t)need;
        bd_region_cache_frames[i] = (uint8_t *)malloc(bd_region_cache_needs[i]);
        if (bd_region_cache_frames[i] == NULL) {
            portal_set_error("out of memory for the stream frame");
            goto fail;
        }
        indices[i] = i;
    }
    for (int i = 0; i < count; i++) {
        if (portal_ensure_stream_remote(conn, i) != 0) goto fail;
    }
    if (bd_persistent_ensure(conn, indices, count) == 0) {
        int cached = 1;
        for (int i = 0; i < count; i++) {
            int64_t got = bd_persistent_copy(i, bd_region_cache_frames[i], (int64_t)bd_region_cache_needs[i]);
            if (got != (int64_t)bd_region_cache_needs[i]) {
                cached = 0;
                break;
            }
            bd_region_cache_got[i] = got;
        }
        if (cached) goto ordered;
    }
    // A failed persistent batch falls back to the ordinary per-region path.
    // Do not stop healthy readers here; that path restarts only the readers
    // that actually missed and combines one-shot fallback frames with them.
    portal_set_error("persistent region batch did not produce every frame");
    goto fail;

ordered:
    // Match desktop_wayland.blood's logical (x, y) output ordering.  The
    // node tie-breaker makes the order deterministic for coincident outputs.
    for (int i = 0; i < count; i++) bd_region_cache_order[i] = i;
    for (int i = 1; i < count; i++) {
        int key = bd_region_cache_order[i];
        int j = i;
        while (j > 0) {
            int other = bd_region_cache_order[j - 1];
            int before = bd_stream_x[key] < bd_stream_x[other] ||
                         (bd_stream_x[key] == bd_stream_x[other] &&
                          (bd_stream_y[key] < bd_stream_y[other] ||
                           (bd_stream_y[key] == bd_stream_y[other] &&
                            bd_stream_node[key] < bd_stream_node[other])));
            if (!before) break;
            bd_region_cache_order[j] = other;
            j--;
        }
        bd_region_cache_order[j] = key;
    }
    int position = -1;
    for (int i = 0; i < count; i++) {
        if (bd_region_cache_order[i] == first) position = i;
    }
    if (position < 0) {
        portal_set_error("portal region batch lost its first stream");
        goto fail;
    }
    bd_region_cache_count = count;
    bd_region_cache_next = position;
    bd_region_cache_mask = (1u << count) - 1u;
    return 0;

fail:
    portal_region_cache_clear();
    return -1;
}

// Copy a logical portal frame into a physical RGBA canvas with the same
// nearest-neighbour mapping and clipping rules as the Blood fallback.
int64_t blooddrive_copy_portal_region(uint8_t *dst, size_t dst_len,
                                      uint32_t dst_w, uint32_t dst_h,
                                      const uint8_t *src, size_t src_len,
                                      uint32_t src_w, uint32_t src_h,
                                      int64_t dx, int64_t dy,
                                      uint32_t copy_w, uint32_t copy_h) {
    if (dst == NULL || src == NULL || dst_w == 0 || dst_h == 0 ||
        src_w == 0 || src_h == 0 || copy_w == 0 || copy_h == 0) return -1;
    if (src_len / 4u / src_w < src_h || dst_len / 4u / dst_w < dst_h) return -1;
    int64_t x0 = dx > 0 ? dx : 0;
    int64_t y0 = dy > 0 ? dy : 0;
    int64_t x1 = dx + (int64_t)copy_w;
    int64_t y1 = dy + (int64_t)copy_h;
    if (x1 > (int64_t)dst_w) x1 = dst_w;
    if (y1 > (int64_t)dst_h) y1 = dst_h;
    if (x0 >= x1 || y0 >= y1) return 0;
    if (src_w == copy_w && src_h == copy_h && dx >= 0 && dy >= 0 &&
        dx + (int64_t)copy_w <= (int64_t)dst_w && dy + (int64_t)copy_h <= (int64_t)dst_h) {
        for (uint32_t row = 0; row < copy_h; row++) {
            size_t di = ((size_t)(dy + row) * dst_w + (size_t)dx) * 4u;
            size_t si = (size_t)row * src_w * 4u;
            memcpy(dst + di, src + si, (size_t)src_w * 4u);
        }
        return 0;
    }
    for (int64_t y = y0; y < y1; y++) {
        uint64_t row = (uint64_t)(y - dy) * src_h / copy_h * src_w;
        uint64_t out_row = (uint64_t)y * dst_w;
        for (int64_t x = x0; x < x1; x++) {
            uint64_t si = (row + (uint64_t)(x - dx) * src_w / copy_w) * 4u;
            uint64_t di = (out_row + (uint64_t)x) * 4u;
            if (si + 3 >= src_len || di + 3 >= dst_len) return -1;
            dst[di] = src[si];
            dst[di + 1] = src[si + 1];
            dst[di + 2] = src[si + 2];
            dst[di + 3] = src[si + 3];
        }
    }
    return 0;
}

static void portal_compose_frame(uint8_t *dst, size_t canvas_width, int64_t width, int64_t height,
                                 int64_t dx, int64_t dy, uint32_t frame_width, uint32_t frame_height,
                                 const uint8_t *frame, int64_t got, size_t canvas_need) {
    // Both buffers are distinct packed RGBA planes. Clip once, then copy
    // only complete visible pixels. Preserve canvas gaps and partial rows.
    if (!dst || !frame || got < 4 || canvas_need < 4 ||
        width <= 0 || height <= 0 || !frame_width || !frame_height ||
        canvas_width < (uint64_t)width || dx >= width || dy >= height ||
        dx <= -(int64_t)frame_width || dy <= -(int64_t)frame_height)
        return;
    const uint64_t sx = dx < 0 ? (uint64_t)-dx : 0;
    const uint64_t sy = dy < 0 ? (uint64_t)-dy : 0;
    const uint64_t tx = dx > 0 ? (uint64_t)dx : 0;
    const uint64_t ty = dy > 0 ? (uint64_t)dy : 0;
    uint64_t cols = frame_width - sx;
    if (cols > (uint64_t)width - tx) cols = (uint64_t)width - tx;
    uint64_t rows = frame_height - sy;
    if (rows > (uint64_t)height - ty) rows = (uint64_t)height - ty;
    const uint64_t src_pixels = (uint64_t)got / 4u;
    const uint64_t dst_pixels = canvas_need / 4u;
    for (uint64_t row = 0; row < rows; ++row) {
        const uint64_t src = (sy + row) * frame_width + sx;
        if (src >= src_pixels || (ty + row) > dst_pixels / canvas_width) break;
        const uint64_t dest = (ty + row) * canvas_width + tx;
        if (dest >= dst_pixels) break;
        uint64_t n = cols;
        if (n > src_pixels - src) n = src_pixels - src;
        if (n > dst_pixels - dest) n = dst_pixels - dest;
        memcpy(dst + (size_t)dest * 4u, frame + (size_t)src * 4u, (size_t)n * 4u);
    }
}

// Persistent capture readers keep one GStreamer pipeline per authorized stream.
// The reader thread continuously replaces a complete-frame cache; callers copy
// the newest frame without spawning a process per observation.
typedef struct {
    int active;
    int stop;
    int thread_started;
    pid_t pid;
    int read_fd;
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    uint8_t *frame;
    size_t frame_size;
    uint64_t sequence;
    uint64_t min_sequence;
    uint64_t frame_ns;
} BdPersistentCapture;

static BdPersistentCapture bd_persistent[BD_MAX_STREAMS];
static int bd_persistent_initialized = 0;

static uint64_t bd_persistent_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void bd_persistent_init_once(void) {
    if (bd_persistent_initialized) return;
    for (int i = 0; i < BD_MAX_STREAMS; i++) {
        bd_persistent[i].read_fd = -1;
        pthread_mutex_init(&bd_persistent[i].mutex, NULL);
        pthread_cond_init(&bd_persistent[i].cond, NULL);
    }
    bd_persistent_initialized = 1;
}

static int bd_persistent_should_stop(BdPersistentCapture *s) {
    pthread_mutex_lock(&s->mutex);
    int stop = s->stop;
    pthread_mutex_unlock(&s->mutex);
    return stop;
}

static void bd_persistent_mark_scope(void) {
    if (!bd_persistent_initialized) return;
    for (int i = 0; i < BD_MAX_STREAMS; i++) {
        BdPersistentCapture *s = &bd_persistent[i];
        pthread_mutex_lock(&s->mutex);
        s->min_sequence = s->sequence;
        pthread_mutex_unlock(&s->mutex);
    }
}

static void *bd_persistent_reader(void *arg) {
    BdPersistentCapture *s = (BdPersistentCapture *)arg;
    uint8_t *next = (uint8_t *)malloc(s->frame_size);
    if (next == NULL) {
        pthread_mutex_lock(&s->mutex);
        s->stop = 1;
        pthread_cond_broadcast(&s->cond);
        pthread_mutex_unlock(&s->mutex);
        return NULL;
    }
    while (!bd_persistent_should_stop(s)) {
        size_t got = 0;
        while (got < s->frame_size && !bd_persistent_should_stop(s)) {
            struct pollfd pfd;
            pfd.fd = s->read_fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            int ready = poll(&pfd, 1, 10);
            if (ready < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (ready == 0) continue;
            if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) break;
            ssize_t count = read(s->read_fd, next + got, s->frame_size - got);
            if (count > 0) {
                got += (size_t)count;
            } else if (count == 0) {
                break;
            } else if (errno != EINTR) {
                break;
            }
        }
        if (got != s->frame_size || bd_persistent_should_stop(s)) break;
        pthread_mutex_lock(&s->mutex);
        memcpy(s->frame, next, s->frame_size);
        s->sequence++;
        s->frame_ns = bd_persistent_now_ns();
        pthread_cond_broadcast(&s->cond);
        pthread_mutex_unlock(&s->mutex);
    }
    free(next);
    pthread_mutex_lock(&s->mutex);
    s->stop = 1;
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->mutex);
    return NULL;
}

static int bd_persistent_start_one(int index) {
    if (getenv("BLOODDRIVE_DISABLE_PERSISTENT") != NULL) return -1;
    if (index < 0 || index >= bd_stream_count) return -1;
    BdPersistentCapture *s = &bd_persistent[index];
    pthread_mutex_lock(&s->mutex);
    int stopped = s->stop;
    pthread_mutex_unlock(&s->mutex);
    if (s->active && !stopped) return 0;
    if (s->active) bd_persistent_stop_one(index);

    uint64_t needed64 = (uint64_t)bd_stream_w[index] * 4u * (uint64_t)bd_stream_h[index];
    if (needed64 == 0 || needed64 > (uint64_t)SIZE_MAX || needed64 > (uint64_t)INT64_MAX) {
        portal_set_error("invalid persistent capture geometry");
        return -1;
    }
    size_t needed = (size_t)needed64;
    uint8_t *frame = (uint8_t *)malloc(needed);
    if (frame == NULL) {
        portal_set_error("out of memory for persistent capture frame");
        return -1;
    }
    pid_t pid = -1;
    int read_fd = -1;
    if (portal_gst_spawn_child_mode(bd_stream_node[index], bd_stream_w[index], bd_stream_h[index],
                                    portal_pw_fd_for_stream(index), &pid, &read_fd, 1) != 0) {
        if (read_fd >= 0) close(read_fd);
        free(frame);
        return -1;
    }
    s->frame = frame;
    s->frame_size = needed;
    s->sequence = 0;
    s->min_sequence = 0;
    s->frame_ns = 0;
    s->stop = 0;
    s->pid = pid;
    s->read_fd = read_fd;
    s->active = 1;
    if (pthread_create(&s->thread, NULL, bd_persistent_reader, s) != 0) {
        s->stop = 1;
        s->active = 0;
        close(s->read_fd);
        s->read_fd = -1;
        kill(pid, 9);
        bd_reap_child(pid);
        s->pid = -1;
        free(s->frame);
        s->frame = NULL;
        portal_set_error("cannot start persistent capture reader");
        return -1;
    }
    s->thread_started = 1;
    return 0;
}

static int bd_persistent_ensure(DBusConnection *conn, const int *indices, int count) {
    if (getenv("BLOODDRIVE_DISABLE_PERSISTENT") != NULL) return -1;
    bd_persistent_init_once();
    portal_pw_wait_settle();
    int failed = 0;
    for (int n = 0; n < count; n++) {
        int index = indices[n];
        if (index < 0 || index >= bd_stream_count) {
            failed = 1;
            continue;
        }
        // A remote or spawn failure belongs to this stream only.  Continue
        // starting the other readers so one bad monitor cannot idle the rest.
        if (portal_ensure_stream_remote(conn, index) != 0) {
            fprintf(stderr, "BD persistent remote failed index=%d error=%s\n", index, bd_portal_error);
            failed = 1;
            continue;
        }
        if (bd_persistent_start_one(index) != 0) {
            fprintf(stderr, "BD persistent spawn failed index=%d error=%s\n", index, bd_portal_error);
            failed = 1;
        }
    }
    return failed ? -1 : 0;
}

static int64_t bd_persistent_copy(int index, uint8_t *dst, int64_t cap) {
    BdPersistentCapture *s = &bd_persistent[index];
    if (dst == NULL) return -1;
    uint64_t started = bd_persistent_now_ns();
    pthread_mutex_lock(&s->mutex);
    if (!s->active || s->frame == NULL || cap < (int64_t)s->frame_size) {
        pthread_mutex_unlock(&s->mutex);
        return -1;
    }
    for (;;) {
        uint64_t now = bd_persistent_now_ns();
        if (s->stop) {
            pthread_mutex_unlock(&s->mutex);
            return -1;
        }
        if (s->sequence > s->min_sequence && now >= s->frame_ns && now - s->frame_ns <= 100000000ull) {
            memcpy(dst, s->frame, s->frame_size);
            pthread_mutex_unlock(&s->mutex);
            return (int64_t)s->frame_size;
        }
        if (now - started >= 1000000000ull) {
            pthread_mutex_unlock(&s->mutex);
            return -1;
        }
        struct timespec deadline;
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_nsec += 100000000;
        if (deadline.tv_nsec >= 1000000000) {
            deadline.tv_sec += 1;
            deadline.tv_nsec -= 1000000000;
        }
        (void)pthread_cond_timedwait(&s->cond, &s->mutex, &deadline);
    }
}

static void bd_reap_child(pid_t pid) {
    if (pid <= 0) return;
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
}

static void bd_persistent_stop_one(int index) {
    BdPersistentCapture *s = &bd_persistent[index];
    pthread_mutex_lock(&s->mutex);
    if (!s->active && !s->thread_started) {
        pthread_mutex_unlock(&s->mutex);
        return;
    }
    s->stop = 1;
    s->active = 0;
    pthread_cond_broadcast(&s->cond);
    uint8_t *old_frame = s->frame;
    s->frame = NULL;
    pthread_mutex_unlock(&s->mutex);
    if (s->thread_started) {
        (void)pthread_join(s->thread, NULL);
        s->thread_started = 0;
    }
    if (s->read_fd >= 0) {
        close(s->read_fd);
        s->read_fd = -1;
    }
    if (s->pid > 0) {
        kill(s->pid, 9);
        bd_reap_child(s->pid);
        s->pid = -1;
    }
    free(old_frame);
    pthread_mutex_lock(&s->mutex);
    s->frame_size = 0;
    s->sequence = 0;
    s->min_sequence = 0;
    s->frame_ns = 0;
    pthread_mutex_unlock(&s->mutex);
}

static void bd_persistent_stop_all(void) {
    if (!bd_persistent_initialized) return;
    for (int i = 0; i < BD_MAX_STREAMS; i++) bd_persistent_stop_one(i);
}

static int64_t portal_capture_region_connected_ex(DBusConnection *conn, uint8_t *dst, int64_t cap,
                                                  int64_t width, int64_t height,
                                                  int64_t origin_x, int64_t origin_y,
                                                  int zero_canvas) {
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
    // Portal positions and sizes are logical pixels.  Use 64-bit offsets so
    // negative desktop origins and large monitor layouts cannot wrap int32_t.
    if (zero_canvas) memset(dst, 0, canvas_need);
    int active[BD_MAX_STREAMS];
    uint8_t *frames[BD_MAX_STREAMS] = {0};
    size_t frame_needs[BD_MAX_STREAMS] = {0};
    int64_t frame_got[BD_MAX_STREAMS] = {0};
    int active_count = 0;
    // Select and validate every intersecting stream before starting any
    // acquisition.  This preserves the existing region-clipping rules while
    // allowing all frames in a full-canvas request to be collected together.
    for (int i = 0; i < bd_stream_count; i++) {
        int64_t dx = (int64_t)bd_stream_x[i] - origin_x;
        int64_t dy = (int64_t)bd_stream_y[i] - origin_y;
        if (dx >= width || dy >= height ||
            dx + (int64_t)bd_stream_w[i] <= 0 || dy + (int64_t)bd_stream_h[i] <= 0) {
            continue;
        }
        if (bd_stream_w[i] == 0 || bd_stream_h[i] == 0 ||
            bd_stream_w[i] > INT32_MAX || bd_stream_h[i] > INT32_MAX) {
            portal_set_error("invalid portal stream geometry");
            goto fail_local;
        }
        uint64_t frame_need64 = (uint64_t)bd_stream_w[i] * 4u * (uint64_t)bd_stream_h[i];
        if (frame_need64 > (uint64_t)SIZE_MAX || frame_need64 > (uint64_t)INT64_MAX) {
            portal_set_error("portal stream geometry overflow");
            goto fail_local;
        }
        frame_needs[i] = (size_t)frame_need64;
        active[active_count++] = i;
    }
    // A region outside every shared stream is not a frame-delivery error;
    // the Blood layer can skip that monitor and retain a black gap.
    if (active_count == 0) {
        portal_region_cache_clear();
        return 0;
    }

    // A consecutive region in the expected logical order can use the frame
    // captured by the preceding one-shot batch.  Any other request invalidates
    // the cache instead of returning a stale frame.
    if (active_count == 1 && portal_region_cache_expected(active[0])) {
        int i = active[0];
        portal_compose_frame(dst, w, width, height,
                             (int64_t)bd_stream_x[i] - origin_x, (int64_t)bd_stream_y[i] - origin_y,
                             bd_stream_w[i], bd_stream_h[i], bd_region_cache_frames[i],
                             bd_region_cache_got[i], canvas_need);
        portal_region_cache_consume(i);
        return (int64_t)canvas_need;
    }
    if (bd_region_cache_mask != 0) portal_region_cache_clear();

    // An exactly aligned single-monitor capture can write directly to the
    // caller's canvas. This avoids a full-frame temporary allocation and copy;
    // every other geometry retains the clipping/composition path.
    int direct_single = 0;
    if (active_count == 1) {
        int i = active[0];
        direct_single =
            (int64_t)bd_stream_x[i] - origin_x == 0 &&
            (int64_t)bd_stream_y[i] - origin_y == 0 &&
            (int64_t)bd_stream_w[i] == width && (int64_t)bd_stream_h[i] == height;
    }

    // A single selected monitor, including a secondary monitor, needs
    // only its own stream. Multi-output observations share a bounded batch.
    if (active_count == 1 && bd_region_batch_enabled && bd_stream_count > 1) {
        if (portal_region_cache_prepare(conn, active[0]) == 0) {
            int i = active[0];
            portal_compose_frame(dst, w, width, height,
                                 (int64_t)bd_stream_x[i] - origin_x, (int64_t)bd_stream_y[i] - origin_y,
                                 bd_stream_w[i], bd_stream_h[i], bd_region_cache_frames[i],
                                 bd_region_cache_got[i], canvas_need);
            portal_region_cache_consume(i);
            return (int64_t)canvas_need;
        }
        // Another monitor may be unavailable.  A selected valid monitor can
        // still use the ordinary one-shot path without retiring the session.
        portal_region_cache_clear();
        // Keep every healthy persistent reader alive for the ordinary recovery
        // path below; only a reader that misses is restarted or stopped.
        bd_region_batch_enabled = 0;
    }

    for (int n = 0; n < active_count; n++) {
        int i = active[n];
        if (direct_single) continue;
        frames[i] = portal_capture_frame_buffer(i, frame_needs[i]);
        if (frames[i] == NULL) goto fail_local;
    }
    // Warm persistent readers independently.  A miss stops and restarts only
    // that stream; healthy readers keep their original pid, thread and frame
    // cache.  If the restart is still unavailable, that stream alone falls
    // back to one-shot acquisition while the other persistent frames remain
    // valid and are composed below.
    int persistent_enabled = getenv("BLOODDRIVE_DISABLE_PERSISTENT") == NULL;
    if (persistent_enabled) (void)bd_persistent_ensure(conn, active, active_count);
    int fallback[BD_MAX_STREAMS];
    int fallback_count = 0;
    for (int n = 0; n < active_count; n++) {
        int i = active[n];
        int64_t got = -1;
        int64_t needed = direct_single ? (int64_t)canvas_need : (int64_t)frame_needs[i];
        uint8_t *persistent_dst = direct_single ? dst : frames[i];
        if (persistent_enabled && portal_pw_fd_for_stream(i) >= 0) {
            got = bd_persistent_copy(i, persistent_dst, needed);
            if (got != needed) {
                // Restart only the missed reader and retry its copy once.
                bd_persistent_stop_one(i);
                if (bd_persistent_start_one(i) == 0)
                    got = bd_persistent_copy(i, persistent_dst, needed);
            }
        }
        if (got == needed) {
            if (!direct_single) frame_got[i] = got;
            continue;
        }
        // The reader is unavailable after the retry.  Stop this reader only;
        // do not disturb any healthy reader's identity or authorized remote.
        bd_persistent_stop_one(i);
        fallback[fallback_count++] = i;
    }

    if (fallback_count == 0) {
        if (direct_single) return (int64_t)canvas_need;
        for (int n = 0; n < active_count; n++) {
            int i = active[n];
            portal_compose_frame(dst, w, width, height,
                                 (int64_t)bd_stream_x[i] - origin_x, (int64_t)bd_stream_y[i] - origin_y,
                                 bd_stream_w[i], bd_stream_h[i], frames[i], frame_got[i], canvas_need);
        }
        return (int64_t)canvas_need;
    }

    // Only failed streams need a one-shot child.  Healthy persistent readers
    // stay alive and their already-copied frames are retained for composition.
    for (int n = 0; n < fallback_count; n++) {
        if (portal_ensure_stream_remote(conn, fallback[n]) != 0) goto fail;
    }
    if (direct_single) {
        int i = fallback[0];
        int64_t got = portal_consume_gst(bd_stream_node[i], bd_stream_w[i], bd_stream_h[i],
                                         portal_pw_fd_for_stream(i), dst, canvas_need);
        if (got != (int64_t)canvas_need) goto fail;
        return (int64_t)canvas_need;
    }
    if (fallback_count == 1) {
        int i = fallback[0];
        int64_t got = portal_consume_gst(bd_stream_node[i], bd_stream_w[i], bd_stream_h[i],
                                         portal_pw_fd_for_stream(i), frames[i], (int64_t)frame_needs[i]);
        if (got != (int64_t)frame_needs[i]) goto fail;
        frame_got[i] = got;
    } else if (portal_consume_gst_batch(fallback, fallback_count, frames, frame_needs, frame_got) != 0) {
        goto fail;
    }

    // Compose at the same logical desktop offsets as the original sequential
    // path, including negative origins and clipped edges.  The scratch frames
    // stay allocated for the next capture; portal_clear_session releases them.
    for (int n = 0; n < active_count; n++) {
        int i = active[n];
        portal_compose_frame(dst, w, width, height,
                             (int64_t)bd_stream_x[i] - origin_x, (int64_t)bd_stream_y[i] - origin_y,
                             bd_stream_w[i], bd_stream_h[i], frames[i], frame_got[i], canvas_need);
    }
    return (int64_t)canvas_need;

fail_local:
    portal_region_cache_clear();
    return -1;

fail:
    // Frame acquisition failures (persistent-reader miss, one-shot GStreamer
    // timeout or spawn failure) are recoverable: preserve the authorized
    // session so the next capture reuses it without another consent prompt.
    // Genuine session invalidation (denied, closed or restarted portal
    // session, lost session bus) is handled by portal_ensure_session() and
    // portal_open(), which retire the session when it is actually lost.
    portal_region_cache_clear();
    // Frame failure is recoverable without another consent prompt.  Healthy
    // persistent readers remain running; stop_all is reserved for explicit
    // session teardown in portal_clear_session().
    return -1;
}

static int64_t portal_capture_region_connected(DBusConnection *conn, uint8_t *dst, int64_t cap,
                                                int64_t width, int64_t height,
                                                int64_t origin_x, int64_t origin_y) {
    return portal_capture_region_connected_ex(conn, dst, cap, width, height, origin_x, origin_y, 1);
}

static int64_t portal_capture_region(uint8_t *dst, int64_t cap, int64_t width, int64_t height,
                                     int64_t origin_x, int64_t origin_y) {
    DBusConnection *conn = portal_open();
    if (conn == NULL) {
        bd_denied = 1;
        return -1;
    }
    if (portal_ensure_session(conn) != 0) return -1;
    return portal_capture_region_connected(conn, dst, cap, width, height, origin_x, origin_y);
}

int64_t blooddrive_portal_capture(uint8_t *dst, int64_t cap, int64_t width, int64_t height) {
    int timing = bd_timing_enabled();
    double started = bd_now_ms();
    DBusConnection *conn = portal_open();
    if (conn == NULL) {
        bd_denied = 1;
        if (timing) bd_timing_done("portal_capture", started);
        return -1;
    }
    if (portal_ensure_session(conn) != 0) {
        if (timing) bd_timing_done("portal_capture", started);
        return -1;
    }
    uint32_t cw = 0, ch = 0;
    int64_t min_x = 0, min_y = 0;
    if (portal_canvas(&cw, &ch, &min_x, &min_y) != 0) {
        portal_set_error("portal canvas geometry overflow or invalid stream");
        bd_denied = 1;
        portal_retire_session();
        if (timing) bd_timing_done("portal_capture", started);
        return -1;
    }
    int64_t got = portal_capture_region_connected(conn, dst, cap, width, height, min_x, min_y);
    if (timing) bd_timing_done("portal_capture", started);
    return got;
}

// Full-canvas entry point for Blood's already-zeroed destination.  The caller
// pays for one zero fill; native composition does not repeat it.  The original
// blooddrive_portal_capture entry point retains its zeroing contract for other
// native callers and tests.
int64_t blooddrive_portal_capture_canvas(uint8_t *dst, int64_t cap, int64_t width, int64_t height) {
    DBusConnection *conn = portal_open();
    if (conn == NULL) {
        bd_denied = 1;
        return -1;
    }
    if (portal_ensure_session(conn) != 0) return -1;
    uint32_t cw = 0, ch = 0;
    int64_t min_x = 0, min_y = 0;
    if (portal_canvas(&cw, &ch, &min_x, &min_y) != 0) {
        portal_set_error("portal canvas geometry overflow or invalid stream");
        bd_denied = 1;
        portal_retire_session();
        return -1;
    }
    return portal_capture_region_connected_ex(conn, dst, cap, width, height, min_x, min_y, 0);
}

// Capture exactly the requested desktop rectangle, including negative origins.
// Returns the RGBA byte count, 0 when no shared stream intersects the region,
// or negative on a portal/frame error.
int64_t blooddrive_portal_capture_region(uint8_t *dst, int64_t cap, int64_t width, int64_t height,
                                         int64_t origin_x, int64_t origin_y) {
    int timing = bd_timing_enabled();
    double started = bd_now_ms();
    int64_t got = portal_capture_region(dst, cap, width, height, origin_x, origin_y);
    if (timing) bd_timing_done("portal_capture_region", started);
    return got;
}

// --- RemoteDesktop input (same combined session) ----------------------------

int64_t blooddrive_portal_remote_live(void) {
    // Release paths must not create a portal session or wait for consent.
    return bd_session[0] != '\0' ? 1 : 0;
}

int64_t blooddrive_portal_remote_ensure(void) {
    DBusConnection *conn = portal_open();
    if (conn == NULL) {
        bd_denied = 1;
        return -1;
    }
    int rc = portal_ensure_session(conn);
    return rc == 0 ? 1 : -1;
}

// Builds + sends one Notify method (o session, a{sv} empty options, then
// the caller's tail arguments appended through *out_iter).
static int64_t portal_notify_send(DBusMessage *msg) {
    DBusConnection *conn = portal_open();
    if (conn == NULL) {
        dbus_message_unref(msg);
        bd_denied = 1;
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
        bd_denied = 1;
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
    // Closing the owner session is the explicit retry boundary.  In
    // particular, idle/Emergency Stop cleanup must not leave a denial latch
    // behind for the next on-demand authorization.
    bd_denied = 0;
    int had_extra = 0;
    if (bd_pw_extra_initialized) {
        for (int i = 1; i < BD_MAX_STREAMS; i++) {
            if (bd_pw_extra_fd[i] >= 0) had_extra = 1;
        }
    }
    int had_state = bd_session[0] != '\0' || bd_stream_count > 0 || bd_pw_fd >= 0 || had_extra ||
                    bd_region_cache_mask != 0;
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
    int had_extra = 0;
    if (bd_pw_extra_initialized) {
        for (int i = 1; i < BD_MAX_STREAMS; i++) {
            if (bd_pw_extra_fd[i] >= 0) had_extra = 1;
        }
    }
    if (bd_session[0] != '\0' || bd_stream_count > 0 || bd_pw_fd >= 0 || had_extra ||
        bd_region_cache_mask != 0) {
        (void)blooddrive_portal_remote_close();
    }
    if (bd_conn != NULL) {
        dbus_connection_close(bd_conn);
        dbus_connection_unref(bd_conn);
        bd_conn = NULL;
    }
    portal_retire_session();
    portal_region_cache_clear();
    portal_capture_buffers_release();
    portal_png_buffers_release();
}

// Capability probe. Bits: 1 ScreenCast interface, 2 RemoteDesktop interface,
// 4 combined session live, 8 authorization denied/cancelled.  This function is
// deliberately side-effect free: discovery, diagnostics and status callers must
// never display the consent dialog or create a portal session.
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
    if (bd_denied) caps |= 8;
    return caps;
}

// --- Owner marker ---------------------------------------------------------
// The resident daemon marks its process before it starts serving IPC.  Portal
// clients in other processes use the daemon proxy instead of creating a second
// combined session on their private D-Bus connection.
int64_t blooddrive_portal_mark_owner(void) {
    char cancel_path[4096];
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    if (xdg != NULL && xdg[0] != '\0') {
        snprintf(cancel_path, sizeof(cancel_path), "%s/blooddrive/run/control", xdg);
    } else if (home != NULL && home[0] != '\0') {
        snprintf(cancel_path, sizeof(cancel_path), "%s/.local/share/blooddrive/run/control", home);
    } else {
        cancel_path[0] = '\0';
    }
    if (setenv("BLOODDRIVE_PORTAL_OWNER", "1", 1) != 0) return -1;
    if (cancel_path[0] != '\0' && setenv("BLOODDRIVE_PORTAL_CANCEL_FILE", cancel_path, 1) != 0) return -1;
    return 0;
}

// --- Restore-token handoff ------------------------------------------------
// The shim caches the token in memory only; the Blood side owns the durable
// user-only file (load at startup, replace after each Start).

// Seeds the cached restore token from the Blood side. NUL-terminated copy,
// truncated to the buffer. Returns 0.
int64_t blooddrive_portal_set_restore_token(const char *src, int64_t len) {
    // The owner seeds once.  Repeated capability/input/capture calls must not
    // overwrite a newer in-memory rotation with an older disk snapshot.
    if (bd_restore_token_seeded) return 0;
    bd_restore_token_seeded = 1;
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

// --- Resident MCP dispatcher pipes -----------------------------------------
// One child per dispatcher process.  The shim owns the PID, pipes, line buffer,
// diagnostics, and bounded graceful shutdown so Blood never stores a linear
// PipeChild in a layer.
static pid_t bd_dispatch_pid = -1;
static int bd_dispatch_in = -1;
static int bd_dispatch_out = -1;
static int bd_dispatch_err = -1;
static char *bd_dispatch_pending = NULL;
static size_t bd_dispatch_pending_len = 0;
static size_t bd_dispatch_pending_cap = 0;
static size_t bd_dispatch_start = 0;
static size_t bd_dispatch_scan = 0;
static char bd_dispatch_error_log[65536];
static size_t bd_dispatch_error_len = 0;
static int bd_dispatch_overflow = 0;

#define BD_DISPATCH_MAX_LINE (64u * 1024u * 1024u)

static int64_t bd_dispatch_monotonic_ns(void);
static int bd_dispatch_poll_ms(int64_t deadline_ns, int64_t now_ns);

static void bd_dispatch_close_fds(void) {
    if (bd_dispatch_in >= 0) close(bd_dispatch_in);
    if (bd_dispatch_out >= 0) close(bd_dispatch_out);
    if (bd_dispatch_err >= 0) close(bd_dispatch_err);
    bd_dispatch_in = bd_dispatch_out = bd_dispatch_err = -1;
    free(bd_dispatch_pending);
    bd_dispatch_pending = NULL;
    bd_dispatch_pending_len = bd_dispatch_pending_cap = bd_dispatch_start = bd_dispatch_scan = 0;
    bd_dispatch_error_len = 0;
    bd_dispatch_error_log[0] = '\0';
    bd_dispatch_overflow = 0;
}

static void bd_dispatch_close_error_fd(void) {
    if (bd_dispatch_err >= 0) {
        close(bd_dispatch_err);
        bd_dispatch_err = -1;
    }
}

/* Reserve space for a direct pipe read.  Consumed bytes stay in place until
 * compaction is necessary; this avoids a memmove for every returned line. */
static int bd_dispatch_reserve(size_t extra) {
    if (extra == 0) return 0;
    if (extra > BD_DISPATCH_MAX_LINE) return -1;
    if (bd_dispatch_start > 0 &&
        (bd_dispatch_pending_len > BD_DISPATCH_MAX_LINE - extra ||
         extra > bd_dispatch_pending_cap - bd_dispatch_pending_len)) {
        size_t remaining = bd_dispatch_pending_len - bd_dispatch_start;
        memmove(bd_dispatch_pending, bd_dispatch_pending + bd_dispatch_start, remaining);
        bd_dispatch_pending_len = remaining;
        bd_dispatch_scan -= bd_dispatch_start;
        bd_dispatch_start = 0;
    }
    if (bd_dispatch_pending_len > BD_DISPATCH_MAX_LINE - extra) return -1;
    size_t needed = bd_dispatch_pending_len + extra;
    if (needed > bd_dispatch_pending_cap) {
        size_t next_cap = bd_dispatch_pending_cap ? bd_dispatch_pending_cap : 4096;
        while (next_cap < needed) {
            if (next_cap >= BD_DISPATCH_MAX_LINE || next_cap > BD_DISPATCH_MAX_LINE / 2) {
                next_cap = BD_DISPATCH_MAX_LINE;
                break;
            }
            next_cap *= 2;
        }
        char *next = realloc(bd_dispatch_pending, next_cap);
        if (next == NULL) return -1;
        bd_dispatch_pending = next;
        bd_dispatch_pending_cap = next_cap;
    }
    return 0;
}

static void bd_dispatch_append_error(const char *data, size_t count) {
    size_t room = sizeof(bd_dispatch_error_log) - 1 - bd_dispatch_error_len;
    if (count > room) count = room;
    if (count == 0) return;
    memcpy(bd_dispatch_error_log + bd_dispatch_error_len, data, count);
    bd_dispatch_error_len += count;
    bd_dispatch_error_log[bd_dispatch_error_len] = '\0';
}

static void bd_dispatch_drain_fd(int fd) {
    if (fd < 0) return;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return;
    char chunk[4096];
    for (int iteration = 0; iteration < 64; iteration++) {
        ssize_t count = read(fd, chunk, sizeof(chunk));
        if (count > 0) {
            if (fd == bd_dispatch_err) bd_dispatch_append_error(chunk, (size_t)count);
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        break;
    }
}

static int bd_dispatch_reap_until(int64_t deadline) {
    if (bd_dispatch_pid <= 0) return 1;
    (void)kill(bd_dispatch_pid, SIGKILL);
    for (;;) {
        int status = 0;
        pid_t result = waitpid(bd_dispatch_pid, &status, WNOHANG);
        if (result == bd_dispatch_pid || (result < 0 && errno == ECHILD)) return 1;
        if (result < 0 && errno != EINTR) return 0;
        int64_t now = bd_dispatch_monotonic_ns();
        if (now < 0 || now >= deadline) return 0;
        usleep(1000);
    }
}

static int bd_dispatch_kill_and_reap(void) {
    int64_t started = bd_dispatch_monotonic_ns();
    return bd_dispatch_reap_until(started < 0 ? 0 : started + 1000000000);
}

int64_t blooddrive_dispatch_start(const char *binary, const char *config,
                                  int headless, const char *state_path, int64_t timeout_ms) {
    if (binary == NULL || state_path == NULL) return -1;
    int64_t started = bd_dispatch_monotonic_ns();
    if (started < 0) return -1;
    int64_t deadline = started + (timeout_ms > 0 ? timeout_ms : 0) * 1000000;
    struct sigaction ignore;
    memset(&ignore, 0, sizeof(ignore));
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    (void)sigaction(SIGPIPE, &ignore, NULL);
    if (bd_dispatch_pid > 0 && bd_dispatch_in < 0) {
        /* A previous close timed out after closing the input pipe.  Do not
         * reuse that child with a missing request channel. */
        int reaped = bd_dispatch_reap_until(deadline);
        bd_dispatch_close_fds();
        if (reaped) bd_dispatch_pid = -1;
        else return -1;
    }
    if (bd_dispatch_pid > 0) {
        int status = 0;
        pid_t result;
        for (;;) {
            result = waitpid(bd_dispatch_pid, &status, WNOHANG);
            if (result < 0 && errno == EINTR) {
                int64_t now = bd_dispatch_monotonic_ns();
                if (now < 0 || now >= deadline) return -1;
                continue;
            }
            break;
        }
        if (result == 0) return 0; /* reuse the resident child */
        int reaped = 1;
        if (result < 0 && errno != ECHILD) reaped = bd_dispatch_reap_until(deadline);
        bd_dispatch_close_fds();
        if (reaped) bd_dispatch_pid = -1;
        else return -1;
    }
    int64_t now = bd_dispatch_monotonic_ns();
    if (now < 0 || now >= deadline) return -1;
    int input_pipe[2] = {-1, -1}, output_pipe[2] = {-1, -1}, error_pipe[2] = {-1, -1};
    if (pipe2(input_pipe, O_CLOEXEC) != 0 || pipe2(output_pipe, O_CLOEXEC) != 0 ||
        pipe2(error_pipe, O_CLOEXEC) != 0) {
        if (input_pipe[0] >= 0) { close(input_pipe[0]); close(input_pipe[1]); }
        if (output_pipe[0] >= 0) { close(output_pipe[0]); close(output_pipe[1]); }
        if (error_pipe[0] >= 0) { close(error_pipe[0]); close(error_pipe[1]); }
        return -1;
    }
    pid_t pid = fork();
    if (pid == 0) {
        (void)dup2(input_pipe[0], STDIN_FILENO);
        (void)dup2(output_pipe[1], STDOUT_FILENO);
        (void)dup2(error_pipe[1], STDERR_FILENO);
        for (int i = 0; i < 2; i++) {
            if (input_pipe[i] > 2) close(input_pipe[i]);
            if (output_pipe[i] > 2) close(output_pipe[i]);
            if (error_pipe[i] > 2) close(error_pipe[i]);
        }
        if (setenv("BLOODDRIVE_MCP_STATE_PATH", state_path, 1) != 0) _exit(127);
        char *argv[6];
        int argc = 0;
        argv[argc++] = (char *)binary;
        if (config != NULL) { argv[argc++] = "--config"; argv[argc++] = (char *)config; }
        argv[argc++] = "mcp";
        if (headless) argv[argc++] = "--headless";
        argv[argc] = NULL;
        execvp(binary, argv);
        _exit(127);
    }
    if (pid < 0) {
        for (int i = 0; i < 2; i++) {
            close(input_pipe[i]); close(output_pipe[i]); close(error_pipe[i]);
        }
        return -1;
    }
    close(input_pipe[0]);
    close(output_pipe[1]);
    close(error_pipe[1]);
    bd_dispatch_pid = pid;
    bd_dispatch_in = input_pipe[1];
    bd_dispatch_out = output_pipe[0];
    bd_dispatch_err = error_pipe[0];
    int input_flags = fcntl(bd_dispatch_in, F_GETFL, 0);
    if (input_flags < 0 || fcntl(bd_dispatch_in, F_SETFL, input_flags | O_NONBLOCK) < 0) {
        int reaped = bd_dispatch_reap_until(deadline);
        bd_dispatch_close_fds();
        if (reaped) bd_dispatch_pid = -1;
        return -1;
    }
    return 1;
}

int64_t blooddrive_dispatch_write(const uint8_t *data, int64_t len, int64_t timeout_ms) {
    if (bd_dispatch_in < 0 || data == NULL || len < 0) return -1;
    int64_t started = bd_dispatch_monotonic_ns();
    if (started < 0) return -1;
    int64_t deadline = started + (timeout_ms > 0 ? timeout_ms : 0) * 1000000;
    int64_t written = 0;
    while (written < len) {
        int64_t now = bd_dispatch_monotonic_ns();
        if (now < 0) return -1;
        if (now >= deadline) return -2;
        int remaining = bd_dispatch_poll_ms(deadline, now);
        if (remaining <= 0) return -2;
        struct pollfd fds[2] = {
            {.fd = bd_dispatch_in, .events = POLLOUT, .revents = 0},
            {.fd = bd_dispatch_err, .events = POLLIN, .revents = 0},
        };
        int ready = poll(fds, 2, remaining);
        if (ready < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (ready == 0) return -2;
        if (fds[1].revents != 0) {
            char error_chunk[4096];
            ssize_t error_count = read(bd_dispatch_err, error_chunk, sizeof(error_chunk));
            if (error_count > 0) bd_dispatch_append_error(error_chunk, (size_t)error_count);
            if (error_count == 0 || (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                bd_dispatch_close_error_fd();
            }
        }
        if (fds[0].revents == 0) continue;
        ssize_t n = write(bd_dispatch_in, data + written, (size_t)(len - written));
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n <= 0) return -1;
        written += n;
    }
    return written;
}

int64_t blooddrive_dispatch_read_line(char *dst, int64_t cap, int64_t timeout_ms) {
    if (bd_dispatch_overflow) return -3;
    if (dst == NULL || cap <= 0 || bd_dispatch_out < 0) return -1;
    int64_t started = bd_dispatch_monotonic_ns();
    if (started < 0) return -1;
    int64_t deadline = started + (timeout_ms > 0 ? timeout_ms : 0) * 1000000;
    for (;;) {
        int64_t now = bd_dispatch_monotonic_ns();
        if (now < 0) return -1;
        if (now >= deadline) return 0;
        for (size_t i = bd_dispatch_scan; i < bd_dispatch_pending_len; i++) {
            if (bd_dispatch_pending[i] == '\n') {
                size_t line_len = i - bd_dispatch_start + 1;
                if (line_len > (size_t)cap) return -2;
                memcpy(dst, bd_dispatch_pending + bd_dispatch_start, line_len);
                bd_dispatch_start = i + 1;
                bd_dispatch_scan = bd_dispatch_start;
                if (bd_dispatch_start == bd_dispatch_pending_len) {
                    bd_dispatch_pending_len = bd_dispatch_start = bd_dispatch_scan = 0;
                }
                return (int64_t)line_len;
            }
        }
        size_t unconsumed = bd_dispatch_pending_len - bd_dispatch_start;
        if (unconsumed >= BD_DISPATCH_MAX_LINE) {
            bd_dispatch_pending_len = bd_dispatch_start = bd_dispatch_scan = 0;
            const char message[] = "full MCP response line exceeds 64 MiB";
            bd_dispatch_append_error(message, sizeof(message) - 1);
            bd_dispatch_overflow = 1;
            return -3;
        }
        bd_dispatch_scan = bd_dispatch_pending_len;
        now = bd_dispatch_monotonic_ns();
        if (now < 0) return -1;
        if (now >= deadline) return 0;
        size_t read_cap = 4096;
        size_t available = BD_DISPATCH_MAX_LINE - unconsumed;
        if (read_cap > available) read_cap = available;
        if (read_cap == 0 || bd_dispatch_reserve(read_cap) != 0) return -1;
        int remaining_ms = bd_dispatch_poll_ms(deadline, now);
        if (remaining_ms <= 0) return 0;
        struct pollfd fds[2] = {
            {.fd = bd_dispatch_out, .events = POLLIN, .revents = 0},
            {.fd = bd_dispatch_err, .events = POLLIN, .revents = 0},
        };
        int ready = poll(fds, 2, remaining_ms);
        if (ready < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (ready == 0) return 0;
        if (fds[1].revents != 0) {
            char error_chunk[4096];
            ssize_t error_count = read(bd_dispatch_err, error_chunk, sizeof(error_chunk));
            if (error_count > 0) bd_dispatch_append_error(error_chunk, (size_t)error_count);
            if (error_count == 0 || (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                bd_dispatch_close_error_fd();
            }
        }
        if (fds[0].revents != 0) {
            ssize_t count = read(bd_dispatch_out, bd_dispatch_pending + bd_dispatch_pending_len,
                                 read_cap);
            if (count < 0) {
                if (errno == EINTR) continue;
                return -1;
            }
            if (count == 0) return 0;
            bd_dispatch_pending_len += (size_t)count;
        }
    }
}

int64_t blooddrive_dispatch_error(char *dst, int64_t cap) {
    if (dst == NULL || cap <= 0) return 0;
    size_t count = bd_dispatch_error_len;
    if (count >= (size_t)cap) count = (size_t)cap - 1;
    memcpy(dst, bd_dispatch_error_log, count);
    dst[count] = '\0';
    return (int64_t)count;
}

static int bd_dispatch_poll_ms(int64_t deadline_ns, int64_t now_ns) {
    int64_t remaining_ns = deadline_ns - now_ns;
    if (remaining_ns <= 0) return 0;
    int64_t remaining_ms = (remaining_ns + 999999) / 1000000;
    if (remaining_ms > INT_MAX) return INT_MAX;
    return (int)remaining_ms;
}

static int64_t bd_dispatch_monotonic_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return -1;
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

int64_t blooddrive_dispatch_close(int64_t timeout_ms) {
    if (bd_dispatch_in >= 0) {
        close(bd_dispatch_in);
        bd_dispatch_in = -1;
    }
    if (bd_dispatch_pid > 0) {
        int64_t started = bd_dispatch_monotonic_ns();
        if (started < 0) {
            int reaped = bd_dispatch_reap_until(0);
            bd_dispatch_close_fds();
            if (reaped) bd_dispatch_pid = -1;
            return reaped ? 0 : -1;
        }
        int64_t deadline = started + (timeout_ms > 0 ? timeout_ms : 0) * 1000000;
        int reaped = 0;
        for (;;) {
            int64_t now = bd_dispatch_monotonic_ns();
            if (now < 0) {
                reaped = bd_dispatch_reap_until(deadline);
                break;
            }
            if (now >= deadline) break;
            bd_dispatch_drain_fd(bd_dispatch_out);
            bd_dispatch_drain_fd(bd_dispatch_err);
            int status = 0;
            pid_t result = waitpid(bd_dispatch_pid, &status, WNOHANG);
            if (result == bd_dispatch_pid || (result < 0 && errno == ECHILD)) {
                reaped = 1;
                break;
            }
            if (result < 0 && errno != EINTR) break;
            int64_t clock_now = bd_dispatch_monotonic_ns();
            if (clock_now < 0) {
                reaped = bd_dispatch_reap_until(deadline);
                break;
            }
            int remaining_ms = bd_dispatch_poll_ms(deadline, clock_now);
            if (remaining_ms <= 0) break;
            struct pollfd fds[2] = {
                {.fd = bd_dispatch_out, .events = POLLIN, .revents = 0},
                {.fd = bd_dispatch_err, .events = POLLIN, .revents = 0},
            };
            (void)poll(fds, 2, remaining_ms > 10 ? 10 : remaining_ms);
        }
        if (!reaped) reaped = bd_dispatch_reap_until(deadline);
        bd_dispatch_close_fds();
        if (reaped) bd_dispatch_pid = -1;
        return reaped ? 0 : -1;
    }
    bd_dispatch_close_fds();
    bd_dispatch_pid = -1;
    return 0;
}

int64_t blooddrive_dispatch_abort(void) {
    int reaped = bd_dispatch_kill_and_reap();
    bd_dispatch_close_fds();
    if (reaped) bd_dispatch_pid = -1;
    return reaped ? 0 : -1;
}

// Optional speed-oriented PNG encoding for desktop frames. zlib is loaded
// dynamically so Blood's existing native build needs no additional link flags.
typedef unsigned long BdPngZULong;
typedef unsigned char BdPngZByte;
static void *bd_png_zlib_handle = NULL;
/* Reusable filtered-row scratch for repeated encodes.  Screenshots re-encode
 * large frames constantly; a cached buffer avoids a multi-megabyte mmap and
 * its page faults per call.  Encoding runs on the capture caller thread only. */
static uint8_t *bd_png_raw = NULL;
static size_t bd_png_raw_cap = 0;
static BdPngZULong (*bd_png_compress_bound)(BdPngZULong);
static int (*bd_png_compress2)(BdPngZByte *, BdPngZULong *, const BdPngZByte *, BdPngZULong, int);
static BdPngZULong (*bd_png_crc32)(BdPngZULong, const BdPngZByte *, unsigned int);
static int (*bd_png_deflate_init2)(z_streamp, int, int, int, int, int, const char *, int);
static int (*bd_png_deflate)(z_streamp, int);
static int (*bd_png_deflate_end)(z_streamp);
static const char *(*bd_png_zlib_version)(void);

static void portal_png_buffers_release(void) {
    free(bd_png_raw);
    bd_png_raw = NULL;
    bd_png_raw_cap = 0;
}

static int bd_png_zlib_load(void) {
    if (bd_png_zlib_handle != NULL) return 1;
    bd_png_zlib_handle = dlopen("libz.so.1", RTLD_NOW | RTLD_LOCAL);
    if (bd_png_zlib_handle == NULL) {
        portal_set_error("zlib unavailable: %s", dlerror());
        return 0;
    }
    *(void **)(&bd_png_compress_bound) = dlsym(bd_png_zlib_handle, "compressBound");
    *(void **)(&bd_png_compress2) = dlsym(bd_png_zlib_handle, "compress2");
    *(void **)(&bd_png_crc32) = dlsym(bd_png_zlib_handle, "crc32");
    *(void **)(&bd_png_deflate_init2) = dlsym(bd_png_zlib_handle, "deflateInit2_");
    *(void **)(&bd_png_deflate) = dlsym(bd_png_zlib_handle, "deflate");
    *(void **)(&bd_png_deflate_end) = dlsym(bd_png_zlib_handle, "deflateEnd");
    *(void **)(&bd_png_zlib_version) = dlsym(bd_png_zlib_handle, "zlibVersion");
    if (bd_png_compress_bound == NULL || bd_png_compress2 == NULL || bd_png_crc32 == NULL ||
        bd_png_deflate_init2 == NULL || bd_png_deflate == NULL || bd_png_deflate_end == NULL ||
        bd_png_zlib_version == NULL) {
        portal_set_error("zlib PNG symbols are unavailable");
        return 0;
    }
    return 1;
}

static void bd_png_be32(uint8_t *dst, uint32_t value) {
    dst[0] = (uint8_t)(value >> 24);
    dst[1] = (uint8_t)(value >> 16);
    dst[2] = (uint8_t)(value >> 8);
    dst[3] = (uint8_t)value;
}

static uint32_t bd_png_crc(const uint8_t *data, size_t count) {
    BdPngZULong crc = bd_png_crc32(0, NULL, 0);
    return (uint32_t)bd_png_crc32(crc, data, (unsigned int)count);
}

#if defined(__SSE2__)
static inline __m128i bd_png_pack_rgb4(const uint8_t *p) {
    const uint32_t w0 = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                        ((uint32_t)p[2] << 16) | ((uint32_t)p[4] << 24);
    const uint32_t w1 = (uint32_t)p[5] | ((uint32_t)p[6] << 8) |
                        ((uint32_t)p[8] << 16) | ((uint32_t)p[9] << 24);
    const uint32_t w2 = (uint32_t)p[10] | ((uint32_t)p[12] << 8) |
                        ((uint32_t)p[13] << 16) | ((uint32_t)p[14] << 24);
    return _mm_setr_epi32((int)w0, (int)w1, (int)w2, 0);
}

static inline __m128i bd_png_pack_sub_predictor(const uint8_t *p) {
    uint8_t bytes[16] = {
        p[-4], p[-3], p[-2],
        p[0], p[1], p[2],
        p[4], p[5], p[6],
        p[8], p[9], p[10],
        0, 0, 0, 0,
    };
    return _mm_loadu_si128((const __m128i *)bytes);
}

static inline __m128i bd_png_pack_first_sub_predictor(const uint8_t *p) {
    uint8_t bytes[16] = {
        0, 0, 0,
        p[0], p[1], p[2],
        p[4], p[5], p[6],
        p[8], p[9], p[10],
        0, 0, 0, 0,
    };
    return _mm_loadu_si128((const __m128i *)bytes);
}

static inline __m128i bd_png_first_rgba_sub_predictor(const uint8_t *p) {
    const uint32_t w1 = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                        ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    const uint32_t w2 = (uint32_t)p[4] | ((uint32_t)p[5] << 8) |
                        ((uint32_t)p[6] << 16) | ((uint32_t)p[7] << 24);
    const uint32_t w3 = (uint32_t)p[8] | ((uint32_t)p[9] << 8) |
                        ((uint32_t)p[10] << 16) | ((uint32_t)p[11] << 24);
    return _mm_setr_epi32(0, (int)w1, (int)w2, (int)w3);
}
#endif

// Filter one opaque RGB scanline from packed RGBA pixels.  The first row uses
// Sub (left) prediction and later rows use Up prediction.  SSE2 packs four
// pixels into twelve RGB bytes and stores exactly those twelve bytes.
static void bd_png_filter_opaque_row(uint8_t *row, const uint8_t *curr,
                                     const uint8_t *prev, uint32_t width,
                                     int first_row) {
    const size_t row_bytes = (size_t)width * 3u;
    row[0] = first_row ? 1 : 2;
#if defined(__SSE2__)
    size_t i = 0;
    const uint8_t *src = curr;
    const uint8_t *up = first_row ? curr : prev;
    for (; i + 12 <= row_bytes; i += 12, src += 16, up += 16) {
        const __m128i current = bd_png_pack_rgb4(src);
        const __m128i predictor = first_row ?
            (i == 0 ? bd_png_pack_first_sub_predictor(src) : bd_png_pack_sub_predictor(src)) :
            bd_png_pack_rgb4(up);
        const __m128i filtered = _mm_sub_epi8(current, predictor);
        _mm_storel_epi64((__m128i *)(row + 1 + i), filtered);
        _mm_storeu_si32(row + 1 + i + 8, _mm_srli_si128(filtered, 8));
    }
    for (; i < row_bytes; ++i) {
        const size_t pixel = i / 3u;
        const size_t channel = i % 3u;
        const uint8_t *pixel_src = curr + pixel * 4u + channel;
        const uint8_t predictor = first_row ?
            (pixel > 0 ? pixel_src[-4] : 0) : prev[pixel * 4u + channel];
        row[1 + i] = (uint8_t)(*pixel_src - predictor);
    }
#else
    for (uint32_t x = 0; x < width; ++x) {
        const uint8_t *src = curr + (size_t)x * 4u;
        const uint8_t *left = x > 0 ? src - 4 : NULL;
        const uint8_t *up = first_row ? NULL : prev + (size_t)x * 4u;
        for (size_t c = 0; c < 3; ++c) {
            const uint8_t predictor = first_row ? (left != NULL ? left[c] : 0) : up[c];
            row[1 + (size_t)x * 3u + c] = (uint8_t)(src[c] - predictor);
        }
    }
#endif
}

static int bd_png_compress_filtered(uint8_t *dst, BdPngZULong *compressed_len,
                                    const uint8_t *raw, BdPngZULong raw_size, BdPngZULong cap) {
    z_stream stream;
    memset(&stream, 0, sizeof(stream));
    stream.next_in = (BdPngZByte *)raw;
    stream.avail_in = (uInt)raw_size;
    stream.next_out = dst;
    stream.avail_out = (uInt)cap;
    /* Screenshots are large and latency-sensitive, so compression runs at
     * level 1 with a generous window. Measured on a real 6432x2560 portal
     * frame, Z_DEFAULT_STRATEGY beats Z_HUFFMAN_ONLY (181ms vs 244ms p50)
     * because the filtered rows carry long runs that string matching
     * exploits; Z_FILTERED and a larger memory level tied or lost. */
    int rc = bd_png_deflate_init2(&stream, 1, Z_DEFLATED, MAX_WBITS, 8, Z_DEFAULT_STRATEGY,
                                  bd_png_zlib_version(), (int)sizeof(stream));
    if (rc != Z_OK) return rc;
    for (;;) {
        rc = bd_png_deflate(&stream, Z_FINISH);
        if (rc == Z_STREAM_END) break;
        if (rc != Z_OK) {
            (void)bd_png_deflate_end(&stream);
            return rc;
        }
    }
    *compressed_len = stream.total_out;
    return bd_png_deflate_end(&stream);
}

int64_t blooddrive_png_bound(uint64_t raw_size) {
    if (!bd_png_zlib_load() || raw_size > (uint64_t)ULONG_MAX) return -1;
    int64_t result = (int64_t)(bd_png_compress_bound((BdPngZULong)raw_size) + 57);
    return result;
}

static int64_t bd_png_encode_rgba_inner(const uint8_t *pixels, size_t pixels_len,
                                        uint32_t width, uint32_t height,
                                        uint8_t *dst, size_t dst_len, int64_t cap) {
    uint64_t expected = (uint64_t)width * (uint64_t)height * 4;
    if (pixels == NULL || dst == NULL || width == 0 || height == 0 || cap < 0 ||
        pixels_len != expected || dst_len < (uint64_t)cap) return -1;
    if (!bd_png_zlib_load()) return -1;
    uint64_t pixels_count = (uint64_t)width * (uint64_t)height;
    // Screenshots are overwhelmingly opaque and the scan runs once per
    // encode.  SSE2 checks the four alpha bytes (positions 3, 7, 11, 15) of
    // every 16-byte load; the scalar tail covers the remainder.
    int opaque = 1;
#if defined(__SSE2__)
    {
        const __m128i alpha_target = _mm_set1_epi8((char)0xFF);
        uint64_t bytes = pixels_count * 4u;
        uint64_t i = 0;
        for (; i + 16 <= bytes; i += 16) {
            __m128i chunk = _mm_loadu_si128((const __m128i *)(pixels + i));
            // movemask yields one bit per byte; the alpha lanes sit at 3, 7,
            // 11 and 15, so only the low 16 bits of the mask can be set.
            unsigned alpha_mask = _mm_movemask_epi8(_mm_cmpeq_epi8(chunk, alpha_target)) & 0xFFFFu;
            if ((alpha_mask & 0x8888u) != 0x8888u) {
                opaque = 0;
                break;
            }
        }
        for (; i + 4 <= bytes; i += 4) {
            if (pixels[i + 3] != 255) {
                opaque = 0;
                break;
            }
        }
    }
#else
    for (uint64_t i = 0; i < pixels_count; i++) {
        if (pixels[i * 4 + 3] != 255) {
            opaque = 0;
            break;
        }
    }
#endif
    size_t channels = opaque ? 3 : 4;
    uint64_t stride = 1 + (uint64_t)width * channels;
    uint64_t raw_size = stride * (uint64_t)height;
    if (raw_size > (uint64_t)ULONG_MAX || raw_size > (uint64_t)SIZE_MAX || cap < 57) return -1;
    if (bd_png_raw == NULL || bd_png_raw_cap < raw_size) {
        uint8_t *grown = (uint8_t *)realloc(bd_png_raw, (size_t)raw_size);
        if (grown == NULL) return -1;
        bd_png_raw = grown;
        bd_png_raw_cap = raw_size;
    }
    uint8_t *raw = bd_png_raw;
    if (!opaque) {
#if defined(__SSE2__)
        for (uint32_t y = 0; y < height; y++) {
            uint8_t *row = raw + (size_t)y * stride;
            row[0] = y == 0 ? 1 : 2;
            const uint8_t *curr = pixels + (size_t)y * width * 4;
            const uint8_t *prev = y > 0 ? curr - (size_t)width * 4 : NULL;
            size_t row_bytes = (size_t)width * channels;
            size_t i = 0;
            for (; i + 16 <= row_bytes; i += 16) {
                __m128i current = _mm_loadu_si128((const __m128i *)(curr + i));
                __m128i predictor;
                if (y == 0) {
                    predictor = i == 0 ? bd_png_first_rgba_sub_predictor(curr) :
                                _mm_loadu_si128((const __m128i *)(curr + i - 4));
                } else {
                    predictor = _mm_loadu_si128((const __m128i *)(prev + i));
                }
                _mm_storeu_si128((__m128i *)(row + 1 + i), _mm_sub_epi8(current, predictor));
            }
            for (; i < row_bytes; i++) {
                uint8_t predictor = y == 0 ? (i >= 4 ? curr[i - 4] : 0) : prev[i];
                row[1 + i] = (uint8_t)(curr[i] - predictor);
            }
        }
#else
        for (uint32_t y = 0; y < height; y++) {
            uint8_t *row = raw + (size_t)y * stride;
            row[0] = y == 0 ? 1 : 2;
            for (uint32_t x = 0; x < width; x++) {
                const uint8_t *src = pixels + ((size_t)y * width + x) * 4;
                const uint8_t *left = x > 0 ? src - 4 : NULL;
                const uint8_t *up = y > 0 ? src - (size_t)width * 4 : NULL;
                for (size_t c = 0; c < channels; c++) {
                    uint8_t predictor = y == 0 ? (left != NULL ? left[c] : 0) : up[c];
                    row[1 + (size_t)x * channels + c] = (uint8_t)(src[c] - predictor);
                }
            }
        }
#endif
    } else {
        for (uint32_t y = 0; y < height; y++) {
            uint8_t *row = raw + (size_t)y * stride;
            const uint8_t *curr = pixels + (size_t)y * width * 4;
            const uint8_t *prev = y > 0 ? curr - (size_t)width * 4 : NULL;
            bd_png_filter_opaque_row(row, curr, prev, width, y == 0);
        }
    }
    BdPngZULong compressed_len = (BdPngZULong)(cap - 57);
    /* Deflate directly into the IDAT payload.  The final 16 bytes remain
     * available for the IDAT CRC and the fixed IEND chunk. */
    int rc = bd_png_compress_filtered(dst + 41, &compressed_len, raw,
                                      (BdPngZULong)raw_size, (BdPngZULong)(cap - 57));
    if (rc != 0) return -1;
    if ((uint64_t)compressed_len > (uint64_t)cap - 57) return -2;
    /* Emit signature, IHDR, IDAT length/type, CRC and IEND around the
     * already-positioned zlib stream. */
    static const uint8_t signature[8] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
    memcpy(dst, signature, 8);
    bd_png_be32(dst + 8, 13);
    memcpy(dst + 12, "IHDR", 4);
    bd_png_be32(dst + 16, width);
    bd_png_be32(dst + 20, height);
    dst[24] = 8;
    dst[25] = opaque ? 2 : 6;
    dst[26] = dst[27] = dst[28] = 0;
    bd_png_be32(dst + 29, bd_png_crc(dst + 12, 17));
    bd_png_be32(dst + 33, (uint32_t)compressed_len);
    memcpy(dst + 37, "IDAT", 4);
    bd_png_be32(dst + 41 + compressed_len, bd_png_crc(dst + 37, (size_t)compressed_len + 4));
    uint8_t *iend = dst + 45 + compressed_len;
    memset(iend, 0, 4);
    memcpy(iend + 4, "IEND", 4);
    bd_png_be32(iend + 8, 0xae426082);
    return (int64_t)(57 + compressed_len);
}

// Public entry with stage timing around the encoder; the inner function keeps
// the validation and PNG assembly untouched.
int64_t blooddrive_png_encode_rgba(const uint8_t *pixels, size_t pixels_len,
                                   uint32_t width, uint32_t height,
                                   uint8_t *dst, size_t dst_len, int64_t cap) {
    int timing = bd_timing_enabled();
    double started = bd_now_ms();
    int64_t got = bd_png_encode_rgba_inner(pixels, pixels_len, width, height, dst, dst_len, cap);
    if (timing) bd_timing_done("png_encode", started);
    return got;
}
