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
//   blooddrive_wl_capture_canvas(records, dst, dst_len, canvas_w, canvas_h)
//       Batched multi-output capture into one RGBA canvas: one connection,
//       one bind batch, every screencopy frame requested before any wait
//       (concurrent compositor capture), BGRA->RGBA conversion and blit done
//       in C. `records` is "name\x1fx\x1fy\x1f" triples (empty name = next
//       unused output; canvas-relative positions). Returns canvas_w*canvas_h*4
//       or negative on error.
//   blooddrive_wl_foreground()
//       XWayland EWMH: the _NET_ACTIVE_WINDOW window id (0 when none).
//   blooddrive_wl_window_title(win, dst, cap)
//       _NET_WM_NAME / WM_NAME of a window as NUL-terminated UTF-8.
//   blooddrive_wl_active_window_title(win_out, dst, cap)
//       The EWMH active window id and its title from one X connection; the
//       cheap foreground_window() fallback uses this instead of two opens.
//   blooddrive_wl_overlay_create(output, x, y, click_through)
//       Opaque persistent xdg-toplevel overlay. output NULL/empty selects the
//       output containing (x,y), or the first output. xdg-toplevel cannot move
//       a window, so (x,y) is an output-selection/placement hint only.
//   blooddrive_wl_overlay_show(handle, width, height)
//       Show a fixed-size canvas; update() may be called before or after show.
//   blooddrive_wl_overlay_update(handle, rgba, len, width, height, src_stride)
//       Queue straight RGBA8 rows. src_stride 0 means width*4; padding is
//       skipped. Returns 0 when queued/presented, negative on error.
//   blooddrive_wl_overlay_hide/poll/destroy(handle, ...)
//       Hide detaches and cancels the outstanding frame callback. poll returns
//       0 on success/timeout, 1 when the compositor requested close, -1 error.
//       destroy(NULL) is a no-op; destroy each live handle once to release it.
//
// Output/capture/foreground calls use one Wayland/X11 connection per call
// (mirrors desktop_x11.blood's phase-1 pattern). Overlay handles instead own a
// persistent connection and are driven by their poll function. The capture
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
#include <signal.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <sys/ioctl.h>
#include <libdrm/drm.h>
#include <libdrm/drm_mode.h>
#include <linux/fb.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/time.h>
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

// --- xdg-shell stable (xdg-shell) ---
// The overlay binds version 1 deliberately: this is sufficient for toplevel
// configure/close events and keeps the hand-described event table small.
static struct wl_interface xdg_positioner_iface;
static struct wl_interface xdg_popup_iface;
static struct wl_interface xdg_surface_iface;
static struct wl_interface xdg_toplevel_iface;

static const struct wl_interface *xdg_wm_create_positioner_types[] = {
    &xdg_positioner_iface,
};
static const struct wl_interface *xdg_wm_get_surface_types[] = {
    &xdg_surface_iface, &wl_surface_interface,
};
static const struct wl_message xdg_wm_base_methods[] = {
    { "destroy", "", NULL },
    { "create_positioner", "n", xdg_wm_create_positioner_types },
    { "get_xdg_surface", "no", xdg_wm_get_surface_types },
    { "pong", "u", NULL },
};
static const struct wl_interface *xdg_wm_base_event_types[] = {
    NULL, // ping (uint serial)
};
static const struct wl_message xdg_wm_base_events[] = {
    { "ping", "u", xdg_wm_base_event_types },
};
static struct wl_interface xdg_wm_base_iface = {
    "xdg_wm_base", 1, 4, xdg_wm_base_methods, 1, xdg_wm_base_events,
};

static const struct wl_interface *xdg_surface_get_toplevel_types[] = {
    &xdg_toplevel_iface,
};
static const struct wl_interface *xdg_surface_get_popup_types[] = {
    &xdg_popup_iface, &xdg_surface_iface, &xdg_positioner_iface,
};
static const struct wl_message xdg_surface_methods[] = {
    { "destroy", "", NULL },
    { "get_toplevel", "n", xdg_surface_get_toplevel_types },
    { "get_popup", "noo", xdg_surface_get_popup_types },
    { "set_window_geometry", "iiii", NULL },
    { "ack_configure", "u", NULL },
};
static const struct wl_message xdg_surface_events[] = {
    { "configure", "u", NULL },
};
static struct wl_interface xdg_surface_iface = {
    "xdg_surface", 1, 5, xdg_surface_methods, 1, xdg_surface_events,
};

static const struct wl_interface *xdg_toplevel_set_parent_types[] = {
    &xdg_toplevel_iface,
};
static const struct wl_interface *xdg_toplevel_seat_types[] = {
    &wl_seat_interface,
};
static const struct wl_interface *xdg_toplevel_output_types[] = {
    &wl_output_interface,
};
static const struct wl_message xdg_toplevel_methods[] = {
    { "destroy", "", NULL },
    { "set_parent", "?o", xdg_toplevel_set_parent_types },
    { "set_title", "s", NULL },
    { "set_app_id", "s", NULL },
    { "show_window_menu", "ouii", xdg_toplevel_seat_types },
    { "move", "ouii", xdg_toplevel_seat_types },
    { "resize", "ouu", xdg_toplevel_seat_types },
    { "set_max_size", "ii", NULL },
    { "set_min_size", "ii", NULL },
    { "set_maximized", "", NULL },
    { "unset_maximized", "", NULL },
    { "set_fullscreen", "?o", xdg_toplevel_output_types },
    { "unset_fullscreen", "", NULL },
    { "set_minimized", "", NULL },
};
static const struct wl_message xdg_toplevel_events[] = {
    { "configure", "iia", NULL },
    { "close", "", NULL },
};
static struct wl_interface xdg_toplevel_iface = {
    "xdg_toplevel", 1, 14, xdg_toplevel_methods, 2, xdg_toplevel_events,
};

// Type-only placeholders are sufficient for requests the overlay never makes.
static struct wl_interface xdg_positioner_iface = {
    "xdg_positioner", 1, 0, NULL, 0, NULL,
};
static struct wl_interface xdg_popup_iface = {
    "xdg_popup", 1, 0, NULL, 0, NULL,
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
    struct wl_proxy *xdg_output_mgr;
    struct wl_proxy *screencopy_mgr;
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
            wl_proxy_marshal_flags(ctx->outs[i].xdg, 0, NULL,
                                   wl_proxy_get_version(ctx->outs[i].xdg),
                                   WL_MARSHAL_FLAG_DESTROY); // zxdg_output_v1.destroy
        if (ctx->outs[i].output) {
            // wl_output.release was added in version 3. Older bindings only
            // need their client proxy destroyed.
            if (wl_proxy_get_version((struct wl_proxy *)ctx->outs[i].output) >= 3)
                wl_proxy_marshal_flags((struct wl_proxy *)ctx->outs[i].output, 0, NULL,
                                       wl_proxy_get_version((struct wl_proxy *)ctx->outs[i].output),
                                       WL_MARSHAL_FLAG_DESTROY);
            else
                wl_proxy_destroy((struct wl_proxy *)ctx->outs[i].output);
        }
    }
    if (ctx->xdg_output_mgr)
        wl_proxy_marshal_flags(ctx->xdg_output_mgr, 0, NULL,
                               wl_proxy_get_version(ctx->xdg_output_mgr),
                               WL_MARSHAL_FLAG_DESTROY);
    if (ctx->screencopy_mgr)
        wl_proxy_marshal_flags(ctx->screencopy_mgr, 2, NULL,
                               wl_proxy_get_version(ctx->screencopy_mgr),
                               WL_MARSHAL_FLAG_DESTROY);
    if (ctx->registry) wl_proxy_destroy((struct wl_proxy *)ctx->registry);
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
    if (ctx->xdg_output_mgr)
        return ctx->xdg_output_mgr;
    struct bd_global *g = bd_find_global(ctx, "zxdg_output_manager_v1");
    if (!g)
        return NULL;
    zxdg_output_manager_iface.version = g->version < 3 ? g->version : 3;
    ctx->xdg_output_mgr = wl_proxy_marshal_constructor(
        (struct wl_proxy *)ctx->registry, 0 /* wl_registry.bind */,
        &zxdg_output_manager_iface, g->name, "zxdg_output_manager_v1",
        zxdg_output_manager_iface.version, NULL);
    return ctx->xdg_output_mgr;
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
        // Reserve one byte so the record list is always NUL-terminated for
        // C-string consumers; the length-based Blood parse ignores it.
        if (used + need + 1 > cap) {
            bd_set_error("output buffer too small (%zu < %zu)", cap, used + need + 1);
            return -1;
        }
        memcpy(dst + used, rec, (size_t)n);
        used += (size_t)n;
        if (i + 1 < ctx->nouts)
            dst[used++] = '\x1e';
    }
    dst[used] = '\0';
    return (long)used;
}

// =====================================================================
// Linux KMS framebuffer fallback (GNOME while a portal session is inhibited).
// =====================================================================

#define BD_DRM_FORMAT_XRGB8888 0x34325258u
#define BD_DRM_FORMAT_ARGB8888 0x34325241u

static void bd_kms_connector_name(const struct drm_mode_get_connector *conn,
                                  char *dst, size_t cap) {
    const char *kind = "Unknown";
    switch (conn->connector_type) {
        case DRM_MODE_CONNECTOR_VGA: kind = "VGA"; break;
        case DRM_MODE_CONNECTOR_DVII: kind = "DVI-I"; break;
        case DRM_MODE_CONNECTOR_DVID: kind = "DVI-D"; break;
        case DRM_MODE_CONNECTOR_DVIA: kind = "DVI-A"; break;
        case DRM_MODE_CONNECTOR_Composite: kind = "Composite"; break;
        case DRM_MODE_CONNECTOR_9PinDIN: kind = "DIN"; break;
        case DRM_MODE_CONNECTOR_DisplayPort: kind = "DP"; break;
        case DRM_MODE_CONNECTOR_HDMIA: kind = "HDMI-A"; break;
        case DRM_MODE_CONNECTOR_HDMIB: kind = "HDMI-B"; break;
        case DRM_MODE_CONNECTOR_TV: kind = "TV"; break;
        case DRM_MODE_CONNECTOR_eDP: kind = "eDP"; break;
        case DRM_MODE_CONNECTOR_VIRTUAL: kind = "Virtual"; break;
        case DRM_MODE_CONNECTOR_DSI: kind = "DSI"; break;
        case DRM_MODE_CONNECTOR_DPI: kind = "DPI"; break;
        case DRM_MODE_CONNECTOR_WRITEBACK: kind = "Writeback"; break;
        default: break;
    }
    snprintf(dst, cap, "%s-%u", kind, conn->connector_type_id);
}

static int bd_kms_resources(int fd, struct drm_mode_card_res *res,
                            uint32_t **crtcs, uint32_t **connectors) {
    memset(res, 0, sizeof(*res));
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, res) != 0)
        return -1;
    if (res->count_crtcs == 0 || res->count_crtcs > 256 ||
        res->count_connectors > 256)
        return -1;
    uint32_t *cs = calloc(res->count_crtcs, sizeof(*cs));
    uint32_t *os = calloc(res->count_connectors ? res->count_connectors : 1, sizeof(*os));
    if (!cs || !os) {
        free(cs);
        free(os);
        return -1;
    }
    res->crtc_id_ptr = (uintptr_t)cs;
    res->connector_id_ptr = (uintptr_t)os;
    res->fb_id_ptr = 0;
    res->encoder_id_ptr = 0;
    res->count_fbs = 0;
    res->count_encoders = 0;
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, res) != 0) {
        free(cs);
        free(os);
        return -1;
    }
    *crtcs = cs;
    *connectors = os;
    return 0;
}

// Copies and, when Wayland's logical/native scale differs, resamples one active
// CRTC framebuffer. PRIME_HANDLE_TO_FD exports the GEM handle as a dmabuf for
// mmap; no libdrm dependency is needed beyond the kernel UAPI headers.
static long bd_kms_copy_fb(int fd, uint32_t fb_id,
                           uint32_t src_x, uint32_t src_y,
                           uint32_t src_w, uint32_t src_h,
                           unsigned char *dst, size_t dst_len,
                           uint32_t out_w, uint32_t out_h) {
    if (!out_w || !out_h || (size_t)out_w * out_h * 4u > dst_len) {
        bd_set_error("KMS capture buffer too small for %ux%u RGBA", out_w, out_h);
        return -1;
    }
    struct drm_mode_fb_cmd2 fb;
    memset(&fb, 0, sizeof(fb));
    fb.fb_id = fb_id;
    if (ioctl(fd, DRM_IOCTL_MODE_GETFB2, &fb) != 0) {
        // Older drivers expose only the original 32-bpp GETFB shape.
        struct drm_mode_fb_cmd old;
        memset(&old, 0, sizeof(old));
        old.fb_id = fb_id;
        if (ioctl(fd, DRM_IOCTL_MODE_GETFB, &old) != 0 || old.bpp != 32) {
            bd_set_error("KMS GETFB/GETFB2 failed for framebuffer %u", fb_id);
            return -1;
        }
        fb.width = old.width;
        fb.height = old.height;
        fb.pixel_format = BD_DRM_FORMAT_XRGB8888;
        fb.handles[0] = old.handle;
        fb.pitches[0] = old.pitch;
    }
    if ((fb.pixel_format != BD_DRM_FORMAT_XRGB8888 &&
         fb.pixel_format != BD_DRM_FORMAT_ARGB8888) ||
        !fb.handles[0] || fb.pitches[0] < fb.width * 4u ||
        !fb.width || !fb.height) {
        bd_set_error("unsupported KMS framebuffer format 0x%x (%ux%u pitch %u)",
                     fb.pixel_format, fb.width, fb.height, fb.pitches[0]);
        return -1;
    }
    if ((fb.flags & DRM_MODE_FB_MODIFIERS) && fb.modifier[0] != 0) {
        bd_set_error("tiled KMS framebuffer modifier 0x%llx is not linear",
                     (unsigned long long)fb.modifier[0]);
        return -1;
    }
    if (!src_w || !src_h) {
        src_x = 0;
        src_y = 0;
        src_w = fb.width;
        src_h = fb.height;
    }
    if (src_x >= fb.width || src_y >= fb.height ||
        src_w > fb.width - src_x || src_h > fb.height - src_y) {
        bd_set_error("KMS plane source rectangle exceeds its framebuffer");
        return -1;
    }
    size_t map_size = (size_t)fb.offsets[0] + (size_t)fb.pitches[0] * fb.height;
    if (map_size == 0 || map_size > (size_t)BD_MAX_PIXELS * 4u) {
        bd_set_error("implausible KMS framebuffer mapping size %zu", map_size);
        return -1;
    }
    struct drm_prime_handle prime;
    memset(&prime, 0, sizeof(prime));
    prime.handle = fb.handles[0];
    prime.flags = O_RDONLY;
    if (ioctl(fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &prime) != 0 || prime.fd < 0) {
        bd_set_error("KMS PRIME_HANDLE_TO_FD failed: %s", strerror(errno));
        return -1;
    }
    unsigned char *mem = mmap(NULL, map_size, PROT_READ, MAP_SHARED, prime.fd, 0);
    if (mem == MAP_FAILED) {
        bd_set_error("KMS framebuffer mmap failed: %s", strerror(errno));
        close(prime.fd);
        return -1;
    }
    close(prime.fd);
    for (uint32_t y = 0; y < out_h; y++) {
        uint32_t sy = src_y + (uint32_t)((uint64_t)y * src_h / out_h);
        if (sy >= src_y + src_h) sy = src_y + src_h - 1;
        const unsigned char *src = mem + fb.offsets[0] + (size_t)sy * fb.pitches[0];
        unsigned char *out = dst + (size_t)y * out_w * 4u;
        for (uint32_t x = 0; x < out_w; x++) {
            uint32_t sx = src_x + (uint32_t)((uint64_t)x * src_w / out_w);
            if (sx >= src_x + src_w) sx = src_x + src_w - 1;
            const unsigned char *p = src + (size_t)sx * 4u;
            out[x * 4 + 0] = p[2];
            out[x * 4 + 1] = p[1];
            out[x * 4 + 2] = p[0];
            out[x * 4 + 3] = fb.pixel_format == BD_DRM_FORMAT_ARGB8888 ? p[3] : 255;
        }
    }
    munmap(mem, map_size);
    return (long)((size_t)out_w * out_h * 4u);
}

