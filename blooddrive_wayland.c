// blooddrive_wayland.c — C shim for the BloodDrive Wayland backend.
//
// Extern-service surface for `desktop_wayland.blood` (namespace
// blooddrive.desktop, extern service WaylandSys):
//
//   blooddrive_wl_outputs(dst, cap)
//       Enumerates wl_output + zxdg_output_v1 and serializes one record per
//       output: "name\x1flx\x1fly\x1flw\x1flh\x1fnative_w\x1fnative_h\x1finteger_scale",
//       records separated by \x1e. Returns bytes written, or negative on error.
//   blooddrive_wl_error(dst, cap)
//       Copies the last error string (NUL-terminated), returns its length.
//   blooddrive_wl_capture_output(name, dst, cap)
//       Captures one output (name NULL/empty = first) via the wlroots
//       zwlr_screencopy shm protocol into tightly packed RGBA8 (stride w*4).
//       Returns bytes written (w*h*4), or negative on error.
//   blooddrive_wl_foreground()
//       XWayland EWMH: the _NET_ACTIVE_WINDOW window id (0 when none).
//   blooddrive_wl_window_title(win, dst, cap)
//       _NET_WM_NAME / WM_NAME of a window as NUL-terminated UTF-8.
//
// One Wayland/X11 connection per call (mirrors desktop_x11.blood's phase-1
// pattern; persistent connections land with the daemon phase). The capture
// path is the wlroots zwlr_screencopy shm pool — the protocol `grim` speaks,
// with no external binary: Sway, Hyprland and Niri implement it. GNOME/Mutter
// and KWin do not, so the Blood layer falls back to the documented ScreenCast
// portal seam / spectacle / X11 capture.
//
// Raw libwayland-client API only (core protocols use the generated headers;
// the unstable protocols below are described by hand with wl_interface /
// wl_message). Request opcodes and event orders follow the canonical
// protocol XML: zxdg-output (wayland-protocols) puts destroy first and
// get_xdg_output second with signature "no"; wlroots' zwlr_screencopy uses
// the zwlr_ prefix, capture_output(frame new_id, overlay_cursor int, output
// object), and a three-uint ready event. Mutter rejects a request that shares
// a flush batch with the bind of the object it references, so enumeration
// roundtrips between binding and attaching.

#define _GNU_SOURCE

#include <wayland-client.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>

#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>

#define BD_MAX_GLOBALS 64
#define BD_MAX_OUTPUTS 16
#define BD_ROUNDTRIP_MS 3000
#define BD_CAPTURE_MS 5000
#define BD_MAX_PIXELS (((size_t)1) << 30)

// --- last error (single-threaded phase-1 shim) ---

static char bd_last_error[256];

static void bd_set_error(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(bd_last_error, sizeof(bd_last_error), fmt, ap);
    va_end(ap);
}

// =====================================================================
// Hand-described unstable protocol interfaces.
// =====================================================================

// --- zxdg_output_v1 (xdg-output-unstable-v1) ---
// Events in canonical order: logical_position, logical_size, done, name,
// description. One request: destroy.
static const struct wl_message zxdg_output_v1_methods[] = {
    { "destroy", "", NULL },
};
static const struct wl_interface *zxdg_output_v1_event_types[] = {
    NULL, NULL, // logical_position (ii)
    NULL, NULL, // logical_size (ii)
    NULL,       // done ()
    NULL,       // name (s)
    NULL,       // description (s)
};
static const struct wl_message zxdg_output_v1_events[] = {
    { "logical_position", "ii", zxdg_output_v1_event_types },
    { "logical_size", "ii", zxdg_output_v1_event_types },
    { "done", "", zxdg_output_v1_event_types },
    { "name", "s", zxdg_output_v1_event_types },
    { "description", "s", zxdg_output_v1_event_types },
};
static const struct wl_interface zxdg_output_v1_iface = {
    "zxdg_output_v1", 1, 1, zxdg_output_v1_methods, 5, zxdg_output_v1_events,
};

// --- zxdg_output_manager_v1 ---
// Canonical request order: destroy (0), get_xdg_output (1). get_xdg_output
// signature "no": (id new_id zxdg_output_v1, output object wl_output).
static const struct wl_interface *zxdg_mgr_types[] = {
    &zxdg_output_v1_iface, // get_xdg_output id (new_id)
    &wl_output_interface,  // get_xdg_output output (object)
    NULL,                  // destroy (no args)
};
static const struct wl_message zxdg_output_manager_methods[] = {
    { "destroy", "", zxdg_mgr_types },
    { "get_xdg_output", "no", zxdg_mgr_types },
};
static struct wl_interface zxdg_output_manager_iface = {
    "zxdg_output_manager_v1", 3, 2, zxdg_output_manager_methods, 0, NULL,
};

