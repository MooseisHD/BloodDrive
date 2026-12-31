// blooddrive_x11.c — small C shims over Xlib for the Blood FFI layer.
//
// Shims:
//   blooddrive_capture_rgba             — screen capture into tightly packed RGBA8.
//   blooddrive_read_property_text       — one window property as format-8 bytes.
//   blooddrive_read_monitors            — RandR monitor topology or root fallback.
//   blooddrive_focus_window             — input focus with _NET_ACTIVE_WINDOW fallback.
//   blooddrive_read_window_identity     — focused window identity and root geometry.
//
// Monitor and window records use explicit little-endian fields (never C struct
// layout). Physical scale is derived from RandR/screen millimetres; it is not a
// hardware verification of the panel's actual pixel density.

// Capture prefers MIT-SHM (like the Rust backend) and falls back to
// XCopyArea into a self-owned pixmap + XGetImage: XWayland's rootless
// windows fail plain XGetImage with BadMatch (verified on GNOME/Mutter
// XWayland), while SHM and pixmap paths work. Pixel conversion mirrors the
// Rust fast path: 32 bpp LSBFirst BGRA swizzle, else generic mask/shift
// decoding scaled to 8 bits.

#define _POSIX_C_SOURCE 200809L

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xrandr.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <time.h>

// Position of the lowest set bit of a channel mask.
static int mask_shift(unsigned long mask) {
    int s = 0;
    for (; mask != 0 && (mask & 1UL) == 0; mask >>= 1)
        s++;
    return s;
}

// Scales one mask-selected channel to 8 bits.
static unsigned char scale_channel(unsigned long value, unsigned long mask) {
    int bits = 0;
    for (unsigned long m = mask; m != 0; m >>= 1)
        bits += (int)(m & 1UL);
    if (bits <= 0)
        return 0;
    if (bits >= 8)
        return (unsigned char)(value >> (bits - 8));
    return (unsigned char)((value * 255UL) / ((1UL << bits) - 1UL));
}

// Converts a ZPixmap XImage into tightly packed RGBA8 at `dst`.
static void convert_image(const XImage *img, unsigned char *dst,
                          unsigned int w, unsigned int h) {
    int lsb = (img->byte_order == LSBFirst);
    for (unsigned int row = 0; row < h; row++) {
        const unsigned char *src = (const unsigned char *)img->data
                                 + (size_t)row * (size_t)img->bytes_per_line;
        unsigned char *out = dst + (size_t)row * (size_t)w * 4u;
        for (unsigned int col = 0; col < w; col++) {
            unsigned long pixel = 0;
            switch (img->bits_per_pixel) {
            case 32:
                pixel = lsb
                    ? (unsigned long)src[col * 4]
                      | ((unsigned long)src[col * 4 + 1] << 8)
                      | ((unsigned long)src[col * 4 + 2] << 16)
                      | ((unsigned long)src[col * 4 + 3] << 24)
                    : ((unsigned long)src[col * 4] << 24)
                      | ((unsigned long)src[col * 4 + 1] << 16)
                      | ((unsigned long)src[col * 4 + 2] << 8)
                      | (unsigned long)src[col * 4 + 3];
                break;
            case 24:
                pixel = lsb
                    ? (unsigned long)src[col * 3]
                      | ((unsigned long)src[col * 3 + 1] << 8)
                      | ((unsigned long)src[col * 3 + 2] << 16)
                    : ((unsigned long)src[col * 3] << 16)
                      | ((unsigned long)src[col * 3 + 1] << 8)
                      | (unsigned long)src[col * 3 + 2];
                break;
            case 16:
                pixel = lsb
                    ? (unsigned long)src[col * 2] | ((unsigned long)src[col * 2 + 1] << 8)
                    : ((unsigned long)src[col * 2] << 8) | (unsigned long)src[col * 2 + 1];
                break;
            case 8:
                pixel = src[col];
                break;
            default:
                pixel = 0;
                break;
            }
            out[col * 4 + 0] = scale_channel((pixel & img->red_mask) >> mask_shift(img->red_mask), img->red_mask);
            out[col * 4 + 1] = scale_channel((pixel & img->green_mask) >> mask_shift(img->green_mask), img->green_mask);
            out[col * 4 + 2] = scale_channel((pixel & img->blue_mask) >> mask_shift(img->blue_mask), img->blue_mask);
            out[col * 4 + 3] = 255;
        }
    }
}