static uint32_t bd_kms_connector_crtc(int fd, const struct drm_mode_get_connector *conn) {
    struct drm_mode_obj_get_properties props;
    memset(&props, 0, sizeof(props));
    props.obj_id = conn->connector_id;
    props.obj_type = DRM_MODE_OBJECT_CONNECTOR;
    if (ioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &props) != 0 ||
        props.count_props == 0 || props.count_props > 1024)
        return 0;
    uint32_t *ids = calloc(props.count_props, sizeof(*ids));
    uint64_t *values = calloc(props.count_props, sizeof(*values));
    if (!ids || !values) {
        free(ids);
        free(values);
        return 0;
    }
    props.props_ptr = (uintptr_t)ids;
    props.prop_values_ptr = (uintptr_t)values;
    if (ioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &props) != 0) {
        free(ids);
        free(values);
        return 0;
    }
    uint32_t crtc = 0;
    for (uint32_t i = 0; i < props.count_props; i++) {
        struct drm_mode_get_property prop;
        memset(&prop, 0, sizeof(prop));
        prop.prop_id = ids[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, &prop) == 0 &&
            strcmp(prop.name, "CRTC_ID") == 0) {
            crtc = (uint32_t)values[i];
            break;
        }
    }
    free(ids);
    free(values);
    return crtc;
}

typedef struct {
    uint32_t fb_id;
    uint32_t crtc_w, crtc_h;
    uint32_t src_x, src_y, src_w, src_h;
} BdKmsPlane;

static int bd_kms_plane_properties(int fd, uint32_t plane_id, BdKmsPlane *out) {
    struct drm_mode_get_plane plane;
    memset(&plane, 0, sizeof(plane));
    plane.plane_id = plane_id;
    if (ioctl(fd, DRM_IOCTL_MODE_GETPLANE, &plane) != 0)
        return 0;
    struct drm_mode_obj_get_properties props;
    memset(&props, 0, sizeof(props));
    props.obj_id = plane_id;
    props.obj_type = DRM_MODE_OBJECT_PLANE;
    if (ioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &props) != 0 ||
        props.count_props == 0 || props.count_props > 1024)
        return 0;
    uint32_t *ids = calloc(props.count_props, sizeof(*ids));
    uint64_t *values = calloc(props.count_props, sizeof(*values));
    if (!ids || !values) {
        free(ids);
        free(values);
        return 0;
    }
    props.props_ptr = (uintptr_t)ids;
    props.prop_values_ptr = (uintptr_t)values;
    if (ioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &props) != 0) {
        free(ids);
        free(values);
        return 0;
    }
    uint32_t crtc_id = 0;
    memset(out, 0, sizeof(*out));
    for (uint32_t i = 0; i < props.count_props; i++) {
        struct drm_mode_get_property prop;
        memset(&prop, 0, sizeof(prop));
        prop.prop_id = ids[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, &prop) != 0)
            continue;
        uint64_t value = values[i];
        if (strcmp(prop.name, "FB_ID") == 0) out->fb_id = (uint32_t)value;
        else if (strcmp(prop.name, "CRTC_ID") == 0) crtc_id = (uint32_t)value;
        else if (strcmp(prop.name, "CRTC_W") == 0) out->crtc_w = (uint32_t)value;
        else if (strcmp(prop.name, "CRTC_H") == 0) out->crtc_h = (uint32_t)value;
        else if (strcmp(prop.name, "SRC_X") == 0) out->src_x = (uint32_t)(value >> 16);
        else if (strcmp(prop.name, "SRC_Y") == 0) out->src_y = (uint32_t)(value >> 16);
        else if (strcmp(prop.name, "SRC_W") == 0) out->src_w = (uint32_t)(value >> 16);
        else if (strcmp(prop.name, "SRC_H") == 0) out->src_h = (uint32_t)(value >> 16);
    }
    free(ids);
    free(values);
    return crtc_id != 0 && out->fb_id != 0 && out->crtc_w != 0 && out->crtc_h != 0;
}

// NVIDIA and some other atomic-only drivers do not expose legacy CRTC_ID or
// fb_id through GETCRTC. Match a unique active plane by its native dimensions;
// never guess when two outputs have the same geometry.
static long bd_kms_copy_plane(int fd, unsigned char *dst, size_t dst_len,
                              uint32_t out_w, uint32_t out_h) {
    struct drm_mode_get_plane_res res;
    memset(&res, 0, sizeof(res));
    if (ioctl(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &res) != 0 ||
        res.count_planes == 0 || res.count_planes > 256)
        return -1;
    uint32_t *planes = calloc(res.count_planes, sizeof(*planes));
    if (!planes) return -1;
    res.plane_id_ptr = (uintptr_t)planes;
    if (ioctl(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &res) != 0) {
        free(planes);
        return -1;
    }
    BdKmsPlane selected;
    int matches = 0;
    for (uint32_t i = 0; i < res.count_planes; i++) {
        BdKmsPlane candidate;
        if (!bd_kms_plane_properties(fd, planes[i], &candidate))
            continue;
        if (candidate.crtc_w != out_w || candidate.crtc_h != out_h)
            continue;
        selected = candidate;
        matches++;
    }
    free(planes);
    if (matches != 1) {
        bd_set_error("KMS active-plane match for %ux%u is %s (%d candidates)",
                     out_w, out_h, matches == 0 ? "missing" : "ambiguous", matches);
        return -1;
    }
    return bd_kms_copy_fb(fd, selected.fb_id, selected.src_x, selected.src_y,
                          selected.src_w, selected.src_h, dst, dst_len, out_w, out_h);
}

// Returns 1 on capture, 0 when this card has no matching connector, -1 on a
// matching connector whose active framebuffer could not be read.
static long bd_kms_try_card(int fd, const char *name, unsigned char *dst,
                            size_t dst_len, uint32_t out_w, uint32_t out_h,
                            int *found) {
    struct drm_mode_card_res res;
    uint32_t *crtcs = NULL, *connectors = NULL;
    if (bd_kms_resources(fd, &res, &crtcs, &connectors) != 0)
        return 0;
    long rc = 0;
    int want_first = !name || !name[0];
    for (uint32_t i = 0; i < res.count_connectors; i++) {
        struct drm_mode_get_connector conn;
        memset(&conn, 0, sizeof(conn));
        conn.connector_id = connectors[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) != 0)
            continue;
        char connector_name[64];
        bd_kms_connector_name(&conn, connector_name, sizeof(connector_name));
        if (!want_first && strcmp(connector_name, name) != 0)
            continue;
        *found = 1;
        if (conn.connection != 1) {
            bd_set_error("KMS connector '%s' is not connected", connector_name);
            rc = -1;
            break;
        }
        uint32_t crtc_id = bd_kms_connector_crtc(fd, &conn);
        int captured = 0;
        if (!crtc_id) {
            // Atomic-only NVIDIA path: dimensions provide a conservative
            // mapping when the connector has no legacy CRTC property.
            rc = bd_kms_copy_plane(fd, dst, dst_len, out_w, out_h);
            captured = rc > 0;
        } else {
            for (uint32_t j = 0; j < res.count_crtcs; j++) {
                if (crtcs[j] != crtc_id) continue;
                struct drm_mode_crtc crtc;
                memset(&crtc, 0, sizeof(crtc));
                crtc.crtc_id = crtc_id;
                if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &crtc) != 0 || !crtc.fb_id)
                    continue;
                long n = bd_kms_copy_fb(fd, crtc.fb_id, 0, 0, 0, 0,
                                        dst, dst_len, out_w, out_h);
                if (n < 0) {
                    rc = -1;
                    break;
                }
                rc = n;
                captured = 1;
                break;
            }
        }
        if (!captured && rc == 0)
            bd_set_error("KMS connector '%s' has no active framebuffer", connector_name);
        if (!captured) rc = -1;
        break;
    }
    free(crtcs);
    free(connectors);
    return rc;
}

long blooddrive_wl_capture_kms(const char *name, unsigned char *dst, size_t dst_len,
                               uint32_t width, uint32_t height) {
    if (!dst || !width || !height) {
        bd_set_error("KMS capture arguments are empty");
        return -1;
    }
    int found = 0;
    for (int card = 0; card < 16; card++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/dri/card%d", card);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        long rc = bd_kms_try_card(fd, name, dst, dst_len, width, height, &found);
        close(fd);
        if (rc > 0) return rc;
        if (rc < 0) return -1;
    }
    if (!found)
        bd_set_error("no KMS connector named '%s' (tried /dev/dri/card0-15)", name ? name : "");
    return -1;
}

static uint32_t bd_fb_channel(uint32_t pixel, const struct fb_bitfield *field) {
    if (!field->length || field->offset + field->length > 32) return 0;
    uint32_t mask = field->length == 32 ? UINT32_MAX : (1u << field->length) - 1u;
    uint32_t value = (pixel >> field->offset) & mask;
    if (field->length == 8) return value;
    if (field->length > 8) return value >> (field->length - 8);
    uint32_t max = (1u << field->length) - 1u;
    return (value * 255u + max / 2u) / max;
}