// --- zwlr_screencopy_frame_v1 (wlr-screencopy-unstable-v1) ---
// Events in canonical order: buffer, flags, ready, failed, damage,
// linux_dmabuf, buffer_done. Requests: copy (0), destroy (1),
// copy_with_damage (2).
static const struct wl_interface *frame_req_types[] = {
    &wl_buffer_interface, // copy buffer (object)
    NULL,                 // destroy (no args)
    &wl_buffer_interface, // copy_with_damage buffer (object)
};
static const struct wl_message zwlr_frame_methods[] = {
    { "copy", "o", frame_req_types },
    { "destroy", "", frame_req_types },
    { "copy_with_damage", "o", frame_req_types },
};
static const struct wl_interface *frame_event_types[] = {
    NULL, NULL, NULL, NULL, // buffer (uuuu)
    NULL,                   // flags (u)
    NULL, NULL, NULL,       // ready (uuu)
    NULL,                   // failed ()
    NULL, NULL, NULL, NULL, // damage (uuuu)
    NULL, NULL, NULL,       // linux_dmabuf (uuu)
    NULL,                   // buffer_done ()
};
static const struct wl_message zwlr_frame_events[] = {
    { "buffer", "uuuu", frame_event_types },
    { "flags", "u", frame_event_types },
    { "ready", "uuu", frame_event_types },
    { "failed", "", frame_event_types },
    { "damage", "uuuu", frame_event_types },
    { "linux_dmabuf", "uuu", frame_event_types },
    { "buffer_done", "", frame_event_types },
};
static const struct wl_interface zwlr_screencopy_frame_iface = {
    "zwlr_screencopy_frame_v1", 3, 3, zwlr_frame_methods, 7, zwlr_frame_events,
};

// --- zwlr_screencopy_manager_v1 ---
// Requests: capture_output (0), capture_output_region (1), destroy (2).
// capture_output(frame new_id, overlay_cursor int, output object) = "nio".
static const struct wl_interface *screencopy_mgr_types[] = {
    &zwlr_screencopy_frame_iface, // capture_output frame (new_id)
    NULL,                          // capture_output overlay_cursor (int)
    &wl_output_interface,         // capture_output output (object)
    &zwlr_screencopy_frame_iface, // capture_output_region frame (new_id)
    NULL,                          // capture_output_region overlay_cursor (int)
    &wl_output_interface,         // capture_output_region output (object)
    NULL, NULL, NULL, NULL,       // capture_output_region x,y,width,height (ints)
    NULL,                          // destroy (no args)
};
static const struct wl_message zwlr_screencopy_manager_methods[] = {
    { "capture_output", "nio", screencopy_mgr_types },
    { "capture_output_region", "nioiiiii", screencopy_mgr_types },
    { "destroy", "", screencopy_mgr_types },
};
static struct wl_interface zwlr_screencopy_manager_iface = {
    "zwlr_screencopy_manager_v1", 3, 3, zwlr_screencopy_manager_methods, 0, NULL,
};

// =====================================================================
// Connection context.
// =====================================================================

struct bd_global {
    uint32_t name;
    char iface[96];
    uint32_t version;
};

struct bd_output {
    uint32_t reg_name;
    struct wl_output *output;
    struct wl_proxy *xdg;
    char name[128];
    int32_t lx, ly, lw, lh;   // logical bounds (xdg-output)
    uint32_t mode_w, mode_h;  // current wl_output mode (physical pixels)
    int has_mode;
    int32_t scale;            // wl_output integer scale event
    int32_t transform;
};

struct bd_ctx {
    struct wl_display *display;
    struct wl_registry *registry;
    int synced;
    struct bd_global globals[BD_MAX_GLOBALS];
    int nglobals;
    struct bd_output outs[BD_MAX_OUTPUTS];
    int nouts;
};

// --- listeners ---

static void bd_registry_global(void *data, struct wl_registry *reg, uint32_t name,
                               const char *iface, uint32_t version) {
    (void)reg;
    (void)version;
    struct bd_ctx *ctx = data;
    if (ctx->nglobals < BD_MAX_GLOBALS) {
        struct bd_global *g = &ctx->globals[ctx->nglobals++];
        g->name = name;
        snprintf(g->iface, sizeof(g->iface), "%s", iface);
        g->version = version;
    }
}

