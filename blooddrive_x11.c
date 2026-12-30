// blooddrive_x11.c — small C shims over Xlib for the Blood FFI layer.
//
// Two shims:
//   blooddrive_capture_rgba       — screen capture into tightly packed RGBA8.
//   blooddrive_read_property_text — one window property as format-8 bytes.
//
// Capture prefers MIT-SHM (like the Rust backend) and falls back to
// XCopyArea into a self-owned pixmap + XGetImage: XWayland's rootless
// windows fail plain XGetImage with BadMatch (verified on GNOME/Mutter
// XWayland), while SHM and pixmap paths work. Pixel conversion mirrors the
// Rust fast path: 32 bpp LSBFirst BGRA swizzle, else generic mask/shift
// decoding scaled to 8 bits.

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <string.h>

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