// Linux fbdev fallback for drivers (notably NVIDIA on this host) whose KMS
// legacy/atomic queries do not expose an active framebuffer. The caller uses
// this for the primary output only; secondary outputs still require KMS.
long blooddrive_wl_capture_fb(unsigned char *dst, size_t dst_len,
                              uint32_t out_w, uint32_t out_h) {
    if (!dst || !out_w || !out_h || (size_t)out_w * out_h * 4u > dst_len) {
        bd_set_error("fbdev capture arguments or buffer are invalid");
        return -1;
    }
    int fd = open("/dev/fb0", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        bd_set_error("cannot open /dev/fb0: %s (root:video 0660 or video-group membership required)",
                     strerror(errno));
        return -1;
    }
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fixed;
    memset(&var, 0, sizeof(var));
    memset(&fixed, 0, sizeof(fixed));
    if (ioctl(fd, FBIOGET_VSCREENINFO, &var) != 0 ||
        ioctl(fd, FBIOGET_FSCREENINFO, &fixed) != 0) {
        bd_set_error("fbdev screen-info ioctl failed: %s", strerror(errno));
        close(fd);
        return -1;
    }
    if (var.bits_per_pixel != 32 || !var.xres || !var.yres ||
        fixed.line_length < var.xres * 4u || fixed.smem_len == 0) {
        bd_set_error("unsupported fbdev layout: %ux%u bpp=%u stride=%u",
                     var.xres, var.yres, var.bits_per_pixel, fixed.line_length);
        close(fd);
        return -1;
    }
    size_t map_size = fixed.smem_len;
    if ((size_t)fixed.line_length * var.yres > map_size) {
        bd_set_error("fbdev framebuffer is smaller than its reported geometry");
        close(fd);
        return -1;
    }
    unsigned char *mem = mmap(NULL, map_size, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (mem == MAP_FAILED) {
        bd_set_error("fbdev mmap failed: %s", strerror(errno));
        return -1;
    }
    for (uint32_t y = 0; y < out_h; y++) {
        uint32_t sy = (uint32_t)((uint64_t)y * var.yres / out_h);
        if (sy >= var.yres) sy = var.yres - 1;
        const unsigned char *src = mem + (size_t)sy * fixed.line_length;
        unsigned char *out = dst + (size_t)y * out_w * 4u;
        for (uint32_t x = 0; x < out_w; x++) {
            uint32_t sx = (uint32_t)((uint64_t)x * var.xres / out_w);
            if (sx >= var.xres) sx = var.xres - 1;
            const unsigned char *p = src + (size_t)sx * 4u;
            uint32_t pixel = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                             ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
            // fb_var_screeninfo offsets are bit offsets within the native
            // 32-bit pixel. Scale non-8-bit channels rather than rejecting them.
            uint32_t channels[4];
            const struct fb_bitfield *fields[4] = {
                &var.red, &var.green, &var.blue, &var.transp
            };
            for (int c = 0; c < 4; c++)
                channels[c] = bd_fb_channel(pixel, fields[c]);
            out[x * 4 + 0] = (unsigned char)channels[0];
            out[x * 4 + 1] = (unsigned char)channels[1];
            out[x * 4 + 2] = (unsigned char)channels[2];
            out[x * 4 + 3] = var.transp.length ? (unsigned char)channels[3] : 255;
        }
    }
    munmap(mem, map_size);
    return (long)((size_t)out_w * out_h * 4u);
}

static int bd_kms_active_planes(int fd) {
    struct drm_mode_get_plane_res res;
    memset(&res, 0, sizeof(res));
    if (ioctl(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &res) != 0 ||
        res.count_planes == 0 || res.count_planes > 256)
        return 0;
    uint32_t *planes = calloc(res.count_planes, sizeof(*planes));
    if (!planes) return 0;
    res.plane_id_ptr = (uintptr_t)planes;
    int active = 0;
    if (ioctl(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &res) == 0) {
        for (uint32_t i = 0; i < res.count_planes; i++) {
            BdKmsPlane plane;
            if (bd_kms_plane_properties(fd, planes[i], &plane)) {
                active = 1;
                break;
            }
        }
    }
    free(planes);
    return active;
}

// Bit 0: zwlr_screencopy; bit 1: a readable fbdev or an active KMS plane.
// This is a non-interactive capability probe and never claims a frame was read.
long blooddrive_wl_capabilities(void) {
    long caps = 0;
    struct bd_ctx *ctx = bd_ctx_new();
    if (ctx) {
        if (bd_roundtrip(ctx, BD_ROUNDTRIP_MS) == 0 &&
            bd_find_global(ctx, "zwlr_screencopy_manager_v1"))
            caps |= 1;
        bd_ctx_free(ctx);
    }
    int fb_fd = open("/dev/fb0", O_RDONLY | O_CLOEXEC);
    if (fb_fd >= 0) {
        caps |= 2;
        close(fb_fd);
    }
    if (!(caps & 2)) {
        for (int card = 0; card < 16 && !(caps & 2); card++) {
            char path[64];
            snprintf(path, sizeof(path), "/dev/dri/card%d", card);
            int fd = open(path, O_RDONLY | O_CLOEXEC);
            if (fd < 0) continue;
            if (bd_kms_active_planes(fd)) caps |= 2;
            close(fd);
        }
    }
    return caps;
}

// =====================================================================
// Native xdg-toplevel overlay presentation.
//
// An overlay owns a persistent connection, unlike the one-shot capture APIs.
// Callers drive it with blooddrive_wl_overlay_poll(); show/update only queue
// requests and flush the display. Two shm buffers are kept so a frame being
// read by the compositor never has to be overwritten. If both are busy, the
// newest RGBA frame replaces the queued frame and is presented on release or
// frame-callback completion.
// =====================================================================

struct bd_overlay;

struct bd_overlay_buffer {
    struct bd_overlay *overlay;
    struct wl_buffer *buffer;
    struct wl_shm_pool *pool;
    unsigned char *mem;
    int fd;
    int32_t width, height, stride;
    int busy;
    int retired;
    struct bd_overlay_buffer *next;
};

struct bd_overlay {
    struct bd_ctx *ctx;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_proxy *wm_base;
    struct wl_proxy *xdg_surface;
    struct wl_proxy *xdg_toplevel;
    struct wl_surface *surface;
    struct bd_output *output;

    uint32_t format;
    int have_argb, have_xrgb;
    int configured;
    int visible;
    int click_through;
    int close_requested;
    int needs_flush;

    int32_t width, height;
    int32_t request_x, request_y;
    int32_t placed_x, placed_y; // logical hint only; xdg_toplevel cannot move

    struct bd_overlay_buffer *buffers[2];
    struct bd_overlay_buffer *all_buffers;
    struct wl_callback *frame_callback;
    int frame_pending;
    int present_queued;
    int callback_error;
    unsigned char *pending;
    size_t pending_len;
    unsigned char *last_rgba;
    size_t last_len;
};

static void bd_overlay_buffer_release(void *data, struct wl_buffer *buffer);
static int bd_overlay_present(struct bd_overlay *ov);
static const struct wl_callback_listener bd_overlay_frame_listener;

static const struct wl_buffer_listener bd_overlay_buffer_listener = {
    .release = bd_overlay_buffer_release,
};

static void bd_overlay_shm_format(void *data, struct wl_shm *shm, uint32_t format) {
    (void)shm;
    struct bd_overlay *ov = data;
    if (format == WL_SHM_FORMAT_ARGB8888) ov->have_argb = 1;
    if (format == WL_SHM_FORMAT_XRGB8888) ov->have_xrgb = 1;
}

static const struct wl_shm_listener bd_overlay_shm_listener = {
    .format = bd_overlay_shm_format,
};

static void bd_overlay_xdg_ping(void *data, struct wl_proxy *wm, uint32_t serial) {
    struct bd_overlay *ov = data;
    wl_proxy_marshal_flags(wm, 3 /* pong */, NULL, wl_proxy_get_version(wm), 0, serial);
    (void)ov;
}

struct bd_xdg_wm_listener {
    void (*ping)(void *, struct wl_proxy *, uint32_t);
};
static const struct bd_xdg_wm_listener bd_xdg_wm_listener = {
    .ping = bd_overlay_xdg_ping,
};

static void bd_overlay_xdg_configure(void *data, struct wl_proxy *surface,
                                     uint32_t serial) {
    struct bd_overlay *ov = data;
    ov->configured = 1;
    wl_proxy_marshal_flags(surface, 4 /* ack_configure */, NULL,
                           wl_proxy_get_version(surface), 0, serial);
    ov->needs_flush = 1;
    // A later configure must be acknowledged with a commit. During initial
    // creation visible is false; show() supplies the first buffer commit.
    if (ov->visible && ov->surface)
        wl_surface_commit(ov->surface);
}

struct bd_xdg_surface_listener {
    void (*configure)(void *, struct wl_proxy *, uint32_t);
};
static const struct bd_xdg_surface_listener bd_xdg_surface_listener = {
    .configure = bd_overlay_xdg_configure,
};

static void bd_overlay_toplevel_configure(void *data, struct wl_proxy *toplevel,
                                          int32_t width, int32_t height,
                                          struct wl_array *states) {
    (void)data; (void)toplevel; (void)width; (void)height; (void)states;
    // The overlay requests fixed min/max sizes; compositor suggestions do not
    // silently change the RGBA canvas geometry.
}

static void bd_overlay_toplevel_close(void *data, struct wl_proxy *toplevel) {
    (void)toplevel;
    struct bd_overlay *ov = data;
    ov->close_requested = 1;
    ov->visible = 0;
    if (ov->frame_callback) {
        wl_callback_destroy(ov->frame_callback);
        ov->frame_callback = NULL;
    }
    ov->frame_pending = 0;
    ov->present_queued = 0;
    free(ov->pending);
    ov->pending = NULL;
    ov->pending_len = 0;
    if (ov->surface) {
        wl_surface_attach(ov->surface, NULL, 0, 0);
        wl_surface_commit(ov->surface);
    }
    ov->needs_flush = 1;
}

struct bd_xdg_toplevel_listener {
    void (*configure)(void *, struct wl_proxy *, int32_t, int32_t,
                      struct wl_array *);
    void (*close)(void *, struct wl_proxy *);
};
static const struct bd_xdg_toplevel_listener bd_xdg_toplevel_listener = {
    .configure = bd_overlay_toplevel_configure,
    .close = bd_overlay_toplevel_close,
};

static int bd_overlay_frame_layout(int32_t width, int32_t height,
                                   int32_t src_stride, size_t src_len,
                                   size_t *frame_bytes, int32_t *tight_stride) {
    if (width <= 0 || height <= 0 ||
        (uint64_t)(uint32_t)width * (uint32_t)height > BD_MAX_PIXELS) {
        bd_set_error("overlay geometry %dx%d is invalid or too large", width, height);
        return -1;
    }
    int64_t row = (int64_t)width * 4;
    if (row > INT32_MAX) {
        bd_set_error("overlay row stride is too large");
        return -1;
    }
    if (src_stride == 0) src_stride = (int32_t)row;
    if (src_stride < row) {
        bd_set_error("overlay source stride %d is smaller than %lld", src_stride,
                     (long long)row);
        return -1;
    }
    size_t bytes = (size_t)width * (size_t)height * 4u;
    if (bytes > INT32_MAX) {
        bd_set_error("overlay shm allocation exceeds wl_shm pool limits");
        return -1;
    }
    size_t needed = (size_t)(height - 1) * (size_t)src_stride + (size_t)row;
    if (needed > src_len) {
        bd_set_error("RGBA frame is too small: %zu bytes, need %zu for %dx%d stride %d",
                     src_len, needed, width, height, src_stride);
        return -1;
    }
    if (frame_bytes) *frame_bytes = bytes;
    if (tight_stride) *tight_stride = (int32_t)row;
    return 0;
}

// Convert straight RGBA8 rows to native-endian wl_shm ARGB8888/XRGB8888.
// Both source and destination strides are explicit; padding is left intact.
static int bd_overlay_rgba_to_shm(unsigned char *dst, int32_t dst_stride,
                                  const unsigned char *src, int32_t src_stride,
                                  int32_t width, int32_t height, uint32_t format) {
    if (!dst || !src || width <= 0 || height <= 0 ||
        (format != WL_SHM_FORMAT_ARGB8888 && format != WL_SHM_FORMAT_XRGB8888))
        return -1;
    if (width > INT32_MAX / 4) return -1;
    int32_t row = width * 4;
    if (dst_stride < row || src_stride < row)
        return -1;
    for (int32_t y = 0; y < height; y++) {
        const unsigned char *s = src + (size_t)y * (size_t)src_stride;
        unsigned char *d = dst + (size_t)y * (size_t)dst_stride;
        for (int32_t x = 0; x < width; x++) {
            uint32_t r = s[x * 4 + 0];
            uint32_t g = s[x * 4 + 1];
            uint32_t b = s[x * 4 + 2];
            uint32_t a = format == WL_SHM_FORMAT_XRGB8888 ? 255u : s[x * 4 + 3];
            uint32_t pixel = (a << 24) | (r << 16) | (g << 8) | b;
            memcpy(d + x * 4, &pixel, sizeof(pixel));
        }
    }
    return 0;
}

// xdg-toplevel has no move request. This computes the logical position hint
// used for output-local placement; the compositor still chooses the final
// toplevel position. Oversized windows stay anchored at the output origin.
static void bd_overlay_clamp_position(int32_t output_x, int32_t output_y,
                                      int32_t output_w, int32_t output_h,
                                      int32_t requested_x, int32_t requested_y,
                                      uint32_t width, uint32_t height,
                                      int32_t *x, int32_t *y) {
    int64_t px = requested_x, py = requested_y;
    if (output_w > 0 && output_h > 0) {
        int64_t max_x = (int64_t)output_x + output_w - width;
        int64_t max_y = (int64_t)output_y + output_h - height;
        if (width >= (uint32_t)output_w) px = output_x;
        else {
            if (px < output_x) px = output_x;
            if (px > max_x) px = max_x;
        }
        if (height >= (uint32_t)output_h) py = output_y;
        else {
            if (py < output_y) py = output_y;
            if (py > max_y) py = max_y;
        }
    }
    *x = (int32_t)px;
    *y = (int32_t)py;
}

static struct bd_output *bd_overlay_output_at(struct bd_ctx *ctx, int32_t x, int32_t y) {
    for (int i = 0; i < ctx->nouts; i++) {
        struct bd_output *out = &ctx->outs[i];
        if (out->lw <= 0 || out->lh <= 0) continue;
        int64_t right = (int64_t)out->lx + out->lw;
        int64_t bottom = (int64_t)out->ly + out->lh;
        if (x >= out->lx && x < right && y >= out->ly && y < bottom)
            return out;
    }
    return NULL;
}

static int bd_overlay_flush(struct bd_overlay *ov) {
    errno = 0;
    if (wl_display_flush(ov->ctx->display) < 0) {
        if (errno == EAGAIN) {
            ov->needs_flush = 1;
            return 0;
        }
        bd_set_error("Wayland overlay flush: %s", strerror(errno));
        return -1;
    }
    ov->needs_flush = 0;
    return 0;
}

static void bd_overlay_buffer_resources_free(struct bd_overlay_buffer *b) {
    if (b->buffer) wl_buffer_destroy(b->buffer);
    if (b->pool) wl_shm_pool_destroy(b->pool);
    if (b->mem) munmap(b->mem, (size_t)b->stride * (size_t)b->height);
    if (b->fd >= 0) close(b->fd);
    b->buffer = NULL;
    b->pool = NULL;
    b->mem = NULL;
    b->fd = -1;
}

static void bd_overlay_buffer_free(struct bd_overlay *ov,
                                   struct bd_overlay_buffer *b) {
    struct bd_overlay_buffer **link = &ov->all_buffers;
    while (*link && *link != b) link = &(*link)->next;
    if (*link == b) *link = b->next;
    if (ov->buffers[0] == b) ov->buffers[0] = NULL;
    if (ov->buffers[1] == b) ov->buffers[1] = NULL;
    bd_overlay_buffer_resources_free(b);
    free(b);
}

static struct bd_overlay_buffer *bd_overlay_buffer_new(struct bd_overlay *ov,
                                                        int32_t width, int32_t height) {
    size_t bytes = (size_t)width * (size_t)height * 4u;
    struct bd_overlay_buffer *b = calloc(1, sizeof(*b));
    if (!b) {
        bd_set_error("out of memory allocating overlay buffer");
        return NULL;
    }
    b->overlay = ov;
    b->fd = -1;
    b->width = width;
    b->height = height;
    b->stride = width * 4;
    b->fd = memfd_create("blooddrive-overlay", 0);
    if (b->fd < 0) {
        bd_set_error("memfd_create for overlay: %s", strerror(errno));
        free(b);
        return NULL;
    }
    if (ftruncate(b->fd, (off_t)bytes) != 0) {
        bd_set_error("ftruncate for overlay: %s", strerror(errno));
        bd_overlay_buffer_resources_free(b);
        free(b);
        return NULL;
    }
    b->mem = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, b->fd, 0);
    if (b->mem == MAP_FAILED) {
        b->mem = NULL;
        bd_set_error("mmap for overlay: %s", strerror(errno));
        bd_overlay_buffer_resources_free(b);
        free(b);
        return NULL;
    }
    b->pool = wl_shm_create_pool(ov->shm, b->fd, (int32_t)bytes);
    if (b->pool)
        b->buffer = wl_shm_pool_create_buffer(b->pool, 0, width, height,
                                               b->stride, ov->format);
    if (!b->pool || !b->buffer ||
        wl_buffer_add_listener(b->buffer, &bd_overlay_buffer_listener, b) != 0) {
        bd_set_error("wl_shm overlay buffer creation failed");
        bd_overlay_buffer_resources_free(b);
        free(b);
        return NULL;
    }
    b->next = ov->all_buffers;
    ov->all_buffers = b;
    return b;
}

static int bd_overlay_ensure_buffers(struct bd_overlay *ov, int32_t width, int32_t height) {
    if (ov->buffers[0] && ov->buffers[1] &&
        ov->buffers[0]->width == width && ov->buffers[0]->height == height)
        return 0;
    struct bd_overlay_buffer *fresh[2] = {
        bd_overlay_buffer_new(ov, width, height),
        bd_overlay_buffer_new(ov, width, height),
    };
    if (!fresh[0] || !fresh[1]) {
        if (fresh[0]) bd_overlay_buffer_free(ov, fresh[0]);
        if (fresh[1]) bd_overlay_buffer_free(ov, fresh[1]);
        return -1;
    }
    struct bd_overlay_buffer *old[2] = { ov->buffers[0], ov->buffers[1] };
    ov->buffers[0] = fresh[0];
    ov->buffers[1] = fresh[1];
    for (int i = 0; i < 2; i++) {
        if (!old[i]) continue;
        old[i]->retired = 1;
        if (!old[i]->busy) bd_overlay_buffer_free(ov, old[i]);
    }
    return 0;
}