static void bd_registry_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)reg;
    struct bd_ctx *ctx = data;
    for (int i = 0; i < ctx->nglobals; i++) {
        if (ctx->globals[i].name == name) {
            ctx->globals[i] = ctx->globals[--ctx->nglobals];
            return;
        }
    }
}

static const struct wl_registry_listener bd_registry_listener = {
    .global = bd_registry_global,
    .global_remove = bd_registry_remove,
};

static struct bd_output *bd_find_output(struct bd_ctx *ctx, struct wl_output *o) {
    for (int i = 0; i < ctx->nouts; i++)
        if (ctx->outs[i].output == o)
            return &ctx->outs[i];
    return NULL;
}

static void bd_output_geometry(void *data, struct wl_output *o, int32_t x, int32_t y,
                               int32_t pw, int32_t ph, int32_t subpixel,
                               const char *make, const char *model, int32_t transform) {
    (void)x; (void)y; (void)pw; (void)ph; (void)subpixel; (void)make; (void)model;
    struct bd_output *out = bd_find_output(data, o);
    if (out)
        out->transform = transform;
}

static void bd_output_mode(void *data, struct wl_output *o, uint32_t flags,
                           int32_t w, int32_t h, int32_t refresh) {
    (void)refresh;
    struct bd_output *out = bd_find_output(data, o);
    // flags bit 0 = current mode.
    if (out && (flags & 1u) && w > 0 && h > 0) {
        out->mode_w = (uint32_t)w;
        out->mode_h = (uint32_t)h;
        out->has_mode = 1;
    }
}

static void bd_output_done(void *data, struct wl_output *o) {
    (void)data; (void)o;
}

static void bd_output_scale(void *data, struct wl_output *o, int32_t factor) {
    struct bd_output *out = bd_find_output(data, o);
    if (out && factor > 0)
        out->scale = factor;
}

// wl_output events in canonical order: geometry, mode, done, scale (bound at
// v3; name/description are v4-only and not listened for).
static const struct wl_output_listener bd_output_listener = {
    .geometry = bd_output_geometry,
    .mode = bd_output_mode,
    .done = bd_output_done,
    .scale = bd_output_scale,
};

// zxdg_output_v1 listener (generic proxy: callbacks receive struct wl_proxy *).
// Event order matches zxdg_output_v1_events above.
struct bd_zxdg_listener {
    void (*logical_position)(void *data, struct wl_proxy *o, int32_t x, int32_t y);
    void (*logical_size)(void *data, struct wl_proxy *o, int32_t width, int32_t height);
    void (*done)(void *data, struct wl_proxy *o);
    void (*name)(void *data, struct wl_proxy *o, const char *name);
    void (*description)(void *data, struct wl_proxy *o, const char *description);
};

static struct bd_output *bd_find_xdg(struct bd_ctx *ctx, struct wl_proxy *p) {
    for (int i = 0; i < ctx->nouts; i++)
        if (ctx->outs[i].xdg == p)
            return &ctx->outs[i];
    return NULL;
}

static void bd_xdg_logical_position(void *data, struct wl_proxy *p, int32_t x, int32_t y) {
    struct bd_output *out = bd_find_xdg(data, p);
    if (out) {
        out->lx = x;
        out->ly = y;
    }
}

static void bd_xdg_logical_size(void *data, struct wl_proxy *p, int32_t w, int32_t h) {
    struct bd_output *out = bd_find_xdg(data, p);
    if (out) {
        out->lw = w;
        out->lh = h;
    }
}

static void bd_xdg_done(void *data, struct wl_proxy *p) {
    (void)data; (void)p;
}

static void bd_xdg_name(void *data, struct wl_proxy *p, const char *name) {
    struct bd_output *out = bd_find_xdg(data, p);
    if (out && name)
        snprintf(out->name, sizeof(out->name), "%s", name);
}

static void bd_xdg_description(void *data, struct wl_proxy *p, const char *d) {
    (void)data; (void)p; (void)d;
}

static const struct bd_zxdg_listener bd_xdg_listener = {
    bd_xdg_logical_position, bd_xdg_logical_size, bd_xdg_done,
    bd_xdg_name, bd_xdg_description,
};

static void bd_callback_done(void *data, struct wl_callback *cb, uint32_t time) {
    (void)time;
    struct bd_ctx *ctx = data;
    ctx->synced = 1;
    wl_callback_destroy(cb);
}

static const struct wl_callback_listener bd_callback_listener = {
    .done = bd_callback_done,
};

// --- zwlr_screencopy frame listeners (event order: buffer, flags, ready,
//     failed, damage, linux_dmabuf, buffer_done). ---

struct bd_frame_state {
    uint32_t format, width, height, stride;
    uint32_t flags;        // zwlr_screencopy_frame_v1.flags (y_invert bit)
    int have_buffer;
    int ready;
    int failed;
};