// Silent error handler for probing capture paths (counts, does not print).
static int probe_err_count;
static int probe_error_handler(Display *d, XErrorEvent *e) {
    (void)d;
    (void)e;
    probe_err_count++;
    return 0;
}

// Captures `w` x `h` pixels at (x, y) from drawable `d` into a caller-owned
// RGBA8 buffer (stride w*4). Returns 0 on success, 1 on a too-small buffer,
// 2 when no X11 path produced an image, 3 on a zero-sized rectangle.
int blooddrive_capture_rgba(Display *dpy, Drawable d, int x, int y,
                          unsigned int w, unsigned int h,
                          unsigned char *dst, size_t dst_len) {
    if (w == 0 || h == 0)
        return 3;
    if (dst_len < (size_t)w * h * 4u)
        return 1;
    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, d, &wa))
        return 2;

    // Path 1: MIT-SHM (zero-copy shared-memory segment).
    int ext_maj, ext_min, ev;
    if (XQueryExtension(dpy, "MIT-SHM", &ext_maj, &ext_min, &ev)) {
        int shmid = shmget(IPC_PRIVATE, (size_t)w * h * 8, IPC_CREAT | 0600);
        if (shmid != -1) {
            XShmSegmentInfo info;
            info.shmid = shmid;
            info.shmaddr = (char *)shmat(shmid, 0, 0);
            info.readOnly = False;
            int shm_ok = 0;
            if (info.shmaddr != (char *)-1) {
                XErrorHandler saved = XSetErrorHandler(probe_error_handler);
                probe_err_count = 0;
                if (XShmAttach(dpy, &info)) {
                    XSync(dpy, False);
                    XImage *img = XShmCreateImage(dpy, wa.visual, wa.depth, ZPixmap,
                                                  info.shmaddr, &info, w, h);
                    if (img) {
                        Bool got = XShmGetImage(dpy, d, img, x, y, AllPlanes);
                        XSync(dpy, False);
                        if (got && probe_err_count == 0) {
                            convert_image(img, dst, w, h);
                            shm_ok = 1;
                        }
                        XDestroyImage(img);
                    }
                    XShmDetach(dpy, &info);
                }
                shmdt(info.shmaddr);
                XSetErrorHandler(saved);
            }
            shmctl(shmid, IPC_RMID, 0);
            if (shm_ok)
                return 0;
        }
    }

    // Path 2: XCopyArea into a pixmap we own, then XGetImage on it.
    Pixmap pm = XCreatePixmap(dpy, d, w, h, wa.depth);
    if (pm == None)
        return 2;
    GC gc = DefaultGC(dpy, DefaultScreen(dpy));
    XCopyArea(dpy, d, pm, gc, x, y, w, h, 0, 0);
    XImage *img = XGetImage(dpy, pm, 0, 0, w, h, AllPlanes, ZPixmap);
    if (img == NULL) {
        XFreePixmap(dpy, pm);
        return 2;
    }
    convert_image(img, dst, w, h);
    XDestroyImage(img);
    XFreePixmap(dpy, pm);
    return 0;
}