static int bd_overlay_input_region(struct bd_overlay *ov) {
    struct wl_region *region = wl_compositor_create_region(ov->compositor);
    if (!region) {
        bd_set_error("wl_compositor_create_region failed");
        return -1;
    }
    // An empty input region is Wayland's click-through contract. For a normal
    // HUD, the complete current canvas is the input region.
    if (!ov->click_through && ov->width > 0 && ov->height > 0)
        wl_region_add(region, 0, 0, ov->width, ov->height);
    wl_surface_set_input_region(ov->surface, region);
    wl_region_destroy(region);
    return 0;
}

static void bd_overlay_apply_geometry(struct bd_overlay *ov) {
    bd_overlay_clamp_position(ov->output->lx, ov->output->ly,
                              ov->output->lw, ov->output->lh,
                              ov->request_x, ov->request_y,
                              (uint32_t)ov->width, (uint32_t)ov->height,
                              &ov->placed_x, &ov->placed_y);
    wl_proxy_marshal_flags(ov->xdg_toplevel, 8 /* set_min_size */, NULL,
                           wl_proxy_get_version(ov->xdg_toplevel), 0,
                           ov->width, ov->height);
    wl_proxy_marshal_flags(ov->xdg_toplevel, 7 /* set_max_size */, NULL,
                           wl_proxy_get_version(ov->xdg_toplevel), 0,
                           ov->width, ov->height);
    wl_proxy_marshal_flags(ov->xdg_surface, 3 /* set_window_geometry */, NULL,
                           wl_proxy_get_version(ov->xdg_surface), 0,
                           0, 0, ov->width, ov->height);
}

static int bd_overlay_present(struct bd_overlay *ov) {
    if (!ov->visible || !ov->configured || !ov->present_queued ||
        ov->frame_pending)
        return 0;
    if (bd_overlay_ensure_buffers(ov, ov->width, ov->height) != 0)
        return -1;
    struct bd_overlay_buffer *b = NULL;
    for (int i = 0; i < 2; i++) {
        if (ov->buffers[i] && !ov->buffers[i]->busy) {
            b = ov->buffers[i];
            break;
        }
    }
    // Keep the newest pending frame. A release or frame callback retries this.
    if (!b) return 0;
    size_t bytes = (size_t)ov->width * (size_t)ov->height * 4u;
    int had_pending = ov->pending != NULL;
    const unsigned char *frame = had_pending ? ov->pending : ov->last_rgba;
    size_t frame_len = had_pending ? ov->pending_len : ov->last_len;
    if (frame && frame_len == bytes) {
        if (bd_overlay_rgba_to_shm(b->mem, b->stride, frame, b->stride,
                                   ov->width, ov->height, ov->format) != 0) {
            bd_set_error("queued overlay RGBA frame does not match its geometry");
            return -1;
        }
    } else {
        if (had_pending) {
            bd_set_error("queued overlay RGBA frame does not match its geometry");
            return -1;
        }
        // Showing a new geometry without a new update starts with a clear
        // canvas; the retained old-sized frame is not a valid source row set.
        memset(b->mem, 0, bytes);
    }
    if (bd_overlay_input_region(ov) != 0)
        return -1;
    wl_surface_attach(ov->surface, b->buffer, 0, 0);
    struct wl_callback *cb = wl_surface_frame(ov->surface);
    if (!cb) {
        bd_set_error("wl_surface_frame failed");
        return -1;
    }
    if (wl_callback_add_listener(cb, &bd_overlay_frame_listener, ov) != 0) {
        wl_callback_destroy(cb);
        bd_set_error("wl_callback_add_listener failed");
        return -1;
    }
    if (had_pending) {
        free(ov->pending);
        ov->pending = NULL;
        ov->pending_len = 0;
    }
    ov->frame_callback = cb;
    ov->frame_pending = 1;
    ov->present_queued = 0;
    b->busy = 1;
    wl_surface_damage(ov->surface, 0, 0, ov->width, ov->height);
    wl_surface_commit(ov->surface);
    return bd_overlay_flush(ov);
}

static void bd_overlay_retry_present(struct bd_overlay *ov) {
    if (ov->visible && !ov->frame_pending && ov->present_queued &&
        bd_overlay_present(ov) != 0)
        ov->callback_error = 1;
}

static void bd_overlay_frame_done(void *data, struct wl_callback *cb, uint32_t time) {
    (void)time;
    struct bd_overlay *ov = data;
    if (ov->frame_callback != cb) {
        // A cancelled callback from an earlier show/hide generation may already
        // be queued. Never let it clear a newer callback's state.
        wl_callback_destroy(cb);
        return;
    }
    ov->frame_callback = NULL;
    ov->frame_pending = 0;
    wl_callback_destroy(cb);
    bd_overlay_retry_present(ov);
}

static const struct wl_callback_listener bd_overlay_frame_listener = {
    .done = bd_overlay_frame_done,
};

static void bd_overlay_buffer_release(void *data, struct wl_buffer *buffer) {
    (void)buffer;
    struct bd_overlay_buffer *b = data;
    struct bd_overlay *ov = b->overlay;
    b->busy = 0;
    int active = ov->buffers[0] == b || ov->buffers[1] == b;
    if (b->retired || !active)
        bd_overlay_buffer_free(ov, b);
    bd_overlay_retry_present(ov);
}

static void bd_overlay_dispose(struct bd_overlay *ov) {
    if (!ov) return;
    if (ov->frame_callback) {
        wl_callback_destroy(ov->frame_callback);
        ov->frame_callback = NULL;
    }
    ov->frame_pending = 0;
    if (ov->surface) {
        wl_surface_attach(ov->surface, NULL, 0, 0);
        wl_surface_commit(ov->surface);
    }
    if (ov->xdg_toplevel)
        wl_proxy_marshal_flags(ov->xdg_toplevel, 0, NULL,
                               wl_proxy_get_version(ov->xdg_toplevel),
                               WL_MARSHAL_FLAG_DESTROY);
    if (ov->xdg_surface)
        wl_proxy_marshal_flags(ov->xdg_surface, 0, NULL,
                               wl_proxy_get_version(ov->xdg_surface),
                               WL_MARSHAL_FLAG_DESTROY);
    if (ov->surface) wl_surface_destroy(ov->surface);
    while (ov->all_buffers)
        bd_overlay_buffer_free(ov, ov->all_buffers);
    free(ov->pending);
    free(ov->last_rgba);
    if (ov->shm) wl_shm_release(ov->shm);
    if (ov->compositor) wl_compositor_destroy(ov->compositor);
    if (ov->wm_base)
        wl_proxy_marshal_flags(ov->wm_base, 0, NULL,
                               wl_proxy_get_version(ov->wm_base),
                               WL_MARSHAL_FLAG_DESTROY);
    if (ov->ctx && ov->ctx->display)
        (void)wl_display_flush(ov->ctx->display);
    if (ov->ctx) bd_ctx_free(ov->ctx);
    free(ov);
}

static struct bd_overlay *bd_overlay_create(const char *output_name,
                                             int32_t x, int32_t y,
                                             int32_t click_through) {
    struct bd_overlay *ov = calloc(1, sizeof(*ov));
    if (!ov) {
        bd_set_error("out of memory creating Wayland overlay");
        return NULL;
    }
    ov->click_through = click_through != 0;
    ov->request_x = x;
    ov->request_y = y;
    ov->ctx = bd_ctx_new();
    if (!ov->ctx) goto fail;
    if (bd_roundtrip(ov->ctx, BD_ROUNDTRIP_MS) != 0) goto fail;

    struct bd_global *wm_g = bd_find_global(ov->ctx, "xdg_wm_base");
    if (!wm_g) {
        bd_set_error("xdg-shell is unavailable; native Wayland overlay cannot be created");
        goto fail;
    }
    struct bd_global *shm_g = bd_find_global(ov->ctx, "wl_shm");
    if (!shm_g) {
        bd_set_error("wl_shm is unavailable; native Wayland overlay cannot be created");
        goto fail;
    }
    struct bd_global *comp_g = bd_find_global(ov->ctx, "wl_compositor");
    if (!comp_g) {
        bd_set_error("wl_compositor is unavailable; native Wayland overlay cannot be created");
        goto fail;
    }
    if (!bd_find_global(ov->ctx, "zxdg_output_manager_v1")) {
        bd_set_error("xdg-output is unavailable; overlay monitor selection cannot be resolved");
        goto fail;
    }

    ov->wm_base = wl_registry_bind(ov->ctx->registry, wm_g->name,
                                   &xdg_wm_base_iface, 1);
    ov->shm = wl_registry_bind(ov->ctx->registry, shm_g->name,
                               &wl_shm_interface, 1);
    ov->compositor = wl_registry_bind(ov->ctx->registry, comp_g->name,
                                      &wl_compositor_interface, 1);
    if (!ov->wm_base || !ov->shm || !ov->compositor) {
        bd_set_error("failed to bind xdg-shell/wl_shm/wl_compositor for overlay");
        goto fail;
    }
    wl_proxy_add_listener(ov->wm_base, (void (**)(void))&bd_xdg_wm_listener, ov);
    wl_shm_add_listener(ov->shm, &bd_overlay_shm_listener, ov);

    struct wl_proxy *output_mgr = bd_bind_xdg_manager(ov->ctx);
    bd_bind_outputs(ov->ctx);
    if (bd_roundtrip(ov->ctx, BD_ROUNDTRIP_MS) != 0) goto fail;
    bd_attach_xdg_outputs(ov->ctx, output_mgr);
    if (bd_roundtrip(ov->ctx, BD_ROUNDTRIP_MS) != 0) goto fail;
    if (ov->ctx->nouts == 0) {
        bd_set_error("compositor exposed no wl_output for overlay");
        goto fail;
    }
    if (!ov->have_argb && !ov->have_xrgb) {
        bd_set_error("wl_shm exposes neither ARGB8888 nor XRGB8888");
        goto fail;
    }
    ov->format = ov->have_argb ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888;

    if (output_name && output_name[0]) {
        for (int i = 0; i < ov->ctx->nouts; i++) {
            if (strcmp(ov->ctx->outs[i].name, output_name) == 0) {
                ov->output = &ov->ctx->outs[i];
                break;
            }
        }
        if (!ov->output) {
            bd_set_error("no Wayland output named '%s' for overlay", output_name);
            goto fail;
        }
    } else {
        ov->output = bd_overlay_output_at(ov->ctx, x, y);
        if (!ov->output) ov->output = &ov->ctx->outs[0];
    }

    ov->surface = wl_compositor_create_surface(ov->compositor);
    if (ov->surface)
        ov->xdg_surface = wl_proxy_marshal_constructor(
            ov->wm_base, 2 /* get_xdg_surface */, &xdg_surface_iface,
            NULL, ov->surface, NULL);
    if (ov->xdg_surface)
        ov->xdg_toplevel = wl_proxy_marshal_constructor(
            ov->xdg_surface, 1 /* get_toplevel */, &xdg_toplevel_iface, NULL, NULL);
    if (!ov->surface || !ov->xdg_surface || !ov->xdg_toplevel) {
        bd_set_error("failed to create wl_surface/xdg_surface/xdg_toplevel");
        goto fail;
    }
    wl_proxy_add_listener(ov->xdg_surface,
                          (void (**)(void))&bd_xdg_surface_listener, ov);
    wl_proxy_add_listener(ov->xdg_toplevel,
                          (void (**)(void))&bd_xdg_toplevel_listener, ov);
    wl_proxy_marshal_flags(ov->xdg_toplevel, 2 /* set_title */, NULL,
                           wl_proxy_get_version(ov->xdg_toplevel), 0, "BloodDrive");
    wl_proxy_marshal_flags(ov->xdg_toplevel, 3 /* set_app_id */, NULL,
                           wl_proxy_get_version(ov->xdg_toplevel), 0,
                           "blooddrive.overlay");
    if (ov->click_through && bd_overlay_input_region(ov) != 0) goto fail;

    // The first null commit elicits the mandatory initial xdg configure.
    wl_surface_commit(ov->surface);
    if (bd_overlay_flush(ov) != 0) goto fail;
    if (bd_wait_flag(ov->ctx, &ov->configured, BD_ROUNDTRIP_MS) != 0) {
        bd_set_error("xdg_surface did not send initial configure within %dms",
                     BD_ROUNDTRIP_MS);
        goto fail;
    }
    return ov;

fail:
    bd_overlay_dispose(ov);
    return NULL;
}

static int bd_overlay_show(void *handle, int32_t width, int32_t height) {
    struct bd_overlay *ov = handle;
    if (!ov || !ov->ctx || !ov->surface) {
        bd_set_error("Wayland overlay handle is invalid");
        return -1;
    }
    size_t bytes = 0;
    if (bd_overlay_frame_layout(width, height, 0, SIZE_MAX, &bytes, NULL) != 0)
        return -1;
    ov->width = width;
    ov->height = height;
    ov->visible = 1;
    ov->close_requested = 0;
    ov->callback_error = 0;
    ov->present_queued = 1;
    bd_overlay_apply_geometry(ov);
    if (bd_overlay_ensure_buffers(ov, width, height) != 0) return -1;
    return bd_overlay_present(ov);
}

static int bd_overlay_update(void *handle, const unsigned char *rgba,
                             size_t rgba_len, int32_t width, int32_t height,
                             int32_t src_stride) {
    struct bd_overlay *ov = handle;
    if (!ov || !ov->ctx || !ov->surface || !rgba) {
        bd_set_error("Wayland overlay update handle or RGBA frame is invalid");
        return -1;
    }
    size_t bytes = 0;
    int32_t tight = 0;
    if (bd_overlay_frame_layout(width, height, src_stride, rgba_len,
                                &bytes, &tight) != 0)
        return -1;
    unsigned char *copy = malloc(bytes);
    if (!copy) {
        bd_set_error("out of memory queueing overlay RGBA frame");
        return -1;
    }
    if (src_stride == 0) src_stride = tight;
    for (int32_t y = 0; y < height; y++)
        memcpy(copy + (size_t)y * (size_t)tight,
               rgba + (size_t)y * (size_t)src_stride, (size_t)tight);
    unsigned char *last = malloc(bytes);
    if (!last) {
        free(copy);
        bd_set_error("out of memory retaining overlay RGBA frame");
        return -1;
    }
    memcpy(last, copy, bytes);
    free(ov->last_rgba);
    ov->last_rgba = last;
    ov->last_len = bytes;
    free(ov->pending);
    ov->pending = copy;
    ov->pending_len = bytes;
    ov->width = width;
    ov->height = height;
    if (!ov->visible) return 0;
    ov->callback_error = 0;
    ov->present_queued = 1;
    bd_overlay_apply_geometry(ov);
    if (bd_overlay_ensure_buffers(ov, width, height) != 0) return -1;
    return bd_overlay_present(ov);
}