static void bd_frame_buffer_cb(void *data, struct wl_proxy *p, uint32_t format,
                               uint32_t w, uint32_t h, uint32_t stride) {
    (void)p;
    struct bd_frame_state *st = data;
    st->format = format;
    st->width = w;
    st->height = h;
    st->stride = stride;
    st->have_buffer = 1;
}

static void bd_frame_flags_cb(void *data, struct wl_proxy *p, uint32_t flags) {
    (void)p;
    ((struct bd_frame_state *)data)->flags = flags;
}

static void bd_frame_ready_cb(void *data, struct wl_proxy *p, uint32_t sec_hi,
                              uint32_t sec_lo, uint32_t nsec) {
    (void)p; (void)sec_hi; (void)sec_lo; (void)nsec;
    ((struct bd_frame_state *)data)->ready = 1;
}

static void bd_frame_failed_cb(void *data, struct wl_proxy *p) {
    (void)p;
    ((struct bd_frame_state *)data)->failed = 1;
}

static void bd_frame_damage_cb(void *data, struct wl_proxy *p, uint32_t x, uint32_t y,
                               uint32_t w, uint32_t h) {
    (void)data; (void)p; (void)x; (void)y; (void)w; (void)h;
}

static void bd_frame_dmabuf_cb(void *data, struct wl_proxy *p, uint32_t format,
                               uint32_t w, uint32_t h) {
    (void)data; (void)p; (void)format; (void)w; (void)h;
}

static void bd_frame_buffer_done_cb(void *data, struct wl_proxy *p) {
    (void)data; (void)p;
}

struct bd_frame_listener {
    void (*buffer)(void *, struct wl_proxy *, uint32_t, uint32_t, uint32_t, uint32_t);
    void (*flags)(void *, struct wl_proxy *, uint32_t);
    void (*ready)(void *, struct wl_proxy *, uint32_t, uint32_t, uint32_t);
    void (*failed)(void *, struct wl_proxy *);
    void (*damage)(void *, struct wl_proxy *, uint32_t, uint32_t, uint32_t, uint32_t);
    void (*linux_dmabuf)(void *, struct wl_proxy *, uint32_t, uint32_t, uint32_t);
    void (*buffer_done)(void *, struct wl_proxy *);
};

static const struct bd_frame_listener bd_frame_listener = {
    .buffer = bd_frame_buffer_cb,
    .flags = bd_frame_flags_cb,
    .ready = bd_frame_ready_cb,
    .failed = bd_frame_failed_cb,
    .damage = bd_frame_damage_cb,
    .linux_dmabuf = bd_frame_dmabuf_cb,
    .buffer_done = bd_frame_buffer_done_cb,
};

// =====================================================================
// Context helpers.
// =====================================================================

static struct bd_ctx *bd_ctx_new(void) {
    struct bd_ctx *ctx = calloc(1, sizeof(struct bd_ctx));
    if (!ctx) {
        bd_set_error("out of memory");
        return NULL;
    }
    ctx->display = wl_display_connect(NULL);
    if (!ctx->display) {
        bd_set_error("no Wayland compositor (WAYLAND_DISPLAY/XDG_RUNTIME_DIR unset or unreachable)");
        free(ctx);
        return NULL;
    }
    ctx->registry = wl_display_get_registry(ctx->display);
    if (!ctx->registry) {
        bd_set_error("wl_display_get_registry failed");
        wl_display_disconnect(ctx->display);
        free(ctx);
        return NULL;
    }
    wl_registry_add_listener(ctx->registry, &bd_registry_listener, ctx);
    return ctx;
}

static void bd_ctx_free(struct bd_ctx *ctx) {
    if (!ctx)
        return;
    for (int i = 0; i < ctx->nouts; i++) {
        if (ctx->outs[i].xdg)
            wl_proxy_marshal((struct wl_proxy *)ctx->outs[i].xdg, 0, NULL); // destroy
        if (ctx->outs[i].output)
            wl_proxy_marshal((struct wl_proxy *)ctx->outs[i].output, 0, NULL); // release
    }
    if (ctx->display)
        wl_display_disconnect(ctx->display);
    free(ctx);
}

static struct bd_global *bd_find_global(struct bd_ctx *ctx, const char *iface) {
    for (int i = 0; i < ctx->nglobals; i++)
        if (strcmp(ctx->globals[i].iface, iface) == 0)
            return &ctx->globals[i];
    return NULL;
}