// Reads one window property as raw bytes (format 8: STRING or UTF8_STRING)
// into a caller-owned buffer. Returns the byte count copied, or -1 on
// failure, a missing property, or a non-8-bit format.
long blooddrive_read_property_text(Display *dpy, Window w, const char *property_name,
                                 char *dst, size_t dst_cap) {
    if (dst_cap == 0)
        return -1;
    Atom prop = XInternAtom(dpy, property_name, False);
    if (prop == None)
        return -1;
    Atom actual_type = None;
    int actual_format = 0;
    unsigned long nitems = 0;
    unsigned long bytes_after = 0;
    unsigned char *data = NULL;
    int status = XGetWindowProperty(dpy, w, prop, 0, 4096, False, AnyPropertyType,
                                    &actual_type, &actual_format, &nitems,
                                    &bytes_after, &data);
    if (status != Success || data == NULL) {
        if (data != NULL)
            XFree(data);
        return -1;
    }
    long copied = -1;
    if (actual_format == 8 && nitems > 0) {
        copied = (nitems < dst_cap) ? (long)nitems : (long)dst_cap;
        if (copied > 0)
            memcpy(dst, data, (size_t)copied);
    }
    XFree(data);
    return copied;
}

// ---------------------------------------------------------------------------
// Monitor topology and window identity.
//
// blooddrive_read_monitors returns a BDM1 buffer:
//   header: magic[4], count:u32, flags:u32, randr_timestamp:u32,
//           observed_ns:u64                         (24 bytes)
//   record: name_len:u32, x:i32, y:i32, width:u32, height:u32,
//           mm_width:u32, mm_height:u32, primary:u8, reserved[3],
//           name[name_len]                          (32-byte fixed part)
// flags bit 0 means RandR records; bit 1 means the single root fallback.
// The revision input is this buffer with observed_ns zeroed. The root fallback
// is emitted only when RandR 1.5 is unavailable or returns no active monitors.
//
// blooddrive_read_window_identity returns a BDW1 buffer:
//   magic[4], title_len:u32, app_len:u32, window:u64, pid:u64,
//   start_ticks:u64, has_bounds:u8, has_pid:u8, has_start_ticks:u8,
//   reserved:u8, x:i32, y:i32, width:u32, height:u32, title[], app[]
// (56-byte fixed part). app is the non-empty WM_CLASS class, or its instance
// when the class is empty. start_ticks is /proc/<pid>/stat field 22.

#define BD_MONITOR_HEADER_SIZE 24u
#define BD_MONITOR_RECORD_SIZE 32u
#define BD_WINDOW_HEADER_SIZE 56u
#define BD_MONITOR_RANDR 1u
#define BD_MONITOR_ROOT_FALLBACK 2u
#define BD_TITLE_PROPERTY_LIMIT 16384ul
#define BD_CLASS_PROPERTY_LIMIT 4096ul

typedef struct {
    unsigned char *dst;
    size_t cap;
    size_t len;
    int overflow;
} BdBuffer;

static void bd_write_bytes(BdBuffer *b, const void *src, size_t n) {
    if (b->overflow || b->len > b->cap || n > b->cap - b->len) {
        b->overflow = 1;
        b->len += n;
        return;
    }
    if (n != 0)
        memcpy(b->dst + b->len, src, n);
    b->len += n;
}

static void bd_write_u8(BdBuffer *b, unsigned char value) {
    bd_write_bytes(b, &value, 1);
}

static void bd_write_u32(BdBuffer *b, uint32_t value) {
    unsigned char raw[4];
    raw[0] = (unsigned char)value;
    raw[1] = (unsigned char)(value >> 8);
    raw[2] = (unsigned char)(value >> 16);
    raw[3] = (unsigned char)(value >> 24);
    bd_write_bytes(b, raw, sizeof(raw));
}

static void bd_write_u64(BdBuffer *b, uint64_t value) {
    unsigned char raw[8];
    for (unsigned int i = 0; i < 8; i++)
        raw[i] = (unsigned char)(value >> (i * 8));
    bd_write_bytes(b, raw, sizeof(raw));
}

static long bd_buffer_result(const BdBuffer *b) {
    if (b->overflow)
        return -2;
    if (b->len > (size_t)LONG_MAX)
        return -2;
    return (long)b->len;
}

