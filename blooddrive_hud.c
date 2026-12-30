// blooddrive_hud.c — X11/XWayland presentation for the retained Blood HUD.
//
// The pill remains an override-redirect, click-through X11 window.  GNOME
// Wayland reaches it through XWayland; this file deliberately does not claim
// native wl_surface presentation.  A second click-through window carries the
// Guide annotation canvas.  The small amount of native chrome below updates
// the real window when Blood asks for lifecycle/model/task/confirmation
// changes; the pure RGBA renderer in overlay.blood remains the reference for
// layout and annotation geometry.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HUD_TEXT_CAP 256
#define HUD_PROMPT_CAP 512
#define HUD_MAX_FRAME_BYTES 268435456u

static Display *hud_display = NULL;
static Window hud_window = 0;
static Window hud_canvas_window = 0;
static GC hud_gc = NULL;
static GC hud_canvas_gc = NULL;
static XImage *hud_image = NULL;
static int hud_cleanup_registered = 0;
static int hud_image_width = 0;
static int hud_image_height = 0;
static int hud_x = 0;
static int hud_y = 0;
static int hud_opaque_frame = 1;

// Native chrome state.  Blood owns the authoritative pure state machine; these
// values are the retained presentation state for the X11 fallback.
static uint32_t hud_state = 0; // Idle=0, Listening=1, Thinking=2, Speaking=3,
                               // Executing=4, Paused=5, Working=6, Stopped=7
static char hud_status[HUD_TEXT_CAP] = "READY";
static char hud_model[HUD_TEXT_CAP] = "";
static char hud_task[HUD_TEXT_CAP] = "";
static char hud_prompt[HUD_PROMPT_CAP] = "";
static int hud_confirmation_pending = 0;
static int hud_annotations_shared = 0;

static void hud_copy_text(char *dst, size_t cap, const char *src) {
    if (cap == 0) return;
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, cap, "%s", src);
}

static unsigned long hud_rgb(uint32_t argb) {
    return ((argb >> 16) & 0xffu) << 16 |
           ((argb >> 8) & 0xffu) << 8 |
           (argb & 0xffu);
}

static uint32_t hud_state_rim(uint32_t state) {
    switch (state) {
    case 1: case 3: return 0xFF7DD3FCu; // Listening / Speaking
    case 2: case 4: case 6: return 0xFFFF6B35u; // Thinking / Working
    case 5: return 0xFFFFC148u; // Paused
    case 7: return 0xFF9A9A9Au; // Stopped
    default: return 0xFF74747Bu; // Idle
    }
}

static const char *hud_state_label(uint32_t state) {
    switch (state) {
    case 1: return "LISTENING";
    case 2: return "THINKING";
    case 3: return "SPEAKING";
    case 4: return "EXECUTING";
    case 5: return "PAUSED";
    case 6: return "WORKING";
    case 7: return "STOPPED";
    default: return "READY";
    }
}

static void hud_cleanup(void) {
    if (hud_display != NULL) {
        if (hud_image != NULL) {
            XDestroyImage(hud_image);
            hud_image = NULL;
        }
        if (hud_window != 0) XDestroyWindow(hud_display, hud_window);
        if (hud_canvas_window != 0) XDestroyWindow(hud_display, hud_canvas_window);
        if (hud_gc != NULL) XFreeGC(hud_display, hud_gc);
        if (hud_canvas_gc != NULL) XFreeGC(hud_display, hud_canvas_gc);
        XCloseDisplay(hud_display);
        hud_display = NULL;
        hud_window = 0;
        hud_canvas_window = 0;
        hud_gc = NULL;
        hud_canvas_gc = NULL;
        hud_image_width = 0;
        hud_image_height = 0;
    }
}