static int bd_overlay_hide(void *handle) {
    struct bd_overlay *ov = handle;
    if (!ov || !ov->ctx || !ov->surface) {
        bd_set_error("Wayland overlay handle is invalid");
        return -1;
    }
    ov->visible = 0;
    ov->callback_error = 0;
    if (ov->frame_callback) {
        wl_callback_destroy(ov->frame_callback);
        ov->frame_callback = NULL;
    }
    ov->frame_pending = 0;
    ov->present_queued = 0;
    free(ov->pending);
    ov->pending = NULL;
    ov->pending_len = 0;
    wl_surface_attach(ov->surface, NULL, 0, 0);
    wl_surface_commit(ov->surface);
    return bd_overlay_flush(ov);
}

static int bd_overlay_poll(void *handle, int32_t timeout_ms) {
    struct bd_overlay *ov = handle;
    if (!ov || !ov->ctx || !ov->ctx->display) {
        bd_set_error("Wayland overlay poll handle is invalid");
        return -1;
    }
    if (wl_display_dispatch_pending(ov->ctx->display) < 0) {
        bd_set_error("Wayland overlay dispatch failed");
        return -1;
    }
    if (ov->callback_error) return -1;
    if (ov->needs_flush && bd_overlay_flush(ov) != 0) return -1;
    struct pollfd pfd = {
        .fd = wl_display_get_fd(ov->ctx->display),
        .events = POLLIN | (ov->needs_flush ? POLLOUT : 0),
        .revents = 0,
    };
    int ready = poll(&pfd, 1, timeout_ms);
    if (ready < 0) {
        if (errno == EINTR) return 0;
        bd_set_error("Wayland overlay poll: %s", strerror(errno));
        return -1;
    }
    if (ready > 0 && (pfd.revents & POLLIN)) {
        if (wl_display_dispatch(ov->ctx->display) < 0) {
            bd_set_error("Wayland overlay event dispatch failed");
            return -1;
        }
    } else if (ready > 0 && (pfd.revents & POLLOUT)) {
        if (bd_overlay_flush(ov) != 0) return -1;
    } else if (ready > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
        bd_set_error("Wayland overlay display socket failed");
        return -1;
    }
    if (wl_display_dispatch_pending(ov->ctx->display) < 0) {
        bd_set_error("Wayland overlay pending dispatch failed");
        return -1;
    }
    if (ov->needs_flush && bd_overlay_flush(ov) != 0) return -1;
    if (ov->callback_error) return -1;
    return ov->close_requested ? 1 : 0;
}

// =====================================================================
// AT-SPI through native libatspi (dynamically loaded; no new link dependency).
// =====================================================================

#define BD_ATSPI_MAX_NODES 8192
#define BD_ATSPI_MAX_DEPTH 32
#define BD_ATSPI_STATE_ACTIVE 1
#define BD_ATSPI_STATE_FOCUSED 13
#define BD_ATSPI_STATE_SHOWING 28
#define BD_ATSPI_STATE_VISIBLE 30

typedef struct {
    void *atspi;
    void *gobject;
    void *glib;
    int (*init)(void);
    int (*exit)(void);
    void *(*get_desktop)(int);
    int (*child_count)(void *, void **);
    void *(*child_at)(void *, int, void **);
    char *(*name)(void *, void **);
    char *(*description)(void *, void **);
    char *(*role_name)(void *, void **);
    void *(*state_set)(void *);
    int (*state_contains)(void *, int);
    void *(*get_component)(void *); // atspi_accessible_get_component has no GError parameter
    void *(*component_extents)(void *, int, void **);
    char *(*accessible_id)(void *, void **);
    int (*process_id)(void *, void **);
    void *(*get_action)(void *);
    int (*action_get_n_actions)(void *, void **);
    char *(*action_get_action_name)(void *, int, void **);
    char *(*action_get_localized_name)(void *, int, void **);
    int (*action_do_action)(void *, int, void **);
    void *(*get_editable_text)(void *);
    void *(*get_text)(void *);
    int (*editable_insert_text)(void *, int, const char *, int, void **);
    int (*editable_delete_text)(void *, int, int, void **);
    int (*editable_set_text_contents)(void *, const char *, int, void **);
    int (*text_get_character_count)(void *, void **);
    int (*text_set_selection)(void *, int, int, void **);
    int (*text_get_n_selections)(void *, void **);
    int (*text_get_selection)(void *, int, int *, int *, void **);
    void *(*object_ref)(void *);
    int (*component_grab_focus)(void *, void **);
    void (*object_unref)(void *);
    void (*free_mem)(void *);
} BdAtSpiApi;

static BdAtSpiApi bd_atspi;
static int bd_atspi_load_state = 0; // 0 unloaded, 1 loaded, -1 unavailable

/* libatspi can block for seconds when the accessibility bus is unavailable.
 * Keep semantic discovery bounded so a one-shot observation does not stall for
 * the entire D-Bus timeout. The shim is single-threaded per process. */
static volatile sig_atomic_t bd_atspi_timer_fired = 0;
static struct sigaction bd_atspi_old_alarm;
static sigset_t bd_atspi_old_mask;

static void bd_atspi_timer_handler(int signal_number) {
    (void)signal_number;
    bd_atspi_timer_fired = 1;
}

static void bd_atspi_timer_start_us(unsigned usec) {
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = bd_atspi_timer_handler;
    sigemptyset(&action.sa_mask);
    bd_atspi_timer_fired = 0;
    (void)sigaction(SIGALRM, &action, &bd_atspi_old_alarm);
    sigset_t alarm_set;
    sigemptyset(&alarm_set);
    sigaddset(&alarm_set, SIGALRM);
    (void)sigprocmask(SIG_UNBLOCK, &alarm_set, &bd_atspi_old_mask);
    struct itimerval timer;
    memset(&timer, 0, sizeof(timer));
    timer.it_value.tv_sec = usec / 1000000u;
    timer.it_value.tv_usec = usec % 1000000u;
    (void)setitimer(ITIMER_REAL, &timer, NULL);
}

static void bd_atspi_timer_start(void) {
    bd_atspi_timer_start_us(1000000u);
}

static int bd_atspi_timer_finish(void) {
    struct itimerval timer;
    memset(&timer, 0, sizeof(timer));
    (void)setitimer(ITIMER_REAL, &timer, NULL);
    (void)sigaction(SIGALRM, &bd_atspi_old_alarm, NULL);
    (void)sigprocmask(SIG_SETMASK, &bd_atspi_old_mask, NULL);
    return bd_atspi_timer_fired;
}

static void bd_atspi_cleanup(void) {
    if (bd_atspi_load_state == 1 && bd_atspi.exit) bd_atspi.exit();
}