static uint64_t bd_monotonic_ns(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        return 0;
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

static void bd_monitor_header(BdBuffer *b, uint32_t count, uint32_t flags,
                              uint32_t randr_timestamp) {
    bd_write_bytes(b, "BDM1", 4);
    bd_write_u32(b, count);
    bd_write_u32(b, flags);
    bd_write_u32(b, randr_timestamp);
    bd_write_u64(b, bd_monotonic_ns());
}

static void bd_monitor_record(BdBuffer *b, const char *name,
                              int x, int y, uint32_t width, uint32_t height,
                              uint32_t mm_width, uint32_t mm_height,
                              int primary) {
    size_t name_len = strlen(name);
    bd_write_u32(b, (uint32_t)name_len);
    bd_write_u32(b, (uint32_t)x);
    bd_write_u32(b, (uint32_t)y);
    bd_write_u32(b, width);
    bd_write_u32(b, height);
    bd_write_u32(b, mm_width);
    bd_write_u32(b, mm_height);
    bd_write_u8(b, primary ? 1u : 0u);
    bd_write_u8(b, 0);
    bd_write_u8(b, 0);
    bd_write_u8(b, 0);
    bd_write_bytes(b, name, name_len);
}

static uint32_t bd_randr_timestamp(Display *dpy, Window root) {
    XRRScreenResources *resources = XRRGetScreenResourcesCurrent(dpy, root);
    if (resources == NULL)
        return 0;
    uint32_t timestamp = resources->timestamp;
    XRRFreeScreenResources(resources);
    return timestamp;
}

static long bd_root_monitor(Display *dpy, Window root, BdBuffer *b) {
    Window geometry_root = None;
    int x = 0, y = 0;
    unsigned int width = 0, height = 0, border = 0, depth = 0;
    if (!XGetGeometry(dpy, root, &geometry_root, &x, &y, &width, &height,
                      &border, &depth) || geometry_root != root ||
        width == 0 || height == 0 || width > UINT32_MAX || height > UINT32_MAX)
        return -1;

    char root_name[64];
    int name_len = snprintf(root_name, sizeof(root_name), "%lu",
                            (unsigned long)root);
    if (name_len <= 0 || (size_t)name_len >= sizeof(root_name))
        return -1;
    int screen = DefaultScreen(dpy);
    bd_monitor_header(b, 1, BD_MONITOR_ROOT_FALLBACK, 0);
    bd_monitor_record(b, root_name, 0, 0, width, height,
                      (uint32_t)DisplayWidthMM(dpy, screen),
                      (uint32_t)DisplayHeightMM(dpy, screen), 1);
    return bd_buffer_result(b);
}

long blooddrive_read_monitors(Display *dpy, Window root,
                              unsigned char *dst, size_t dst_cap) {
    if (dpy == NULL || dst == NULL || dst_cap == 0)
        return -1;
    BdBuffer b = { dst, dst_cap, 0, 0 };

    int randr_opcode = 0, randr_event = 0, randr_error = 0;
    if (!XQueryExtension(dpy, "RANDR", &randr_opcode, &randr_event, &randr_error))
        return bd_root_monitor(dpy, root, &b);
    int major = 0, minor = 0;
    if (!XRRQueryVersion(dpy, &major, &minor) || major < 1 ||
        (major == 1 && minor < 5))
        return bd_root_monitor(dpy, root, &b);

    int count = 0;
    XRRMonitorInfo *monitors = XRRGetMonitors(dpy, root, True, &count);
    if (monitors == NULL || count <= 0) {
        if (monitors != NULL)
            XRRFreeMonitors(monitors);
        return bd_root_monitor(dpy, root, &b);
    }
    if ((unsigned int)count > UINT32_MAX) {
        XRRFreeMonitors(monitors);
        return -1;
    }

    uint32_t timestamp = bd_randr_timestamp(dpy, root);
    bd_monitor_header(&b, (uint32_t)count, BD_MONITOR_RANDR, timestamp);
    int any_primary = 0;
    size_t first_primary = 0;
    int have_first_primary = 0;
    for (int i = 0; i < count; i++) {
        XRRMonitorInfo *m = &monitors[i];
        if (m->width <= 0 || m->height <= 0 || m->mwidth < 0 || m->mheight < 0) {
            XRRFreeMonitors(monitors);
            return -3;
        }
        char *name = XGetAtomName(dpy, m->name);
        if (name == NULL || name[0] == 0) {
            if (name != NULL)
                XFree(name);
            XRRFreeMonitors(monitors);
            return -3;
        }
        if (!have_first_primary) {
            first_primary = b.len + BD_MONITOR_RECORD_SIZE - 4u;
            have_first_primary = 1;
        }
        bd_monitor_record(&b, name, m->x, m->y, (uint32_t)m->width,
                          (uint32_t)m->height, (uint32_t)m->mwidth,
                          (uint32_t)m->mheight, m->primary != 0);
        any_primary |= m->primary != 0;
        XFree(name);
    }
    XRRFreeMonitors(monitors);

    // Match upstream: a non-empty topology always has one primary output.
    if (!any_primary && have_first_primary && !b.overflow &&
        first_primary < b.len)
        b.dst[first_primary] = 1;
    return bd_buffer_result(&b);
}

// XGetWindowProperty returns format-32 items in unsigned long slots, even on
// 64-bit hosts. The caller must therefore read unsigned long, not uint32_t.
static unsigned char *bd_property(Display *dpy, Window w, const char *name,
                                  Atom requested_type, unsigned long length,
                                  Atom *actual_type, int *actual_format,
                                  unsigned long *nitems,
                                  unsigned long *bytes_after) {
    Atom property = XInternAtom(dpy, name, True);
    if (property == None)
        return NULL;
    unsigned char *data = NULL;
    int status = XGetWindowProperty(dpy, w, property, 0, length, False,
                                    requested_type, actual_type, actual_format,
                                    nitems, bytes_after, &data);
    if (status != Success) {
        if (data != NULL)
            XFree(data);
        return NULL;
    }
    return data;
}

static unsigned char *bd_window_title(Display *dpy, Window w, size_t *title_len) {
    const char *names[2] = { "_NET_WM_NAME", "WM_NAME" };
    *title_len = 0;
    for (unsigned int i = 0; i < 2; i++) {
        Atom type = None;
        int format = 0;
        unsigned long nitems = 0, bytes_after = 0;
        unsigned char *data = bd_property(dpy, w, names[i], AnyPropertyType,
                                          BD_TITLE_PROPERTY_LIMIT, &type, &format,
                                          &nitems, &bytes_after);
        if (data != NULL && format == 8 && nitems > 0 && bytes_after == 0 &&
            nitems <= SIZE_MAX) {
            unsigned char *copy = (unsigned char *)malloc((size_t)nitems);
            if (copy != NULL) {
                memcpy(copy, data, (size_t)nitems);
                *title_len = (size_t)nitems;
                XFree(data);
                return copy;
            }
        }
        if (data != NULL)
            XFree(data);
    }
    return NULL;
}

static int bd_utf8_valid(const unsigned char *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        unsigned char c = s[i++];
        if (c < 0x80)
            continue;
        uint32_t value;
        unsigned int continuation;
        if (c >= 0xc2 && c <= 0xdf) {
            value = c & 0x1f;
            continuation = 1;
        } else if (c >= 0xe0 && c <= 0xef) {
            value = c & 0x0f;
            continuation = 2;
        } else if (c >= 0xf0 && c <= 0xf4) {
            value = c & 0x07;
            continuation = 3;
        } else {
            return 0;
        }
        if (continuation > n - i)
            return 0;
        for (unsigned int j = 0; j < continuation; j++) {
            unsigned char next = s[i++];
            if ((next & 0xc0) != 0x80)
                return 0;
            value = (value << 6) | (next & 0x3f);
        }
        if ((continuation == 2 && value < 0x800) ||
            (continuation == 3 && value < 0x10000) ||
            (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff)
            return 0;
    }
    return 1;
}

static void bd_trim_ascii_range(const unsigned char *s, size_t *start,
                                size_t *len) {
    while (*len > 0 && isspace((unsigned char)s[*start])) {
        (*start)++;
        (*len)--;
    }
    while (*len > 0 && isspace((unsigned char)s[*start + *len - 1]))
        (*len)--;
}

static unsigned char *bd_window_class(Display *dpy, Window w, size_t *app_len) {
    *app_len = 0;
    Atom type = None;
    int format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *data = bd_property(dpy, w, "WM_CLASS", XA_STRING,
                                      BD_CLASS_PROPERTY_LIMIT, &type, &format,
                                      &nitems, &bytes_after);
    if (data == NULL)
        return NULL;
    unsigned char *app = NULL;
    if (type == XA_STRING && format == 8 && bytes_after == 0 && nitems >= 2 &&
        nitems <= SIZE_MAX && data[nitems - 1] == 0 &&
        bd_utf8_valid(data, (size_t)nitems)) {
        unsigned char *first_nul = memchr(data, 0, (size_t)nitems);
        if (first_nul != NULL && first_nul < data + nitems - 1 &&
            memchr(first_nul + 1, 0, (size_t)(data + nitems - 1 - (first_nul + 1))) == NULL) {
            size_t instance_start = 0;
            size_t instance_len = (size_t)(first_nul - data);
            size_t class_start = (size_t)(first_nul + 1 - data);
            size_t class_len = (size_t)(data + nitems - 1 - (first_nul + 1));
            bd_trim_ascii_range(data, &class_start, &class_len);
            bd_trim_ascii_range(data, &instance_start, &instance_len);
            size_t start = class_len > 0 ? class_start : instance_start;
            size_t len = class_len > 0 ? class_len : instance_len;
            if (len > 0) {
                app = (unsigned char *)malloc(len);
                if (app != NULL) {
                    memcpy(app, data + start, len);
                    *app_len = len;
                }
            }
        }
    }
    XFree(data);
    return app;
}

static uint64_t bd_window_pid(Display *dpy, Window w) {
    Atom type = None;
    int format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *data = bd_property(dpy, w, "_NET_WM_PID", XA_CARDINAL, 1,
                                      &type, &format, &nitems, &bytes_after);
    uint64_t pid = 0;
    if (data != NULL && type == XA_CARDINAL && format == 32 &&
        bytes_after == 0 && nitems == 1) {
        unsigned long value = *(unsigned long *)data;
        if (value > 0 && value <= UINT32_MAX)
            pid = (uint64_t)value;
    }
    if (data != NULL)
        XFree(data);
    return pid;
}

// Field 22 is process start time. The comm field can contain spaces and ')'.
static int bd_parse_process_start_ticks(const char *text, uint64_t *start_ticks) {
    const char *close = strrchr(text, ')');
    if (close == NULL)
        return 0;
    const char *p = close + 1;
    unsigned int index = 0;
    while (*p != 0) {
        while (*p != 0 && isspace((unsigned char)*p))
            p++;
        if (*p == 0)
            break;
        const char *token = p;
        while (*p != 0 && !isspace((unsigned char)*p))
            p++;
        if (index == 19) {
            errno = 0;
            char *end = NULL;
            unsigned long long value = strtoull(token, &end, 10);
            if (errno != 0 || end != p || value == 0 || value > UINT64_MAX)
                return 0;
            *start_ticks = (uint64_t)value;
            return 1;
        }
        index++;
    }
    return 0;
}

static uint64_t bd_process_start_ticks(uint64_t pid) {
    if (pid == 0 || pid > (uint64_t)UINT32_MAX)
        return 0;
    char path[64];
    snprintf(path, sizeof(path), "/proc/%lu/stat", (unsigned long)pid);
    FILE *file = fopen(path, "r");
    if (file == NULL)
        return 0;
    char stat_buf[4096];
    size_t n = fread(stat_buf, 1, sizeof(stat_buf) - 1, file);
    int read_error = ferror(file);
    fclose(file);
    if (read_error)
        return 0;
    stat_buf[n] = 0;
    uint64_t start_ticks = 0;
    if (!bd_parse_process_start_ticks(stat_buf, &start_ticks))
        return 0;
    return start_ticks;
}

static int bd_window_bounds(Display *dpy, Window root, Window w,
                            int32_t *x, int32_t *y,
                            uint32_t *width, uint32_t *height) {
    Window geometry_root = None;
    int gx = 0, gy = 0;
    unsigned int w_width = 0, w_height = 0, border = 0, depth = 0;
    if (!XGetGeometry(dpy, w, &geometry_root, &gx, &gy, &w_width, &w_height,
                      &border, &depth) || geometry_root != root ||
        w_width == 0 || w_height == 0)
        return 0;
    int translated_x = 0, translated_y = 0;
    Window child = None;
    if (!XTranslateCoordinates(dpy, w, root, 0, 0, &translated_x,
                               &translated_y, &child))
        return 0;
    *x = translated_x;
    *y = translated_y;
    *width = w_width;
    *height = w_height;
    return 1;
}

unsigned long blooddrive_focus_window(Display *dpy, Window root) {
    if (dpy == NULL)
        return 0;
    Window focus = None;
    int revert_to = 0;
    if (XGetInputFocus(dpy, &focus, &revert_to) != 0 && focus > 1 && focus != root)
        return focus;

    Atom type = None;
    int format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *data = bd_property(dpy, root, "_NET_ACTIVE_WINDOW", XA_WINDOW,
                                      1, &type, &format, &nitems, &bytes_after);
    Window active = None;
    if (data != NULL && type == XA_WINDOW && format == 32 &&
        bytes_after == 0 && nitems >= 1) {
        Window candidate = *(Window *)data;
        if (candidate > 1 && candidate != root)
            active = candidate;
    }
    if (data != NULL)
        XFree(data);
    return active;
}

long blooddrive_read_window_identity(Display *dpy, Window root, Window w,
                                     unsigned char *dst, size_t dst_cap) {
    if (dpy == NULL || dst == NULL || dst_cap == 0)
        return -1;
    if (w <= 1 || w == root)
        return 0;

    size_t title_len = 0, app_len = 0;
    unsigned char *title = NULL, *app = NULL;
    uint64_t pid = 0, start_ticks = 0;
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0;
    int has_bounds = 0;

    XErrorHandler saved = XSetErrorHandler(probe_error_handler);
    probe_err_count = 0;
    title = bd_window_title(dpy, w, &title_len);
    app = bd_window_class(dpy, w, &app_len);
    pid = bd_window_pid(dpy, w);
    if (pid != 0)
        start_ticks = bd_process_start_ticks(pid);
    has_bounds = bd_window_bounds(dpy, root, w, &x, &y, &width, &height);
    XSync(dpy, False);
    XSetErrorHandler(saved);

    BdBuffer b = { dst, dst_cap, 0, 0 };
    bd_write_bytes(&b, "BDW1", 4);
    bd_write_u32(&b, title_len > UINT32_MAX ? UINT32_MAX : (uint32_t)title_len);
    bd_write_u32(&b, app_len > UINT32_MAX ? UINT32_MAX : (uint32_t)app_len);
    bd_write_u64(&b, (uint64_t)w);
    bd_write_u64(&b, pid);
    bd_write_u64(&b, start_ticks);
    bd_write_u8(&b, has_bounds ? 1u : 0u);
    bd_write_u8(&b, pid != 0 ? 1u : 0u);
    bd_write_u8(&b, start_ticks != 0 ? 1u : 0u);
    bd_write_u8(&b, 0);
    bd_write_u32(&b, (uint32_t)x);
    bd_write_u32(&b, (uint32_t)y);
    bd_write_u32(&b, width);
    bd_write_u32(&b, height);
    if (title_len > UINT32_MAX || app_len > UINT32_MAX)
        b.overflow = 1;
    bd_write_bytes(&b, title, title_len);
    bd_write_bytes(&b, app, app_len);
    free(title);
    free(app);
    return bd_buffer_result(&b);
}