static Window hud_create_window(const char *name, GC *gc_out) {
    int screen = DefaultScreen(hud_display);
    Window root = RootWindow(hud_display, screen);
    XSetWindowAttributes attr;
    memset(&attr, 0, sizeof(attr));
    attr.override_redirect = True;
    attr.background_pixel = BlackPixel(hud_display, screen);
    attr.border_pixel = BlackPixel(hud_display, screen);
    attr.event_mask = ExposureMask;
    Window window = XCreateWindow(hud_display, root, 0, 0, 320, 80, 0,
                                  DefaultDepth(hud_display, screen), InputOutput,
                                  DefaultVisual(hud_display, screen),
                                  CWOverrideRedirect | CWBackPixel | CWBorderPixel |
                                  CWEventMask, &attr);
    if (window == 0) return 0;
    XStoreName(hud_display, window, name);

    Atom type = XInternAtom(hud_display, "_NET_WM_WINDOW_TYPE", False);
    Atom dock = XInternAtom(hud_display, "_NET_WM_WINDOW_TYPE_DOCK", False);
    XChangeProperty(hud_display, window, type, XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)&dock, 1);
    Atom state = XInternAtom(hud_display, "_NET_WM_STATE", False);
    Atom above = XInternAtom(hud_display, "_NET_WM_STATE_ABOVE", False);
    Atom skip_taskbar = XInternAtom(hud_display, "_NET_WM_STATE_SKIP_TASKBAR", False);
    Atom skip_pager = XInternAtom(hud_display, "_NET_WM_STATE_SKIP_PAGER", False);
    Atom states[3] = { above, skip_taskbar, skip_pager };
    XChangeProperty(hud_display, window, state, XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)states, 3);
    Atom opacity = XInternAtom(hud_display, "_NET_WM_WINDOW_OPACITY", False);
    unsigned long alpha = 0xd0000000UL;
    XChangeProperty(hud_display, window, opacity, XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)&alpha, 1);

    // Presentation-only windows never take pointer or keyboard focus.
    Region input_empty = XCreateRegion();
    if (input_empty == NULL) {
        XDestroyWindow(hud_display, window);
        return 0;
    }
    XShapeCombineRegion(hud_display, window, ShapeInput, 0, 0, input_empty, ShapeSet);
    XDestroyRegion(input_empty);

    GC gc = XCreateGC(hud_display, window, 0, NULL);
    if (gc == NULL) {
        XDestroyWindow(hud_display, window);
        return 0;
    }
    *gc_out = gc;
    return window;
}

static int hud_ensure(void) {
    if (hud_display != NULL && hud_window != 0 && hud_canvas_window != 0) return 0;
    if (!XInitThreads()) return -1;
    if (hud_display == NULL) {
        hud_display = XOpenDisplay(NULL);
        if (hud_display == NULL) return -1;
    }
    if (!hud_cleanup_registered) {
        (void)atexit(hud_cleanup);
        hud_cleanup_registered = 1;
    }
    if (hud_window == 0) {
        hud_window = hud_create_window("BloodDrive HUD", &hud_gc);
        if (hud_window == 0) return -1;
    }
    if (hud_canvas_window == 0) {
        hud_canvas_window = hud_create_window("BloodDrive Guide annotations", &hud_canvas_gc);
        if (hud_canvas_window == 0) return -1;
    }
    XSync(hud_display, False);
    return 0;
}

static XImage *hud_make_image(uint32_t width, uint32_t height,
                              const uint8_t *rgba, int64_t cap,
                              uint8_t **pixels_out) {
    if (rgba == NULL || width == 0 || height == 0) return NULL;
    if (width > HUD_MAX_FRAME_BYTES / 4u || height > HUD_MAX_FRAME_BYTES / 4u) return NULL;
    size_t need = (size_t)width * (size_t)height * 4u;
    if (need > HUD_MAX_FRAME_BYTES || (int64_t)need != cap) return NULL;
    uint8_t *pixels = (uint8_t *)malloc(need);
    if (pixels == NULL) return NULL;
    for (size_t i = 0; i < need; i += 4) {
        // RGBA bytes -> little-endian X11 0xAARRGGBB bytes (B,G,R,A).
        pixels[i] = rgba[i + 2];
        pixels[i + 1] = rgba[i + 1];
        pixels[i + 2] = rgba[i];
        pixels[i + 3] = rgba[i + 3];
    }
    int screen = DefaultScreen(hud_display);
    XImage *image = XCreateImage(hud_display, DefaultVisual(hud_display, screen),
                                 DefaultDepth(hud_display, screen), ZPixmap, 0,
                                 (char *)pixels, width, height, 32, (int)(width * 4));
    if (image == NULL) {
        free(pixels);
        return NULL;
    }
    *pixels_out = pixels;
    return image;
}

static void hud_clear_text(int x, int y, int w, int h) {
    if (hud_image == NULL || w <= 0 || h <= 0) return;
    unsigned long background = XGetPixel(hud_image, hud_image_width / 2,
                                         hud_image_height / 2);
    XSetForeground(hud_display, hud_gc, background);
    XFillRectangle(hud_display, hud_window, hud_gc, x, y, (unsigned int)w,
                   (unsigned int)h);
}

static void hud_draw_text(int x, int y, const char *text, uint32_t argb) {
    if (text == NULL || text[0] == '\0' || hud_image == NULL) return;
    int available = hud_image_width - x;
    if (available <= 0) return;
    // Xlib's default fixed font is approximately six pixels per byte.  Bound
    // the draw to the actual window instead of letting long model names spill.
    size_t length = strlen(text);
    size_t maximum = (size_t)available / 6u;
    if (length > maximum) length = maximum;
    if (length == 0) return;
    XSetForeground(hud_display, hud_gc, hud_rgb(argb));
    XDrawString(hud_display, hud_window, hud_gc, x, y, text, (int)length);
}