static struct wl_proxy *bd_bind_xdg_manager(struct bd_ctx *ctx) {
    struct bd_global *g = bd_find_global(ctx, "zxdg_output_manager_v1");
    if (!g)
        return NULL;
    zxdg_output_manager_iface.version = g->version < 3 ? g->version : 3;
    return wl_proxy_marshal_constructor((struct wl_proxy *)ctx->registry,
                                        0 /* wl_registry.bind */,
                                        &zxdg_output_manager_iface,
                                        g->name, "zxdg_output_manager_v1",
                                        zxdg_output_manager_iface.version, NULL);
}

// Bind every wl_output global (no xdg attach yet).
static void bd_bind_outputs(struct bd_ctx *ctx) {
    for (int i = 0; i < ctx->nglobals && ctx->nouts < BD_MAX_OUTPUTS; i++) {
        struct bd_global *g = &ctx->globals[i];
        if (strcmp(g->iface, "wl_output") != 0)
            continue;
        struct bd_output *out = &ctx->outs[ctx->nouts++];
        memset(out, 0, sizeof(*out));
        out->reg_name = g->name;
        out->scale = 1;
        snprintf(out->name, sizeof(out->name), "output-%u", g->name);
        uint32_t v = g->version < 3 ? g->version : 3;
        out->output = wl_registry_bind(ctx->registry, g->name, &wl_output_interface, v);
        wl_output_add_listener(out->output, &bd_output_listener, ctx);
    }
}

// get_xdg_output for every bound output (opcode 1 in Mutter's canonical
// order). Must run in its own flush batch — Mutter rejects a request that
// shares a batch with the bind of the object it references.
static void bd_attach_xdg_outputs(struct bd_ctx *ctx, struct wl_proxy *mgr) {
    if (!mgr)
        return;
    for (int i = 0; i < ctx->nouts; i++) {
        struct bd_output *out = &ctx->outs[i];
        if (out->xdg)
            continue;
        out->xdg = wl_proxy_marshal_constructor(mgr, 1 /* get_xdg_output */,
                                                &zxdg_output_v1_iface,
                                                NULL /* id new_id */, out->output, NULL);
        if (out->xdg)
            wl_proxy_add_listener(out->xdg, (void (**)(void))&bd_xdg_listener, ctx);
    }
}

static int bd_elapsed_ms(const struct timespec *start) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int)((now.tv_sec - start->tv_sec) * 1000 +
                 (now.tv_nsec - start->tv_nsec) / 1000000);
}

// Blocks until the sync callback fired (events dispatched), bounded by
// timeout_ms. poll + wl_display_dispatch keeps a stalled compositor from
// hanging the call (upstream OutputWatcher's 3s guard).
static int bd_roundtrip(struct bd_ctx *ctx, int timeout_ms) {
    ctx->synced = 0;
    struct wl_callback *cb = wl_display_sync(ctx->display);
    if (!cb) {
        bd_set_error("wl_display_sync failed");
        return -1;
    }
    wl_callback_add_listener(cb, &bd_callback_listener, ctx);
    wl_display_flush(ctx->display);
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    int fd = wl_display_get_fd(ctx->display);
    for (;;) {
        wl_display_dispatch_pending(ctx->display);
        if (ctx->synced)
            return 0;
        int remaining = timeout_ms - bd_elapsed_ms(&start);
        if (remaining <= 0) {
            bd_set_error("Wayland roundtrip did not answer within %dms", timeout_ms);
            return -1;
        }
        struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
        int r = poll(&pfd, 1, remaining);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            bd_set_error("Wayland poll: %s", strerror(errno));
            return -1;
        }
        wl_display_dispatch(ctx->display);
    }
}

// Waits until *flag is set, dispatching events, bounded by timeout_ms.
static int bd_wait_flag(struct bd_ctx *ctx, const int *flag, int timeout_ms) {
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    int fd = wl_display_get_fd(ctx->display);
    for (;;) {
        if (*flag)
            return 0;
        wl_display_dispatch_pending(ctx->display);
        if (*flag)
            return 0;
        int remaining = timeout_ms - bd_elapsed_ms(&start);
        if (remaining <= 0)
            return -1;
        struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
        int r = poll(&pfd, 1, remaining);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        wl_display_dispatch(ctx->display);
    }
}

