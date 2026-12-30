// blooddrive_hud.c — minimal X11 override-redirect presentation for the
// retained Blood HUD frames. GNOME Wayland uses XWayland for this fallback;
// native wl_surface presentation remains a separate integration task.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

static Display *hud_display = NULL;
static Window hud_window = 0;
static GC hud_gc = NULL;
static int hud_cleanup_registered = 0;

static void hud_cleanup(void) {
    if (hud_display != NULL) {
        if (hud_window != 0) XDestroyWindow(hud_display, hud_window);
        if (hud_gc != NULL) XFreeGC(hud_display, hud_gc);
        XCloseDisplay(hud_display);
        hud_display = NULL;
        hud_window = 0;
        hud_gc = NULL;
    }
}

static int hud_ensure(void) {
    if (hud_display != NULL && hud_window != 0) return 0;
    if (!XInitThreads()) return -1;
    if (hud_display == NULL) {
        hud_display = XOpenDisplay(NULL);
        if (hud_display == NULL) return -1;
    }
    if (!hud_cleanup_registered) {
        (void)atexit(hud_cleanup);
        hud_cleanup_registered = 1;
    }
    int screen = DefaultScreen(hud_display);
    Window root = RootWindow(hud_display, screen);
    XSetWindowAttributes attr;
    attr.override_redirect = True;
    attr.background_pixel = BlackPixel(hud_display, screen);
    attr.border_pixel = BlackPixel(hud_display, screen);
    attr.event_mask = ExposureMask;
    hud_window = XCreateWindow(hud_display, root, 0, 0, 320, 80, 0,
                               DefaultDepth(hud_display, screen), InputOutput,
                               DefaultVisual(hud_display, screen),
                               CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask,
                               &attr);
    if (hud_window == 0) return -1;
    XStoreName(hud_display, hud_window, "BloodDrive HUD");
    Atom type = XInternAtom(hud_display, "_NET_WM_WINDOW_TYPE", False);
    Atom dock = XInternAtom(hud_display, "_NET_WM_WINDOW_TYPE_DOCK", False);
    XChangeProperty(hud_display, hud_window, type, XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)&dock, 1);
    Atom state = XInternAtom(hud_display, "_NET_WM_STATE", False);
    Atom above = XInternAtom(hud_display, "_NET_WM_STATE_ABOVE", False);
    Atom skip_taskbar = XInternAtom(hud_display, "_NET_WM_STATE_SKIP_TASKBAR", False);
    Atom skip_pager = XInternAtom(hud_display, "_NET_WM_STATE_SKIP_PAGER", False);
    Atom states[3] = { above, skip_taskbar, skip_pager };
    XChangeProperty(hud_display, hud_window, state, XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)states, 3);
    Atom opacity = XInternAtom(hud_display, "_NET_WM_WINDOW_OPACITY", False);
    unsigned long alpha = 0xd0000000UL;
    XChangeProperty(hud_display, hud_window, opacity, XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)&alpha, 1);
    // The HUD is presentation-only: pointer input passes through to the desktop.
    Region input_empty = XCreateRegion();
    XShapeCombineRegion(hud_display, hud_window, ShapeInput, 0, 0, input_empty, ShapeSet);
    XDestroyRegion(input_empty);
    hud_gc = XCreateGC(hud_display, hud_window, 0, NULL);
    if (hud_gc == NULL) return -1;
    XMapWindow(hud_display, hud_window);
    XSync(hud_display, False);
    return 0;
}

int64_t blooddrive_hud_show(int32_t x, int32_t y, uint32_t width, uint32_t height,
                            const uint8_t *rgba, int64_t cap) {
    if (rgba == NULL || width == 0 || height == 0) return -1;
    size_t need = (size_t)width * (size_t)height * 4;
    if ((int64_t)need != cap || need > 268435456) return -1;
    if (hud_ensure() != 0) return -1;
    uint8_t *pixels = (uint8_t *)malloc(need);
    if (pixels == NULL) return -1;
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
        return -1;
    }
    XMoveResizeWindow(hud_display, hud_window, x, y, width, height);
    XPutImage(hud_display, hud_window, hud_gc, image, 0, 0, 0, 0, width, height);
    XSync(hud_display, False);
    XDestroyImage(image);
    return (int64_t)need;
}

int64_t blooddrive_hud_hide(void) {
    if (hud_display != NULL && hud_window != 0) {
        XUnmapWindow(hud_display, hud_window);
        XSync(hud_display, False);
    }
    return 0;
}