static void hud_draw_prefixed(int x, int y, const char *prefix,
                              const char *value, uint32_t color) {
    char line[HUD_PROMPT_CAP + HUD_TEXT_CAP + 16];
    snprintf(line, sizeof(line), "%s%s", prefix, value == NULL ? "" : value);
    hud_draw_text(x, y, line, color);
}

// Redraw from the retained base RGBA image, then apply native lifecycle and
// metadata chrome.  Re-putting the base image also restores transcript pixels
// when a model/task/confirmation update is cleared.
static void hud_redraw(void) {
    if (hud_display == NULL || hud_window == 0 || hud_gc == NULL ||
        hud_image == NULL) return;
    XPutImage(hud_display, hud_window, hud_gc, hud_image, 0, 0, 0, 0,
              (unsigned int)hud_image_width, (unsigned int)hud_image_height);
    uint32_t rim = hud_state_rim(hud_state);
    XSetForeground(hud_display, hud_gc, hud_rgb(rim));
    XDrawRectangle(hud_display, hud_window, hud_gc, 0, 0,
                   (unsigned int)(hud_image_width - 1),
                   (unsigned int)(hud_image_height - 1));
    XFillArc(hud_display, hud_window, hud_gc, 8,
             hud_image_height / 2 - 6, 12, 12, 0, 360 * 64);

    const char *status = hud_confirmation_pending ? "CONFIRM" :
                         (hud_status[0] != '\0' ? hud_status : hud_state_label(hud_state));
    hud_clear_text(27, 0, hud_image_width - 27, 18);
    hud_draw_text(28, 12, status, hud_confirmation_pending ? 0xFFFFC148u : 0xFFF4F1EAu);

    if (hud_image_height > 40) {
        if (hud_confirmation_pending) {
            hud_clear_text(27, 18, hud_image_width - 27, 20);
            hud_draw_prefixed(28, 34, "", hud_prompt, 0xFFFFD094u);
        } else if (hud_model[0] != '\0') {
            hud_clear_text(27, 18, hud_image_width - 27, 20);
            hud_draw_prefixed(28, 34, "MODEL ", hud_model, 0xFFC2BFB8u);
        }
        if (hud_image_height > 70 && hud_task[0] != '\0') {
            hud_clear_text(27, 38, hud_image_width - 27, 20);
            hud_draw_prefixed(28, 54, "TASK ", hud_task, 0xFFC2BFB8u);
        }
        if (hud_image_height > 70 && hud_confirmation_pending) {
            hud_clear_text(27, 58, hud_image_width - 27, 20);
            hud_draw_prefixed(28, 74, "", hud_prompt, 0xFFFFD094u);
        }
    }
    XSync(hud_display, False);
}

int64_t blooddrive_hud_show(int32_t x, int32_t y, uint32_t width, uint32_t height,
                            const uint8_t *rgba, int64_t cap) {
    if (hud_ensure() != 0) return -1;
    uint8_t *pixels = NULL;
    XImage *image = hud_make_image(width, height, rgba, cap, &pixels);
    if (image == NULL) return -1;
    hud_opaque_frame = 1;
    size_t frame_bytes = (size_t)width * (size_t)height * 4u;
    for (size_t i = 3; i < frame_bytes; i += 4) {
        if (rgba[i] != 255) {
            hud_opaque_frame = 0;
            break;
        }
    }
    if (hud_image != NULL) XDestroyImage(hud_image);
    hud_image = image;
    hud_image_width = (int)width;
    hud_image_height = (int)height;
    hud_x = x;
    hud_y = y;
    XMoveResizeWindow(hud_display, hud_window, x, y, width, height);
    XMapWindow(hud_display, hud_window);
    XPutImage(hud_display, hud_window, hud_gc, hud_image, 0, 0, 0, 0, width, height);
    hud_redraw();
    // XDestroyImage is intentionally deferred: hud_image owns pixels until the
    // next frame or process cleanup.  `pixels` is therefore retained by image.
    (void)pixels;
    return (int64_t)((size_t)width * (size_t)height * 4u);
}

int64_t blooddrive_hud_show_canvas(int32_t x, int32_t y, uint32_t width, uint32_t height,
                                   const uint8_t *rgba, int64_t cap) {
    if (hud_ensure() != 0) return -1;
    uint8_t *pixels = NULL;
    XImage *image = hud_make_image(width, height, rgba, cap, &pixels);
    if (image == NULL) return -1;
    XMoveResizeWindow(hud_display, hud_canvas_window, x, y, width, height);
    XMapWindow(hud_display, hud_canvas_window);
    XPutImage(hud_display, hud_canvas_window, hud_canvas_gc, image, 0, 0, 0, 0,
              width, height);
    XSync(hud_display, False);
    XDestroyImage(image);
    (void)pixels;
    return (int64_t)((size_t)width * (size_t)height * 4u);
}