// Native pixel size of an output: the current mode when sent, else logical
// size * integer scale; quarter-turn transforms swap width and height (the
// wl_output modes are untransformed, mirroring upstream LogicalOutput).
static void bd_output_native(struct bd_output *out, uint32_t *w, uint32_t *h) {
    uint32_t nw, nh;
    if (out->has_mode) {
        nw = out->mode_w;
        nh = out->mode_h;
    } else {
        int32_t s = out->scale > 0 ? out->scale : 1;
        nw = (uint32_t)(out->lw * s);
        nh = (uint32_t)(out->lh * s);
    }
    if (out->transform == 1 || out->transform == 3 ||
        out->transform == 5 || out->transform == 7) {
        uint32_t t = nw;
        nw = nh;
        nh = t;
    }
    *w = nw;
    *h = nh;
}

static long bd_serialize_outputs(struct bd_ctx *ctx, char *dst, size_t cap) {
    if (ctx->nouts == 0) {
        bd_set_error("compositor exposed no wl_output global");
        return -1;
    }
    size_t used = 0;
    for (int i = 0; i < ctx->nouts; i++) {
        struct bd_output *out = &ctx->outs[i];
        uint32_t nw, nh;
        bd_output_native(out, &nw, &nh);
        char rec[320];
        int n = snprintf(rec, sizeof(rec),
                         "%s\x1f%d\x1f%d\x1f%d\x1f%d\x1f%u\x1f%u\x1f%d",
                         out->name, out->lx, out->ly, out->lw, out->lh,
                         nw, nh, out->scale);
        if (n < 0 || (size_t)n >= sizeof(rec)) {
            bd_set_error("output record for '%s' too long", out->name);
            return -1;
        }
        size_t need = (size_t)n + (i + 1 < ctx->nouts ? 1 : 0);
        if (used + need > cap) {
            bd_set_error("output buffer too small (%zu < %zu)", cap, used + need);
            return -1;
        }
        memcpy(dst + used, rec, (size_t)n);
        used += (size_t)n;
        if (i + 1 < ctx->nouts)
            dst[used++] = '\x1e';
    }
    return (long)used;
}

// =====================================================================
// Public surface.
// =====================================================================

long blooddrive_wl_outputs(char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) {
        bd_set_error("outputs buffer is empty");
        return -1;
    }
    struct bd_ctx *ctx = bd_ctx_new();
    if (!ctx)
        return -1;
    if (bd_roundtrip(ctx, BD_ROUNDTRIP_MS) != 0) {
        bd_ctx_free(ctx);
        return -1;
    }
    if (!bd_find_global(ctx, "wl_output")) {
        bd_set_error("compositor exposed no wl_output global");
        bd_ctx_free(ctx);
        return -1;
    }
    struct wl_proxy *mgr = bd_bind_xdg_manager(ctx);
    if (!mgr) {
        bd_set_error("compositor does not expose zxdg_output_manager_v1");
        bd_ctx_free(ctx);
        return -2;
    }
    // Batch 1: bind the manager and every wl_output.
    bd_bind_outputs(ctx);
    if (bd_roundtrip(ctx, BD_ROUNDTRIP_MS) != 0) {
        bd_ctx_free(ctx);
        return -3;
    }
    // Batch 2: attach an xdg_output to each bound wl_output.
    bd_attach_xdg_outputs(ctx, mgr);
    if (bd_roundtrip(ctx, BD_ROUNDTRIP_MS) != 0) {
        bd_ctx_free(ctx);
        return -3;
    }
    long n = bd_serialize_outputs(ctx, dst, dst_cap);
    bd_ctx_free(ctx);
    return n;
}

long blooddrive_wl_error(char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0)
        return -1;
    size_t n = strlen(bd_last_error);
    if (n >= dst_cap)
        n = dst_cap - 1;
    memcpy(dst, bd_last_error, n);
    dst[n] = 0;
    return (long)n;
}