static int bd_atspi_load(void) {
    if (bd_atspi_load_state == 1) return 1;
    if (bd_atspi_load_state < 0) return 0;
    memset(&bd_atspi, 0, sizeof(bd_atspi));
    bd_atspi.atspi = dlopen("libatspi.so.0", RTLD_NOW | RTLD_LOCAL);
    bd_atspi.gobject = dlopen("libgobject-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
    bd_atspi.glib = dlopen("libglib-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!bd_atspi.atspi || !bd_atspi.gobject || !bd_atspi.glib) {
        bd_set_error("AT-SPI libraries unavailable: %s", dlerror());
        bd_atspi_load_state = -1;
        return 0;
    }
#define BD_ATSPI_LOAD(field, library, symbol) \
    do { \
        *(void **)(&bd_atspi.field) = dlsym(library, symbol); \
        if (!bd_atspi.field) { \
            bd_set_error("libatspi symbol %s is unavailable", symbol); \
            bd_atspi_load_state = -1; \
            return 0; \
        } \
    } while (0)
    BD_ATSPI_LOAD(init, bd_atspi.atspi, "atspi_init");
    BD_ATSPI_LOAD(exit, bd_atspi.atspi, "atspi_exit");
    BD_ATSPI_LOAD(get_desktop, bd_atspi.atspi, "atspi_get_desktop");
    BD_ATSPI_LOAD(child_count, bd_atspi.atspi, "atspi_accessible_get_child_count");
    BD_ATSPI_LOAD(child_at, bd_atspi.atspi, "atspi_accessible_get_child_at_index");
    BD_ATSPI_LOAD(name, bd_atspi.atspi, "atspi_accessible_get_name");
    BD_ATSPI_LOAD(description, bd_atspi.atspi, "atspi_accessible_get_description");
    BD_ATSPI_LOAD(role_name, bd_atspi.atspi, "atspi_accessible_get_role_name");
    BD_ATSPI_LOAD(state_set, bd_atspi.atspi, "atspi_accessible_get_state_set");
    BD_ATSPI_LOAD(state_contains, bd_atspi.atspi, "atspi_state_set_contains");
    BD_ATSPI_LOAD(get_component, bd_atspi.atspi, "atspi_accessible_get_component");
    BD_ATSPI_LOAD(component_extents, bd_atspi.atspi, "atspi_component_get_extents");
    // Stable object identifiers and process ids are optional on older
    // libatspi releases. The shim has a structural-path fallback for ids and
    // simply reports pid=0 when the process-id query is unavailable.
    *(void **)(&bd_atspi.accessible_id) = dlsym(bd_atspi.atspi, "atspi_accessible_get_accessible_id");
    *(void **)(&bd_atspi.process_id) = dlsym(bd_atspi.atspi, "atspi_accessible_get_process_id");
    // Action support is optional too: tree/focus queries and editable-text
    // insertion must continue to work when no Action interface is exposed.
    *(void **)(&bd_atspi.get_action) = dlsym(bd_atspi.atspi, "atspi_accessible_get_action");
    *(void **)(&bd_atspi.action_get_n_actions) = dlsym(bd_atspi.atspi, "atspi_action_get_n_actions");
    *(void **)(&bd_atspi.action_get_action_name) = dlsym(bd_atspi.atspi, "atspi_action_get_action_name");
    *(void **)(&bd_atspi.action_get_localized_name) = dlsym(bd_atspi.atspi, "atspi_action_get_localized_name");
    *(void **)(&bd_atspi.action_do_action) = dlsym(bd_atspi.atspi, "atspi_action_do_action");
    // Editable-text insertion is optional: tree/focus queries remain available
    // on AT-SPI implementations without the EditableText interface.
    *(void **)(&bd_atspi.get_editable_text) = dlsym(bd_atspi.atspi, "atspi_accessible_get_editable_text");
    *(void **)(&bd_atspi.get_text) = dlsym(bd_atspi.atspi, "atspi_accessible_get_text");
    *(void **)(&bd_atspi.editable_insert_text) = dlsym(bd_atspi.atspi, "atspi_editable_text_insert_text");
    *(void **)(&bd_atspi.editable_delete_text) = dlsym(bd_atspi.atspi, "atspi_editable_text_delete_text");
    *(void **)(&bd_atspi.editable_set_text_contents) = dlsym(bd_atspi.atspi, "atspi_editable_text_set_text_contents");
    *(void **)(&bd_atspi.text_get_character_count) = dlsym(bd_atspi.atspi, "atspi_text_get_character_count");
    *(void **)(&bd_atspi.text_set_selection) = dlsym(bd_atspi.atspi, "atspi_text_set_selection");
    *(void **)(&bd_atspi.text_get_n_selections) = dlsym(bd_atspi.atspi, "atspi_text_get_n_selections");
    *(void **)(&bd_atspi.text_get_selection) = dlsym(bd_atspi.atspi, "atspi_text_get_selection");
    *(void **)(&bd_atspi.object_ref) = dlsym(bd_atspi.gobject, "g_object_ref");
    *(void **)(&bd_atspi.component_grab_focus) = dlsym(bd_atspi.atspi, "atspi_component_grab_focus");
    BD_ATSPI_LOAD(object_unref, bd_atspi.gobject, "g_object_unref");
    BD_ATSPI_LOAD(free_mem, bd_atspi.glib, "g_free");
#undef BD_ATSPI_LOAD
    bd_atspi_timer_start();
    int init_rc = bd_atspi.init();
    if (bd_atspi_timer_finish()) {
        bd_set_error("libatspi initialization timed out (accessibility bus unavailable)");
        bd_atspi_load_state = -1;
        return 0;
    }
    if (init_rc < 0 || init_rc > 1) { // 0 initialized, 1 already initialized
        bd_set_error("libatspi initialization failed (accessibility bus unavailable)");
        bd_atspi_load_state = -1;
        return 0;
    }
    bd_atspi_load_state = 1;
    (void)atexit(bd_atspi_cleanup);
    return 1;
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int failed;
} BdAtSpiText;

static void bd_atspi_text_reserve(BdAtSpiText *text, size_t extra) {
    if (text->failed || extra > 4 * 1024 * 1024 - text->len) {
        text->failed = 1;
        return;
    }
    size_t need = text->len + extra + 1;
    if (need <= text->cap) return;
    size_t cap = text->cap ? text->cap : 65536;
    while (cap < need) cap *= 2;
    char *data = realloc(text->data, cap);
    if (!data) {
        text->failed = 1;
        return;
    }
    text->data = data;
    text->cap = cap;
}

static void bd_atspi_text_append(BdAtSpiText *text, const char *fmt, ...) {
    if (text->failed) return;
    va_list ap;
    va_start(ap, fmt);
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (n < 0) {
        text->failed = 1;
        va_end(ap);
        return;
    }
    bd_atspi_text_reserve(text, (size_t)n);
    if (!text->failed) {
        vsnprintf(text->data + text->len, text->cap - text->len, fmt, ap);
        text->len += (size_t)n;
    }
    va_end(ap);
}

static char *bd_atspi_take_string(char *value) {
    if (!value) return strdup("");
    char *copy = strdup(value);
    bd_atspi.free_mem(value);
    if (!copy) bd_set_error("out of memory copying an AT-SPI string");
    return copy ? copy : strdup("");
}

static void bd_atspi_clean(char *value) {
    if (!value) return;
    for (char *p = value; *p; p++) {
        if (*p == '\x1f' || *p == '\x1e' || *p == '\r' || *p == '\n') *p = ' ';
    }
}

typedef enum {
    BD_ATSPI_TREE,
    BD_ATSPI_FOCUS,
    BD_ATSPI_FOREGROUND_ACTIVE,
    BD_ATSPI_FOREGROUND_FOCUSED,
    BD_ATSPI_FOREGROUND,
    BD_ATSPI_FOREGROUND_FAST,
    BD_ATSPI_OBSERVE,
    BD_ATSPI_BUTTONS,
    BD_ATSPI_PRESS,
} BdAtSpiMode;

typedef struct {
    char *application;
    char *window;
    char *label;
    uint64_t pid;
    uint64_t count;
} BdAtSpiPressKey;

typedef struct {
    BdAtSpiMode mode;
    BdAtSpiText text;
    unsigned nodes;
    int truncated;
    int found;
    BdAtSpiPressKey *press_keys;
    size_t press_key_count;
    size_t press_key_cap;
    const char *wanted_application;
    const char *wanted_label;
    const char *wanted_window;
    const char *wanted_element_token;
    uint64_t wanted_pid;
    uint64_t wanted_press_index;
    unsigned matches;
    void *press_object;
    int press_object_refed;
} BdAtSpiWalk;

typedef struct {
    int x, y, width, height;
} BdAtSpiRect;

static int bd_atspi_window_role(const char *role) {
    return strcmp(role, "frame") == 0 || strcmp(role, "window") == 0 ||
           strcmp(role, "dialog") == 0 || strcmp(role, "alert") == 0;
}

static int bd_atspi_push_button_role(const char *role) {
    // AT-SPI names the push-button role "push button" on most toolkits, but
    // GNOME Shell and some ATK bridges expose the generic "button" role.
    return role && (strcmp(role, "push button") == 0 || strcmp(role, "button") == 0);
}

static void bd_atspi_walk_clear(BdAtSpiWalk *walk) {
    for (size_t i = 0; i < walk->press_key_count; i++) {
        free(walk->press_keys[i].application);
        free(walk->press_keys[i].window);
        free(walk->press_keys[i].label);
    }
    free(walk->press_keys);
    walk->press_keys = NULL;
    walk->press_key_count = 0;
    walk->press_key_cap = 0;
}

// Press indices are assigned in native tree order within one application,
// process, window and label. They disambiguate repeated labels without making
// the element token depend on a snapshot's walk index.
static uint64_t bd_atspi_next_press_index(BdAtSpiWalk *walk, const char *application,
                                          uint64_t pid, const char *window,
                                          const char *label) {
    for (size_t i = 0; i < walk->press_key_count; i++) {
        BdAtSpiPressKey *key = &walk->press_keys[i];
        if (key->pid == pid && strcmp(key->application, application) == 0 &&
            strcmp(key->window, window) == 0 && strcmp(key->label, label) == 0) {
            uint64_t index = key->count++;
            return index;
        }
    }
    if (walk->press_key_count == walk->press_key_cap) {
        size_t cap = walk->press_key_cap ? walk->press_key_cap * 2 : 16;
        BdAtSpiPressKey *keys = realloc(walk->press_keys, cap * sizeof(*keys));
        if (!keys) {
            walk->truncated = 1;
            return 0;
        }
        walk->press_keys = keys;
        walk->press_key_cap = cap;
    }
    BdAtSpiPressKey *key = &walk->press_keys[walk->press_key_count];
    memset(key, 0, sizeof(*key));
    key->application = strdup(application);
    key->window = strdup(window);
    key->label = strdup(label);
    if (!key->application || !key->window || !key->label) {
        free(key->application);
        free(key->window);
        free(key->label);
        memset(key, 0, sizeof(*key));
        walk->truncated = 1;
        return 0;
    }
    key->pid = pid;
    key->count = 1;
    walk->press_key_count++;
    return 0;
}

static BdAtSpiRect bd_atspi_extents(void *object) {
    BdAtSpiRect rect = {0, 0, 0, 0};
    void *component = bd_atspi.get_component(object);
    if (!component) return rect;
    // AtspiRect is a four-gint boxed value; ATSPI_COORD_TYPE_SCREEN == 0.
    int *value = bd_atspi.component_extents(component, 0, NULL);
    if (value) {
        rect.x = value[0];
        rect.y = value[1];
        rect.width = value[2];
        rect.height = value[3];
        bd_atspi.free_mem(value);
    }
    bd_atspi.object_unref(component);
    return rect;
}

static void bd_atspi_walk(BdAtSpiWalk *walk, void *object, int depth,
                          const char *inherited_app, const char *inherited_window,
                          uint64_t inherited_pid, const char *path) {
    if (!object || walk->found || walk->truncated || bd_atspi_timer_fired) return;
    if (walk->nodes >= BD_ATSPI_MAX_NODES) {
        walk->truncated = 1;
        return;
    }
    walk->nodes++;
    // Lean modes (foreground-fast, observation) never consume the description
    // field; skipping the libatspi call saves a round trip per node while the
    // empty field keeps the record shape intact for parse_atspi_node.
    int lean = walk->mode == BD_ATSPI_FOREGROUND_FAST || walk->mode == BD_ATSPI_OBSERVE;
    char *role = bd_atspi_take_string(bd_atspi.role_name(object, NULL));
    char *name = bd_atspi_take_string(bd_atspi.name(object, NULL));
    char *description = lean ? bd_atspi_take_string(NULL)
                             : bd_atspi_take_string(bd_atspi.description(object, NULL));
    if (bd_atspi_timer_fired) {
        free(role); free(name); free(description);
        walk->truncated = 1;
        return;
    }
    if (!role || !name || !description) {
        free(role); free(name); free(description);
        walk->truncated = 1;
        return;
    }
    bd_atspi_clean(role);
    bd_atspi_clean(name);
    bd_atspi_clean(description);

    // Prefer the native stable accessible id. The path fallback remains stable
    // for older libatspi versions as long as the native tree order is stable;
    // press-index binding still handles repeated labels in that case.
    char fallback_token[1200];
    int path_len = snprintf(fallback_token, sizeof(fallback_token), "path:%s", path);
    if (path_len < 0 || (size_t)path_len >= sizeof(fallback_token)) {
        free(role); free(name); free(description);
        walk->truncated = 1;
        return;
    }
    char *native_id = NULL;
    const char *element_token = fallback_token;
    // Foreground-fast never binds press targets, so the structural path token
    // is enough; the other modes keep the native stable accessible id.
    if (bd_atspi.accessible_id && walk->mode != BD_ATSPI_FOREGROUND_FAST) {
        native_id = bd_atspi_take_string(bd_atspi.accessible_id(object, NULL));
        if (native_id && native_id[0]) {
            bd_atspi_clean(native_id);
            element_token = native_id;
        }
    }

    const char *app = inherited_app;
    const char *window = inherited_window;
    uint64_t pid = inherited_pid;
    if (strcmp(role, "application") == 0) {
        app = name;
        window = "";
        if (bd_atspi.process_id) {
            int native_pid = bd_atspi.process_id(object, NULL);
            pid = native_pid > 0 ? (uint64_t)native_pid : 0;
        }
    }
    if (bd_atspi_window_role(role)) window = name[0] ? name : fallback_token;

    int is_button = bd_atspi_push_button_role(role);
    uint64_t press_index = 0;
    if (is_button) {
        press_index = bd_atspi_next_press_index(walk, app ? app : "", pid,
                                                window ? window : "", name);
        if (walk->truncated) {
            free(native_id);
            free(role); free(name); free(description);
            return;
        }
    }

    int active = 0, focused = 0, showing = 0, visible = 0;
    void *states = bd_atspi.state_set(object);
    if (states) {
        active = bd_atspi.state_contains(states, BD_ATSPI_STATE_ACTIVE);
        focused = bd_atspi.state_contains(states, BD_ATSPI_STATE_FOCUSED);
        showing = bd_atspi.state_contains(states, BD_ATSPI_STATE_SHOWING);
        visible = bd_atspi.state_contains(states, BD_ATSPI_STATE_VISIBLE);
        bd_atspi.object_unref(states);
    }
    int window_node = bd_atspi_window_role(role);
    int match = (walk->mode == BD_ATSPI_FOCUS && focused) ||
                (walk->mode == BD_ATSPI_FOREGROUND_ACTIVE && window_node && active) ||
                (walk->mode == BD_ATSPI_FOREGROUND_FOCUSED && window_node && focused) ||
                (walk->mode == BD_ATSPI_FOREGROUND && window_node && (active || focused)) ||
                (walk->mode == BD_ATSPI_FOREGROUND_FAST && window_node && (active || focused)) ||
                (walk->mode == BD_ATSPI_OBSERVE && window_node && (active || focused));
    int emit = walk->mode == BD_ATSPI_TREE ||
               (walk->mode == BD_ATSPI_BUTTONS && is_button) ||
               (walk->mode == BD_ATSPI_OBSERVE && is_button) || match;
    if (emit) {
        BdAtSpiRect rect = bd_atspi_extents(object);
        // Keep the original 15 fields unchanged. The optional suffix carries
        // pid, window, stable element token and press index (fields 15..18).
        bd_atspi_text_append(&walk->text,
            "N\x1f%d\x1f" "atspi-%06u\x1f%s\x1f%s\x1f%s\x1f%s\x1f%d\x1f%d\x1f%d\x1f%d\x1f%d\x1f%d\x1f%d\x1f%d",
            depth, walk->nodes, app ? app : "", role, name, description,
            active != 0, focused != 0, showing != 0, visible != 0,
            rect.x, rect.y, rect.width, rect.height);
        bd_atspi_text_append(&walk->text, "\x1f%llu\x1f%s\x1f%s\x1f%llu\x1e",
                             (unsigned long long)pid, window ? window : "",
                             element_token, (unsigned long long)press_index);
        if (walk->text.failed) walk->truncated = 1;
    }
    if (match) {
        // Foreground-fast only needs the strongest candidate: an active
        // window outranks every focused-only match.  A focused-only match
        // must keep scanning because a later active window wins.
        if (walk->mode == BD_ATSPI_FOREGROUND_FAST && active) walk->found = 1;
        else if (walk->mode != BD_ATSPI_FOREGROUND && walk->mode != BD_ATSPI_OBSERVE) walk->found = 1;
    }

    if (walk->mode == BD_ATSPI_PRESS && is_button &&
        strcmp(app ? app : "", walk->wanted_application) == 0 &&
        strcmp(name, walk->wanted_label) == 0 &&
        strcmp(window ? window : "", walk->wanted_window) == 0 &&
        strcmp(element_token, walk->wanted_element_token) == 0 &&
        pid == walk->wanted_pid && press_index == walk->wanted_press_index) {
        walk->matches++;
        if (walk->matches == 1) {
            if (bd_atspi.object_ref) {
                walk->press_object = bd_atspi.object_ref(object);
                walk->press_object_refed = walk->press_object != NULL;
            } else {
                // The desktop and its parents remain alive until do_action.
                walk->press_object = object;
            }
        }
    }

    if (!walk->found && !walk->truncated) {
        int children = bd_atspi.child_count(object, NULL);
        int max_depth = BD_ATSPI_MAX_DEPTH;
        // A top-level foreground scan needs desktop -> application -> window,
        // not every panel/label below it.  The shallow scan is partial but is
        // sufficient for active-first window selection.
        if (walk->mode == BD_ATSPI_FOREGROUND_FAST) max_depth = 3;
        if (children > 0 && depth < max_depth) {
            for (int i = 0; i < children && !walk->found && !walk->truncated; i++) {
                void *child = bd_atspi.child_at(object, i, NULL);
                if (!child) continue;
                char child_path[1024];
                int child_len = snprintf(child_path, sizeof(child_path), "%s/%d", path, i);
                if (child_len < 0 || (size_t)child_len >= sizeof(child_path)) {
                    bd_atspi.object_unref(child);
                    walk->truncated = 1;
                    break;
                }
                bd_atspi_walk(walk, child, depth + 1, app, window, pid, child_path);
                bd_atspi.object_unref(child);
            }
        }
    }
    free(native_id);
    free(role);
    free(name);
    free(description);
}

static void *bd_atspi_find_editable(void *object, int depth, int focused_only, void **text_out, void **accessible_out) {
    if (text_out) *text_out = NULL;
    if (accessible_out) *accessible_out = NULL;
    if (!object || depth > BD_ATSPI_MAX_DEPTH || !bd_atspi.get_editable_text) return NULL;
    char *role = bd_atspi_take_string(bd_atspi.role_name(object, NULL));
    int is_text_box = role && (strstr(role, "text box") != NULL || strcmp(role, "text") == 0 ||
                               strstr(role, "edit") != NULL || strcmp(role, "entry") == 0);
    int focused = 0;
    if (is_text_box) {
        void *states = bd_atspi.state_set(object);
        if (states) {
            // AT-SPI implementations differ in whether they expose focus on
            // the text box or only on its containing window. Accept either
            // the documented focused bit or the commonly used bit 17.
            focused = bd_atspi.state_contains(states, BD_ATSPI_STATE_FOCUSED) ||
                      bd_atspi.state_contains(states, 17);
            bd_atspi.object_unref(states);
        }
        if ((!focused_only || focused) && bd_atspi.editable_insert_text) {
            void *editable = bd_atspi.get_editable_text(object);
            if (editable) {
                if (text_out && bd_atspi.get_text) *text_out = bd_atspi.get_text(object);
                if (accessible_out && bd_atspi.object_ref) *accessible_out = bd_atspi.object_ref(object);
                free(role);
                return editable;
            }
        }
    }
    free(role);
    int children = bd_atspi.child_count(object, NULL);
    for (int i = 0; i < children; i++) {
        void *child = bd_atspi.child_at(object, i, NULL);
        if (!child) continue;
        void *found = bd_atspi_find_editable(child, depth + 1, focused_only, text_out, accessible_out);
        bd_atspi.object_unref(child);
        if (found) return found;
    }
    return NULL;
}

static int bd_atspi_replace_all = 0;

long blooddrive_atspi_insert_text(const char *text) {
    if (!text) {
        bd_set_error("AT-SPI text insertion received a null string");
        return -1;
    }
    if (!bd_atspi_load()) return -1;
    if (!bd_atspi.get_editable_text || !bd_atspi.editable_insert_text) {
        bd_set_error("AT-SPI EditableText insertion is unavailable");
        return -1;
    }
    void *desktop = bd_atspi.get_desktop(0);
    if (!desktop) {
        bd_set_error("libatspi returned no desktop for text insertion");
        return -1;
    }
    void *text_iface = NULL;
    void *editable = bd_atspi_find_editable(desktop, 0, 1, &text_iface, NULL);
    if (!editable) editable = bd_atspi_find_editable(desktop, 0, 0, &text_iface, NULL);
    bd_atspi.object_unref(desktop);
    if (!editable) {
        bd_set_error("no editable AT-SPI text box is available");
        return -1;
    }
    int inserted = 0;
    if (bd_atspi_replace_all && bd_atspi.editable_set_text_contents) {
        inserted = bd_atspi.editable_set_text_contents(editable, text, (int)strlen(text), NULL);
        bd_atspi_replace_all = 0;
    }
    if (!inserted && text_iface && bd_atspi.editable_delete_text && bd_atspi.text_get_n_selections &&
        bd_atspi.text_get_selection) {
        int selections = bd_atspi.text_get_n_selections(text_iface, NULL);
        if (selections > 0) {
            int start = 0, end = 0;
            if (bd_atspi.text_get_selection(text_iface, 0, &start, &end, NULL)) {
                if (bd_atspi.editable_delete_text(editable, start, end - start, NULL)) {
                    inserted = bd_atspi.editable_insert_text(editable, start, text, (int)strlen(text), NULL);
                }
            }
        }
    }
    if (!inserted) inserted = bd_atspi.editable_insert_text(editable, 0, text, (int)strlen(text), NULL);
    if (text_iface) bd_atspi.object_unref(text_iface);
    bd_atspi.object_unref(editable);
    if (!inserted) {
        bd_set_error("AT-SPI EditableText.InsertText failed");
        return -1;
    }
    return 0;
}

long blooddrive_atspi_focus_editable(void) {
    if (!bd_atspi_load() || !bd_atspi.object_ref || !bd_atspi.get_component ||
        !bd_atspi.component_grab_focus) return -1;
    void *desktop = bd_atspi.get_desktop(0);
    if (!desktop) return -1;
    void *text_iface = NULL, *accessible = NULL;
    void *editable = bd_atspi_find_editable(desktop, 0, 1, &text_iface, &accessible);
    if (!editable) editable = bd_atspi_find_editable(desktop, 0, 0, &text_iface, &accessible);
    bd_atspi.object_unref(desktop);
    if (!editable || !accessible) {
        if (editable) bd_atspi.object_unref(editable);
        if (text_iface) bd_atspi.object_unref(text_iface);
        if (accessible) bd_atspi.object_unref(accessible);
        return -1;
    }
    void *component = bd_atspi.get_component(accessible);
    int ok = component && bd_atspi.component_grab_focus(component, NULL);
    if (component) bd_atspi.object_unref(component);
    bd_atspi.object_unref(accessible);
    if (text_iface) bd_atspi.object_unref(text_iface);
    bd_atspi.object_unref(editable);
    return ok ? 0 : -1;
}

long blooddrive_atspi_select_all(void) {
    (void)blooddrive_atspi_focus_editable();
    if (!bd_atspi_load()) return -1;
    if (!bd_atspi.get_editable_text || !bd_atspi.get_text || !bd_atspi.text_get_character_count ||
        !bd_atspi.text_set_selection) return -1;
    void *desktop = bd_atspi.get_desktop(0);
    if (!desktop) return -1;
    void *text_iface = NULL;
    void *editable = bd_atspi_find_editable(desktop, 0, 1, &text_iface, NULL);
    if (!editable) editable = bd_atspi_find_editable(desktop, 0, 0, &text_iface, NULL);
    bd_atspi.object_unref(desktop);
    if (!editable || !text_iface) {
        if (editable) bd_atspi.object_unref(editable);
        if (text_iface) bd_atspi.object_unref(text_iface);
        return -1;
    }
    int count = bd_atspi.text_get_character_count(text_iface, NULL);
    int ok = count >= 0 && bd_atspi.text_set_selection(text_iface, 0, count, NULL);
    bd_atspi.object_unref(text_iface);
    bd_atspi.object_unref(editable);
    return ok ? 0 : -1;
}

static int bd_atspi_ctrl_down = 0;
static int bd_atspi_ctrl_a_handled = 0;

long blooddrive_atspi_key_event(const char *key, int pressed) {
    if (!key) return 0;
    if (strcasecmp(key, "ctrl") == 0 || strcasecmp(key, "control") == 0) {
        bd_atspi_ctrl_down = pressed != 0;
        return 0;
    }
    if (pressed && bd_atspi_ctrl_down && strcasecmp(key, "s") == 0) {
        (void)blooddrive_atspi_focus_editable();
    }
    if (strcasecmp(key, "a") == 0) {
        if (pressed && bd_atspi_ctrl_down) {
            if (blooddrive_atspi_select_all() == 0) {
                bd_atspi_ctrl_a_handled = 1;
                bd_atspi_replace_all = 1;
                return 1;
            }
        } else if (!pressed && bd_atspi_ctrl_a_handled) {
            bd_atspi_ctrl_a_handled = 0;
            return 1;
        }
    }
    return 0;
}

static const char *bd_atspi_mode_name(BdAtSpiMode mode) {
    switch (mode) {
        case BD_ATSPI_FOCUS: return "focus";
        case BD_ATSPI_FOREGROUND_ACTIVE: return "foreground-active";
        case BD_ATSPI_FOREGROUND_FOCUSED: return "foreground-focused";
        case BD_ATSPI_FOREGROUND: return "foreground";
        case BD_ATSPI_FOREGROUND_FAST: return "foreground-fast";
        case BD_ATSPI_OBSERVE: return "observation";
        case BD_ATSPI_BUTTONS: return "buttons";
        case BD_ATSPI_PRESS: return "press";
        default: return "tree";
    }
}

static long bd_atspi_run(BdAtSpiMode mode, char *dst, size_t cap, int *found) {
    if (found) *found = 0;
    if (!dst || !cap) {
        bd_set_error("AT-SPI output buffer is empty");
        return -1;
    }
    if (!bd_atspi_load()) return -1;
    // Foreground-fast and the metadata observation walk share the 30ms gate;
    // the remaining bounded walks keep the 1s discovery budget.
    bd_atspi_timer_start_us((mode == BD_ATSPI_FOREGROUND_FAST || mode == BD_ATSPI_OBSERVE)
                                ? 30000u : 1000000u);
    void *desktop = bd_atspi.get_desktop(0);
    if (!desktop) {
        (void)bd_atspi_timer_finish();
        bd_set_error("libatspi returned no desktop (accessibility bus unavailable)");
        return -1;
    }
    BdAtSpiWalk walk;
    memset(&walk, 0, sizeof(walk));
    walk.mode = mode;
    bd_atspi_walk(&walk, desktop, 0, "", "", 0, "root");
    bd_atspi.object_unref(desktop);
    bd_atspi_walk_clear(&walk);
    int timed_out = bd_atspi_timer_finish();
    if (timed_out && (mode == BD_ATSPI_FOREGROUND_FAST || mode == BD_ATSPI_OBSERVE))
        // The shallow foreground scan and the metadata observation walk may
        // stop before every node.  Their partial active/focused/button
        // snapshot is still usable; Blood marks it truncated and falls back
        // only when it contains no window.
        walk.truncated = 1;
    if (timed_out && mode != BD_ATSPI_FOREGROUND_FAST && mode != BD_ATSPI_OBSERVE) {
        free(walk.text.data);
        bd_set_error("libatspi tree walk timed out (accessibility bus unavailable)");
        return -1;
    }

    BdAtSpiText out = {0};
    bd_atspi_text_append(&out, "H\x1f" "atspi-v1\x1f" "backend=libatspi\x1f" "mode=%s\x1f" "truncated=%d\x1e",
                         bd_atspi_mode_name(mode), walk.truncated);
    if (walk.text.len) bd_atspi_text_append(&out, "%s", walk.text.data);
    free(walk.text.data);
    if (out.failed || out.len >= cap) {
        free(out.data);
        bd_set_error("AT-SPI %s result is too large or truncated", bd_atspi_mode_name(mode));
        return -1;
    }
    memcpy(dst, out.data, out.len);
    dst[out.len] = 0;
    size_t written = out.len;
    free(out.data);
    if (found) *found = walk.found;
    return (long)written;
}

long blooddrive_atspi_tree(char *dst, size_t cap) {
    return bd_atspi_run(BD_ATSPI_TREE, dst, cap, NULL);
}

long blooddrive_atspi_focus(char *dst, size_t cap) {
    return bd_atspi_run(BD_ATSPI_FOCUS, dst, cap, NULL);
}

long blooddrive_atspi_foreground(char *dst, size_t cap) {
    /* One traversal records both candidates. Blood applies active-first
     * precedence to the snapshot, avoiding a second libatspi tree walk. */
    return bd_atspi_run(BD_ATSPI_FOREGROUND_FAST, dst, cap, NULL);
}

long blooddrive_atspi_observation(char *dst, size_t cap) {
    return bd_atspi_run(BD_ATSPI_OBSERVE, dst, cap, NULL);
}

long blooddrive_atspi_buttons(char *dst, size_t cap) {
    return bd_atspi_run(BD_ATSPI_BUTTONS, dst, cap, NULL);
}

static int bd_atspi_action_name_is(void *action, int index, const char *wanted) {
    char *name = NULL;
    char *localized = NULL;
    if (bd_atspi.action_get_action_name)
        name = bd_atspi_take_string(bd_atspi.action_get_action_name(action, index, NULL));
    if (bd_atspi.action_get_localized_name)
        localized = bd_atspi_take_string(bd_atspi.action_get_localized_name(action, index, NULL));
    int match = (name && strcasecmp(name, wanted) == 0) ||
                (localized && strcasecmp(localized, wanted) == 0);
    free(name);
    free(localized);
    return match;
}

// Invoke the native Action interface only after the fresh PRESS walk has
// proved that exactly one push button matches every binding field.
static int bd_atspi_do_press(void *object) {
    if (!bd_atspi.get_action || !bd_atspi.action_get_n_actions ||
        !bd_atspi.action_do_action) return -1;
    void *action = bd_atspi.get_action(object);
    if (!action) return -1;
    int count = bd_atspi.action_get_n_actions(action, NULL);
    int selected = -1;
    // Prefer the canonical press action; click is a compatibility fallback
    // for toolkits that expose the same operation under that name.
    for (int pass = 0; pass < 2 && selected < 0; pass++) {
        const char *wanted = pass == 0 ? "press" : "click";
        for (int i = 0; i < count; i++) {
            if (bd_atspi_action_name_is(action, i, wanted)) {
                selected = i;
                break;
            }
        }
    }
    int ok = selected >= 0 && bd_atspi.action_do_action(action, selected, NULL);
    bd_atspi.object_unref(action);
    return ok ? 0 : -1;
}

// Return 0 on a native press, -2 for a stale/missing binding, -3 for an
// ambiguous binding, -4 for an incomplete recheck, and -1 for other errors.
long blooddrive_atspi_press_button(const char *application, int64_t pid,
                                   const char *label, const char *window,
                                   const char *element_token, int64_t press_index) {
    if (!application || !label || !window || !element_token || pid < 0 || press_index < 0) {
        bd_set_error("AT-SPI button binding contains a null or negative field");
        return -1;
    }
    if (!bd_atspi_load()) return -1;
    if (!bd_atspi.get_action || !bd_atspi.action_get_n_actions ||
        !bd_atspi.action_do_action) {
        bd_set_error("AT-SPI Action interface is unavailable");
        return -1;
    }
    bd_atspi_timer_start();
    void *desktop = bd_atspi.get_desktop(0);
    if (!desktop) {
        (void)bd_atspi_timer_finish();
        bd_set_error("libatspi returned no desktop for button press");
        return -1;
    }
    BdAtSpiWalk walk;
    memset(&walk, 0, sizeof(walk));
    walk.mode = BD_ATSPI_PRESS;
    walk.wanted_application = application;
    walk.wanted_label = label;
    walk.wanted_window = window;
    walk.wanted_element_token = element_token;
    walk.wanted_pid = (uint64_t)pid;
    walk.wanted_press_index = (uint64_t)press_index;
    bd_atspi_walk(&walk, desktop, 0, "", "", 0, "root");

    int result = -1;
    if (bd_atspi_timer_fired) {
        bd_set_error("AT-SPI button recheck timed out");
    } else if (walk.truncated) {
        result = -4;
        bd_set_error("AT-SPI button recheck was truncated");
    } else if (walk.matches == 0) {
        result = -2;
        bd_set_error("AT-SPI button binding is stale or missing");
    } else if (walk.matches > 1) {
        result = -3;
        bd_set_error("AT-SPI button binding is ambiguous (%u matches)", walk.matches);
    } else if (!walk.press_object) {
        bd_set_error("AT-SPI button recheck returned no accessible object");
    } else {
        result = bd_atspi_do_press(walk.press_object);
        if (result != 0) bd_set_error("AT-SPI push-button Action failed");
    }
    if (walk.press_object_refed) bd_atspi.object_unref(walk.press_object);
    bd_atspi.object_unref(desktop);
    bd_atspi_walk_clear(&walk);
    if (bd_atspi_timer_finish()) {
        result = -1;
        bd_set_error("AT-SPI button press timed out");
    }
    return result;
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
    ctx->screencopy_mgr = mgr;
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

// Batched shm capture: ONE connection and ONE bind batch for every output,
// all screencopy frames requested before any wait (the compositor captures
// them in a single frame cycle instead of sequential round-trips), and each
// frame converted BGRA->RGBA and blitted straight into the caller's canvas.
// `records` is a \x1f-separated triple list "name\x1fx\x1fy\x1f" (empty name =
// next unused output; positions are canvas-relative, negative allowed). The
// conversion matches blooddrive_wl_capture_output exactly (y_invert, XRGB
// alpha, cols = min(frame width, native width)). Returns the canvas byte
// count (canvas_w*canvas_h*4) or negative with bd_set_error.
struct bd_canvas_slot {
    struct bd_output *out;
    int32_t x, y;
};

struct bd_canvas_pool {
    unsigned char *mem;
    size_t pool_size;
    int fd;
    struct wl_shm_pool *pool;
    struct wl_buffer *buffer;
};

long blooddrive_wl_capture_canvas(const char *records, unsigned char *dst, size_t dst_len,
                                  uint32_t canvas_w, uint32_t canvas_h) {
    if (!dst) {
        bd_set_error("canvas capture buffer is null");
        return -1;
    }
    if (canvas_w == 0 || canvas_h == 0) {
        bd_set_error("canvas dimensions are zero");
        return -1;
    }
    size_t need = (size_t)canvas_w * (size_t)canvas_h * 4u;
    if (need > BD_MAX_PIXELS * 4u || dst_len < need) {
        bd_set_error("canvas buffer too small (%zu bytes < %u x %u x 4)",
                     dst_len, canvas_w, canvas_h);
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
    ctx->screencopy_mgr = mgr;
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
    struct wl_shm *shm = wl_registry_bind(ctx->registry, shm_g->name, &wl_shm_interface, 1);
    if (!shm) {
        bd_set_error("wl_shm bind failed");
        bd_ctx_free(ctx);
        return -8;
    }

    // Parse the "name\x1fx\x1fy\x1f" triples into canvas slots.
    struct bd_canvas_slot slots[BD_MAX_OUTPUTS];
    int nslots = 0;
    char *copy = strdup(records ? records : "");
    if (!copy) {
        bd_set_error("out of memory");
        bd_ctx_free(ctx);
        return -1;
    }
    {
        char *save = NULL;
        char *field = strtok_r(copy, "\x1f", &save);
        const char *pending_name = NULL;
        int32_t pending_x = 0;
        int expect = 0;
        while (field && nslots < BD_MAX_OUTPUTS) {
            if (expect == 0) {
                pending_name = field;
                expect = 1;
            } else if (expect == 1) {
                pending_x = (int32_t)strtol(field, NULL, 10);
                expect = 2;
            } else {
                struct bd_output *out = NULL;
                if (pending_name && pending_name[0]) {
                    for (int i = 0; i < ctx->nouts; i++)
                        if (strcmp(ctx->outs[i].name, pending_name) == 0) {
                            out = &ctx->outs[i];
                            break;
                        }
                }
                if (!out && nslots < ctx->nouts)
                    out = &ctx->outs[nslots];
                if (out) {
                    slots[nslots].out = out;
                    slots[nslots].x = pending_x;
                    slots[nslots].y = (int32_t)strtol(field, NULL, 10);
                    nslots++;
                }
                pending_name = NULL;
                expect = 0;
            }
            field = strtok_r(NULL, "\x1f", &save);
        }
    }
    free(copy);
    if (nslots == 0) {
        bd_set_error("canvas capture received no monitor records");
        bd_ctx_free(ctx);
        return -1;
    }

    long rc = -1;
    int nframes = 0;
    struct bd_frame_state *states = calloc((size_t)nslots, sizeof(*states));
    struct wl_proxy **frames = calloc((size_t)nslots, sizeof(*frames));
    struct bd_canvas_pool pool_slots[BD_MAX_OUTPUTS];
    if (!states || !frames) {
        bd_set_error("out of memory");
        free(states);
        free(frames);
        bd_ctx_free(ctx);
        return -1;
    }
    for (int i = 0; i < BD_MAX_OUTPUTS; i++) {
        pool_slots[i].mem = NULL;
        pool_slots[i].pool_size = 0;
        pool_slots[i].fd = -1;
        pool_slots[i].pool = NULL;
        pool_slots[i].buffer = NULL;
    }

    // Create every screencopy frame up front so the compositor can capture
    // all outputs within one frame cycle.
    for (int i = 0; i < nslots; i++) {
        uint32_t nw, nh;
        bd_output_native(slots[i].out, &nw, &nh);
        if (nw == 0 || nh == 0) {
            bd_set_error("output '%s' has zero size", slots[i].out->name);
            goto cleanup;
        }
        frames[i] = wl_proxy_marshal_constructor(
            mgr, 0 /* capture_output */, &zwlr_screencopy_frame_iface,
            NULL /* frame new_id */, 1 /* overlay_cursor */, slots[i].out->output, NULL);
        if (!frames[i]) {
            bd_set_error("capture_output request failed");
            goto cleanup;
        }
        nframes = i + 1;
        wl_proxy_add_listener(frames[i], (void (**)(void))&bd_frame_listener, &states[i]);
    }

    // One round-trip delivers every buffer event.
    if (bd_roundtrip(ctx, BD_ROUNDTRIP_MS) != 0)
        goto cleanup;

    for (int i = 0; i < nslots; i++) {
        if (bd_wait_flag(ctx, &states[i].have_buffer, BD_CAPTURE_MS) != 0) {
            bd_set_error("screencopy frame gave no buffer within %dms", BD_CAPTURE_MS);
            goto cleanup;
        }
        size_t pool_size = (size_t)states[i].stride * states[i].height;
        if (pool_size == 0 || pool_size > BD_MAX_PIXELS * 4u) {
            bd_set_error("screencopy frame geometry is implausible (%u x %u stride %u)",
                         states[i].width, states[i].height, states[i].stride);
            goto cleanup;
        }
        int fd = memfd_create("blooddrive-cap", 0);
        if (fd < 0) {
            bd_set_error("memfd_create: %s", strerror(errno));
            goto cleanup;
        }
        pool_slots[i].fd = fd;
        if (ftruncate(fd, (off_t)pool_size) != 0) {
            bd_set_error("ftruncate: %s", strerror(errno));
            goto cleanup;
        }
        unsigned char *mem = mmap(NULL, pool_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (mem == MAP_FAILED) {
            bd_set_error("mmap: %s", strerror(errno));
            pool_slots[i].mem = NULL;
            goto cleanup;
        }
        pool_slots[i].mem = mem;
        pool_slots[i].pool_size = pool_size;
        struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)pool_size);
        struct wl_buffer *buffer = pool
            ? wl_shm_pool_create_buffer(pool, 0, (int32_t)states[i].width,
                                        (int32_t)states[i].height,
                                        (int32_t)states[i].stride, states[i].format)
            : NULL;
        if (!pool || !buffer) {
            bd_set_error("wl_shm buffer creation failed");
            goto cleanup;
        }
        pool_slots[i].pool = pool;
        pool_slots[i].buffer = buffer;
        wl_proxy_marshal(frames[i], 0 /* copy */, buffer, NULL);
    }

    // One round-trip delivers every ready event; the frames were captured
    // concurrently rather than in sequential per-output waits.
    if (bd_roundtrip(ctx, BD_ROUNDTRIP_MS) != 0)
        goto cleanup;
    for (int i = 0; i < nslots; i++) {
        if (bd_wait_flag(ctx, &states[i].ready, BD_CAPTURE_MS) != 0 && !states[i].failed) {
            bd_set_error("screencopy frame did not become ready within %dms", BD_CAPTURE_MS);
            goto cleanup;
        }
        if (states[i].failed) {
            bd_set_error("screencopy frame failed");
            goto cleanup;
        }
    }

    // Convert BGRA->RGBA and blit each frame straight into the canvas.
    for (int i = 0; i < nslots; i++) {
        uint32_t nw, nh;
        bd_output_native(slots[i].out, &nw, &nh);
        (void)nh;
        int y_invert = (states[i].flags & 1u) != 0;
        uint32_t cols = states[i].width < nw ? states[i].width : nw;
        int alpha_keep = (states[i].format == 0 || states[i].format == 0x34325241);
        unsigned char *mem = pool_slots[i].mem;
        if (!mem) {
            bd_set_error("canvas capture lost a frame buffer");
            goto cleanup;
        }
        if (slots[i].x >= 0 && slots[i].y >= 0 &&
            (uint64_t)slots[i].x + cols <= canvas_w &&
            (uint64_t)slots[i].y + states[i].height <= canvas_h) {
            // Unclipped fast path: tight per-row conversion.
            for (uint32_t y = 0; y < states[i].height; y++) {
                uint32_t src_row = y_invert ? (states[i].height - 1 - y) : y;
                const unsigned char *src = mem + (size_t)src_row * states[i].stride;
                unsigned char *out = dst + ((size_t)(slots[i].y + (int32_t)y) * canvas_w +
                                            (size_t)slots[i].x) * 4u;
                for (uint32_t x = 0; x < cols; x++) {
                    out[x * 4 + 0] = src[x * 4 + 2]; // R
                    out[x * 4 + 1] = src[x * 4 + 1]; // G
                    out[x * 4 + 2] = src[x * 4 + 0]; // B
                    out[x * 4 + 3] = alpha_keep ? src[x * 4 + 3] : 255;
                }
            }
        } else {
            // Clipped path: per-pixel bounds like copy_region.
            for (uint32_t y = 0; y < states[i].height; y++) {
                int32_t cy = slots[i].y + (int32_t)y;
                if (cy < 0 || cy >= (int32_t)canvas_h)
                    continue;
                uint32_t src_row = y_invert ? (states[i].height - 1 - y) : y;
                const unsigned char *src = mem + (size_t)src_row * states[i].stride;
                for (uint32_t x = 0; x < cols; x++) {
                    int32_t cx = slots[i].x + (int32_t)x;
                    if (cx < 0 || cx >= (int32_t)canvas_w)
                        continue;
                    unsigned char *out = dst + ((size_t)cy * canvas_w + (size_t)cx) * 4u;
                    out[x * 4 + 0] = src[x * 4 + 2];
                    out[x * 4 + 1] = src[x * 4 + 1];
                    out[x * 4 + 2] = src[x * 4 + 0];
                    out[x * 4 + 3] = alpha_keep ? src[x * 4 + 3] : 255;
                }
            }
        }
    }
    rc = (long)need;

cleanup:
    for (int i = 0; i < nslots; i++) {
        if (pool_slots[i].buffer)
            wl_buffer_destroy(pool_slots[i].buffer);
        if (pool_slots[i].pool)
            wl_shm_pool_destroy(pool_slots[i].pool);
        if (i < nframes && frames[i])
            wl_proxy_marshal(frames[i], 1 /* destroy */, NULL);
        if (pool_slots[i].mem)
            munmap(pool_slots[i].mem, pool_slots[i].pool_size);
        if (pool_slots[i].fd >= 0)
            close(pool_slots[i].fd);
    }
    free(states);
    free(frames);
    bd_ctx_free(ctx);
    return rc;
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

// ---------------------------------------------------------------------------
// Persistent native overlay ABI (opaque handle; single-threaded event loop).

void *blooddrive_wl_overlay_create(const char *output_name,
                                   int32_t x, int32_t y,
                                   int32_t click_through) {
    return bd_overlay_create(output_name, x, y, click_through);
}

int32_t blooddrive_wl_overlay_show(void *handle, int32_t width, int32_t height) {
    return bd_overlay_show(handle, width, height);
}

int32_t blooddrive_wl_overlay_update(void *handle, const unsigned char *rgba,
                                     size_t rgba_len, int32_t width, int32_t height,
                                     int32_t src_stride) {
    return bd_overlay_update(handle, rgba, rgba_len, width, height, src_stride);
}

int32_t blooddrive_wl_overlay_hide(void *handle) {
    return bd_overlay_hide(handle);
}

int32_t blooddrive_wl_overlay_poll(void *handle, int32_t timeout_ms) {
    return bd_overlay_poll(handle, timeout_ms);
}

void blooddrive_wl_overlay_destroy(void *handle) {
    bd_overlay_dispose(handle);
}

// Two fixed slots let the Blood HUD keep a pill and a Guide canvas without
// exposing opaque pointers through the FFI. Slot zero is the pill; slot one is
// the click-through annotation canvas. Creation is idempotent until destroy.
static void *bd_overlay_slots[2] = { NULL, NULL };

static int bd_overlay_slot_index(int32_t slot) {
    return slot >= 0 && slot < 2 ? slot : -1;
}

int32_t blooddrive_wl_overlay_slot_create(int32_t slot, const char *output_name,
                                           int32_t x, int32_t y,
                                           int32_t click_through) {
    int32_t index = bd_overlay_slot_index(slot);
    if (index < 0) return -1;
    if (bd_overlay_slots[index]) return 0;
    bd_overlay_slots[index] = bd_overlay_create(output_name, x, y, click_through);
    return bd_overlay_slots[index] ? 0 : -1;
}

int32_t blooddrive_wl_overlay_slot_show(int32_t slot, int32_t width, int32_t height) {
    int32_t index = bd_overlay_slot_index(slot);
    if (index < 0 || !bd_overlay_slots[index]) return -1;
    return bd_overlay_show(bd_overlay_slots[index], width, height);
}

int32_t blooddrive_wl_overlay_slot_update(int32_t slot, const unsigned char *rgba,
                                           size_t rgba_len, int32_t width,
                                           int32_t height, int32_t src_stride) {
    int32_t index = bd_overlay_slot_index(slot);
    if (index < 0 || !bd_overlay_slots[index]) return -1;
    return bd_overlay_update(bd_overlay_slots[index], rgba, rgba_len, width, height, src_stride);
}

int32_t blooddrive_wl_overlay_slot_hide(int32_t slot) {
    int32_t index = bd_overlay_slot_index(slot);
    if (index < 0 || !bd_overlay_slots[index]) return -1;
    return bd_overlay_hide(bd_overlay_slots[index]);
}

int32_t blooddrive_wl_overlay_slot_poll(int32_t slot, int32_t timeout_ms) {
    int32_t index = bd_overlay_slot_index(slot);
    if (index < 0 || !bd_overlay_slots[index]) return -1;
    return bd_overlay_poll(bd_overlay_slots[index], timeout_ms);
}

void blooddrive_wl_overlay_slot_destroy(int32_t slot) {
    int32_t index = bd_overlay_slot_index(slot);
    if (index < 0 || !bd_overlay_slots[index]) return;
    bd_overlay_dispose(bd_overlay_slots[index]);
    bd_overlay_slots[index] = NULL;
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

// EWMH fallback in a single X connection.  foreground_window() previously
// opened the display twice (once for _NET_ACTIVE_WINDOW, once for the title).
// *win_out receives the active window id (0 when none); the return is the
// title byte count (>=0), or -1 when no title property exists or X is
// unavailable.  An active window without a name property yields rc -1 with a
// non-zero *win_out, matching blooddrive_wl_window_title's "no title" result.
long blooddrive_wl_active_window_title(unsigned long *win_out, char *dst, size_t dst_cap) {
    if (!win_out)
        return -1;
    *win_out = 0;
    if (!dst || dst_cap == 0)
        return -1;
    dst[0] = 0;
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy)
        return -1;
    long rc = -1;
    Window root = XDefaultRootWindow(dpy);
    Atom active = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    Atom actual_type = None;
    int actual_format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *data = NULL;
    int status = XGetWindowProperty(dpy, root, active, 0, 1, False, XA_WINDOW,
                                    &actual_type, &actual_format, &nitems,
                                    &bytes_after, &data);
    if (status == Success && data && actual_format == 32 && nitems >= 1)
        *win_out = *(unsigned long *)data;
    if (data)
        XFree(data);
    if (*win_out != 0) {
        const char *names[2] = { "_NET_WM_NAME", "WM_NAME" };
        for (int i = 0; i < 2; i++) {
            Atom prop = XInternAtom(dpy, names[i], False);
            if (prop == None)
                continue;
            actual_type = None;
            actual_format = 0;
            nitems = 0;
            bytes_after = 0;
            data = NULL;
            status = XGetWindowProperty(dpy, (Window)*win_out, prop, 0, 4096, False,
                                        AnyPropertyType, &actual_type, &actual_format,
                                        &nitems, &bytes_after, &data);
            if (status == Success && data && actual_format == 8 && nitems > 0) {
                size_t n = nitems < dst_cap - 1 ? nitems : dst_cap - 1;
                memcpy(dst, data, n);
                dst[n] = 0;
                rc = (long)n;
                XFree(data);
                break;
            }
            if (data)
                XFree(data);
        }
    }
    XCloseDisplay(dpy);
    return rc;
}