int64_t blooddrive_hud_hide_canvas(void) {
    if (hud_display != NULL && hud_canvas_window != 0) {
        XUnmapWindow(hud_display, hud_canvas_window);
        XSync(hud_display, False);
    }
    return 0;
}

int64_t blooddrive_hud_hide(void) {
    if (hud_display != NULL) {
        if (hud_window != 0) XUnmapWindow(hud_display, hud_window);
        if (hud_canvas_window != 0) XUnmapWindow(hud_display, hud_canvas_window);
        XSync(hud_display, False);
    }
    return 0;
}

int64_t blooddrive_hud_set_state(uint32_t state) {
    if (state > 7 || hud_display == NULL || hud_window == 0) return -1;
    hud_state = state;
    hud_copy_text(hud_status, sizeof(hud_status), hud_state_label(state));
    hud_redraw();
    return 0;
}

int64_t blooddrive_hud_set_status(const char *status) {
    if (hud_display == NULL || hud_window == 0) return -1;
    hud_copy_text(hud_status, sizeof(hud_status), status);
    hud_redraw();
    return 0;
}

int64_t blooddrive_hud_set_context(const char *model, const char *task) {
    if (hud_display == NULL || hud_window == 0) return -1;
    hud_copy_text(hud_model, sizeof(hud_model), model);
    hud_copy_text(hud_task, sizeof(hud_task), task);
    hud_redraw();
    return 0;
}

int64_t blooddrive_hud_set_confirmation(const char *prompt) {
    if (hud_display == NULL || hud_window == 0) return -1;
    hud_copy_text(hud_prompt, sizeof(hud_prompt), prompt);
    hud_confirmation_pending = prompt != NULL && prompt[0] != '\0';
    hud_redraw();
    return 0;
}

int64_t blooddrive_hud_confirmation_pending(void) {
    return hud_confirmation_pending ? 1 : 0;
}

int64_t blooddrive_hud_set_annotations_shared(int32_t shared) {
    hud_annotations_shared = shared != 0;
    return 0;
}

int64_t blooddrive_hud_annotations_shared(void) {
    return hud_annotations_shared ? 1 : 0;
}

static int hud_probe_error = 0;
static int hud_probe_error_handler(Display *display, XErrorEvent *event) {
    (void)display;
    (void)event;
    hud_probe_error = 1;
    return 0;
}

// Probe actual root captures on X11.  Wayland/XWayland and translucent frames
// return unknown: a skip-pager hint is not proof of capture exclusion.  The
// probe briefly unmaps only our own pill, never another application's window.
int blooddrive_hud_capture_exclusion(void) {
    if (hud_display == NULL || hud_window == 0 || hud_image == NULL) return -1;
    if (getenv("WAYLAND_DISPLAY") != NULL || getenv("XDG_SESSION_TYPE") == NULL ||
        strcmp(getenv("XDG_SESSION_TYPE"), "wayland") == 0 || !hud_opaque_frame) {
        return -1;
    }
    XWindowAttributes attributes;
    if (!XGetWindowAttributes(hud_display, hud_window, &attributes) ||
        attributes.map_state != IsViewable) return -1;
    int screen = DefaultScreen(hud_display);
    Window root = RootWindow(hud_display, screen);
    XErrorHandler saved = XSetErrorHandler(hud_probe_error_handler);
    hud_probe_error = 0;
    XImage *visible = XGetImage(hud_display, root, hud_x, hud_y,
                                (unsigned int)hud_image_width,
                                (unsigned int)hud_image_height, AllPlanes, ZPixmap);
    XSync(hud_display, False);
    XUnmapWindow(hud_display, hud_window);
    XSync(hud_display, False);
    XImage *hidden = XGetImage(hud_display, root, hud_x, hud_y,
                               (unsigned int)hud_image_width,
                               (unsigned int)hud_image_height, AllPlanes, ZPixmap);
    XSync(hud_display, False);
    XMapWindow(hud_display, hud_window);
    XSync(hud_display, False);
    hud_redraw();
    XSetErrorHandler(saved);
    if (hud_probe_error || visible == NULL || hidden == NULL) {
        if (visible != NULL) XDestroyImage(visible);
        if (hidden != NULL) XDestroyImage(hidden);
        return -1;
    }
    int same = 1;
    for (int y = 0; y < hud_image_height && same; y++) {
        for (int x = 0; x < hud_image_width; x++) {
            if (XGetPixel(visible, x, y) != XGetPixel(hidden, x, y)) {
                same = 0;
                break;
            }
        }
    }
    XDestroyImage(visible);
    XDestroyImage(hidden);
    // Identical visible/hidden roots prove exclusion; differing roots prove the
    // pill was present.  No compositor hint is being treated as a guarantee.
    return same ? 1 : 0;
}