long blooddrive_wl_capture_output(const char *name, unsigned char *dst, size_t dst_len) {
    if (!dst) {
        bd_set_error("capture buffer is null");
        return -1;
    }
    struct bd_ctx *ctx = bd_ctx_new();
    if (!ctx)
        return -1;
    if (bd_roundtrip(ctx, BD_ROUNDTRIP_MS) != 0) {
        bd_ctx_free(ctx);
        return -1;
    }
    struct bd_global *mgr_g = bd_find_global(ctx, "zwlr_screencopy_manager_v1");
    if (!mgr_g) {
        bd_set_error("compositor does not expose zwlr_screencopy_manager_v1 "
                     "(wlroots-style shm capture); use the ScreenCast portal seam");
        bd_ctx_free(ctx);
        return -4;
    }
    struct bd_global *shm_g = bd_find_global(ctx, "wl_shm");
    if (!shm_g) {
        bd_set_error("compositor does not expose wl_shm");
        bd_ctx_free(ctx);
        return -8;
    }
    struct wl_proxy *mgr = wl_proxy_marshal_constructor(
        (struct wl_proxy *)ctx->registry, 0 /* wl_registry.bind */,
        &zwlr_screencopy_manager_iface, mgr_g->name, "zwlr_screencopy_manager_v1",
        mgr_g->version < 1 ? 1 : (mgr_g->version < 3 ? mgr_g->version : 3), NULL);
    if (!mgr) {
        bd_set_error("zwlr_screencopy_manager_v1 bind failed");
        bd_ctx_free(ctx);
        return -1;
    }
    // Bind outputs (+ xdg names when present) in their own batches.
    struct wl_proxy *xdg_mgr = bd_bind_xdg_manager(ctx);
    bd_bind_outputs(ctx);
    if (bd_roundtrip(ctx, BD_ROUNDTRIP_MS) != 0) {
        bd_ctx_free(ctx);
        return -3;
    }
    bd_attach_xdg_outputs(ctx, xdg_mgr);
    if (bd_roundtrip(ctx, BD_ROUNDTRIP_MS) != 0) {
        bd_ctx_free(ctx);
        return -3;
    }
    if (ctx->nouts == 0) {
        bd_set_error("compositor exposed no wl_output");
        bd_ctx_free(ctx);
        return -9;
    }
    struct bd_output *sel = NULL;
    if (name && name[0]) {
        for (int i = 0; i < ctx->nouts; i++)
            if (strcmp(ctx->outs[i].name, name) == 0) {
                sel = &ctx->outs[i];
                break;
            }
        if (!sel) {
            bd_set_error("no Wayland output named '%s'", name);
            bd_ctx_free(ctx);
            return -5;
        }
    } else {
        sel = &ctx->outs[0];
    }
    uint32_t nw, nh;
    bd_output_native(sel, &nw, &nh);
    if (nw == 0 || nh == 0) {
        bd_set_error("output '%s' has zero size", sel->name);
        bd_ctx_free(ctx);
        return -6;
    }
    if (dst_len < (size_t)nw * nh * 4u) {
        bd_set_error("capture buffer too small (%zu bytes < %u x %u x 4)",
                     dst_len, nw, nh);
        bd_ctx_free(ctx);
        return -7;
    }
    struct wl_shm *shm = wl_registry_bind(ctx->registry, shm_g->name,
                                          &wl_shm_interface, 1);
    if (!shm) {
        bd_set_error("wl_shm bind failed");
        bd_ctx_free(ctx);
        return -8;
    }

    // Capture state; the frame listeners write the flags through the data
    // pointer. capture_output(frame new_id, overlay_cursor int, output
    // object): overlay the cursor (1) into the frame.
    struct bd_frame_state state = { 0, 0, 0, 0, 0, 0, 0, 0 };

    struct wl_proxy *frame = wl_proxy_marshal_constructor(
        mgr, 0 /* capture_output */, &zwlr_screencopy_frame_iface,
        NULL /* frame new_id */, 1 /* overlay_cursor */, sel->output, NULL);
    if (!frame) {
        bd_set_error("capture_output request failed");
        bd_ctx_free(ctx);
        return -9;
    }
    wl_proxy_add_listener(frame, (void (**)(void))&bd_frame_listener, &state);

    // Wait for the buffer event, then hand it a shm pool + buffer.
    if (bd_wait_flag(ctx, &state.have_buffer, BD_CAPTURE_MS) != 0) {
        bd_set_error("screencopy frame gave no buffer within %dms", BD_CAPTURE_MS);
        wl_proxy_marshal(frame, 1 /* destroy */, NULL);
        bd_ctx_free(ctx);
        return -9;
    }
    size_t pool_size = (size_t)state.stride * state.height;
    if (pool_size == 0 || pool_size > BD_MAX_PIXELS * 4u) {
        bd_set_error("screencopy frame geometry is implausible (%u x %u stride %u)",
                     state.width, state.height, state.stride);
        wl_proxy_marshal(frame, 1, NULL);
        bd_ctx_free(ctx);
        return -9;
    }
    int fd = memfd_create("blooddrive-cap", 0);
    if (fd < 0) {
        bd_set_error("memfd_create: %s", strerror(errno));
        wl_proxy_marshal(frame, 1, NULL);
        bd_ctx_free(ctx);
        return -9;
    }
    if (ftruncate(fd, (off_t)pool_size) != 0) {
        bd_set_error("ftruncate: %s", strerror(errno));
        close(fd);
        wl_proxy_marshal(frame, 1, NULL);
        bd_ctx_free(ctx);
        return -9;
    }
    unsigned char *mem = mmap(NULL, pool_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        bd_set_error("mmap: %s", strerror(errno));
        close(fd);
        wl_proxy_marshal(frame, 1, NULL);
        bd_ctx_free(ctx);
        return -9;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)pool_size);
    struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0,
                                                         (int32_t)state.width,
                                                         (int32_t)state.height,
                                                         (int32_t)state.stride,
                                                         state.format);
    if (!pool || !buffer) {
        bd_set_error("wl_shm buffer creation failed");
        munmap(mem, pool_size);
        close(fd);
        wl_proxy_marshal(frame, 1, NULL);
        bd_ctx_free(ctx);
        return -9;
    }
    wl_proxy_marshal(frame, 0 /* copy */, buffer, NULL);
    if (bd_wait_flag(ctx, &state.ready, BD_CAPTURE_MS) != 0 && !state.failed) {
        bd_set_error("screencopy frame did not become ready within %dms", BD_CAPTURE_MS);
        wl_buffer_destroy(buffer);
        wl_shm_pool_destroy(pool);
        wl_proxy_marshal(frame, 1, NULL);
        munmap(mem, pool_size);
        close(fd);
        bd_ctx_free(ctx);
        return -9;
    }
    if (state.failed) {
        bd_set_error("screencopy frame failed");
        wl_buffer_destroy(buffer);
        wl_shm_pool_destroy(pool);
        wl_proxy_marshal(frame, 1, NULL);
        munmap(mem, pool_size);
        close(fd);
        bd_ctx_free(ctx);
        return -9;
    }

    // Memory layout is BGRA for wl_shm ARGB8888/XRGB8888 (little endian);
    // convert to straight RGBA8. XRGB formats force alpha 255; the frame
    // flags' y_invert bit (1) flips rows.
    int y_invert = (state.flags & 1u) != 0;
    for (uint32_t y = 0; y < state.height; y++) {
        uint32_t src_row = y_invert ? (state.height - 1 - y) : y;
        const unsigned char *src = mem + (size_t)src_row * state.stride;
        unsigned char *out = dst + (size_t)y * nw * 4u;
        uint32_t cols = state.width < nw ? state.width : nw;
        for (uint32_t x = 0; x < cols; x++) {
            out[x * 4 + 0] = src[x * 4 + 2]; // R
            out[x * 4 + 1] = src[x * 4 + 1]; // G
            out[x * 4 + 2] = src[x * 4 + 0]; // B
            out[x * 4 + 3] = (state.format == 0 || state.format == 0x34325241)
                                 ? src[x * 4 + 3]
                                 : 255;      // ARGB keeps alpha; XRGB forces 255
        }
    }

    wl_buffer_destroy(buffer);
    wl_shm_pool_destroy(pool);
    wl_proxy_marshal(frame, 1 /* destroy */, NULL);
    munmap(mem, pool_size);
    close(fd);
    bd_ctx_free(ctx);
    return (long)(nw * nh * 4u);
}

unsigned long blooddrive_wl_foreground(void) {
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy)
        return 0;
    Window root = XDefaultRootWindow(dpy);
    Atom active = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    Atom actual_type = None;
    int actual_format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *data = NULL;
    unsigned long win = 0;
    int status = XGetWindowProperty(dpy, root, active, 0, 1, False, XA_WINDOW,
                                    &actual_type, &actual_format, &nitems,
                                    &bytes_after, &data);
    if (status == Success && data && actual_format == 32 && nitems >= 1)
        win = *(unsigned long *)data;
    if (data)
        XFree(data);
    XCloseDisplay(dpy);
    return win;
}

long blooddrive_wl_window_title(unsigned long win, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0)
        return -1;
    dst[0] = 0;
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy)
        return -1;
    long copied = -1;
    const char *names[2] = { "_NET_WM_NAME", "WM_NAME" };
    for (int i = 0; i < 2; i++) {
        Atom prop = XInternAtom(dpy, names[i], False);
        if (prop == None)
            continue;
        Atom actual_type = None;
        int actual_format = 0;
        unsigned long nitems = 0, bytes_after = 0;
        unsigned char *data = NULL;
        int status = XGetWindowProperty(dpy, (Window)win, prop, 0, 4096, False,
                                        AnyPropertyType, &actual_type,
                                        &actual_format, &nitems, &bytes_after, &data);
        if (status == Success && data && actual_format == 8 && nitems > 0) {
            size_t n = nitems < dst_cap - 1 ? nitems : dst_cap - 1;
            memcpy(dst, data, n);
            dst[n] = 0;
            copied = (long)n;
            XFree(data);
            break;
        }
        if (data)
            XFree(data);
    }
    XCloseDisplay(dpy);
    return copied;
}