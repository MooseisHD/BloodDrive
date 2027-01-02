// Standalone correctness test and optional CPU microbenchmark. No portal or live capture.
#include "../blooddrive_portal.c"
#include <assert.h>
#include <limits.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>

static void reference_compose(uint8_t *dst, size_t canvas_width, int64_t width, int64_t height,
                                 int64_t dx, int64_t dy, uint32_t frame_width, uint32_t frame_height,
                                 const uint8_t *frame, int64_t got, size_t canvas_need) {
    for (uint32_t y = 0; y < frame_height; y++) {
        int64_t cy = dy + (int64_t)y;
        if (cy < 0 || cy >= height) continue;
        for (uint32_t x = 0; x < frame_width; x++) {
            int64_t cx = dx + (int64_t)x;
            if (cx < 0 || cx >= width) continue;
            size_t src_i = ((size_t)y * frame_width + x) * 4;
            size_t dst_i = ((size_t)cy * canvas_width + (size_t)cx) * 4;
            if (src_i + 3 < (size_t)got && dst_i + 3 < canvas_need) {
                dst[dst_i] = frame[src_i];
                dst[dst_i + 1] = frame[src_i + 1];
                dst[dst_i + 2] = frame[src_i + 2];
                dst[dst_i + 3] = frame[src_i + 3];
            }
        }
    }
}


static uint32_t seed = 75431;
static uint32_t sample(void) { seed = 1664525u * seed + 1013904223u; return seed; }

static void reference_portal_region(uint8_t *dst, size_t dst_len,
                                    uint32_t dst_w, uint32_t dst_h,
                                    const uint8_t *src, size_t src_len,
                                    uint32_t src_w, uint32_t src_h,
                                    int64_t dx, int64_t dy,
                                    uint32_t copy_w, uint32_t copy_h) {
    if (!dst_w || !dst_h || !src_w || !src_h || !copy_w || !copy_h) return;
    int64_t x0 = dx > 0 ? dx : 0;
    int64_t y0 = dy > 0 ? dy : 0;
    int64_t x1 = dx + (int64_t)copy_w;
    int64_t y1 = dy + (int64_t)copy_h;
    if (x1 > (int64_t)dst_w) x1 = dst_w;
    if (y1 > (int64_t)dst_h) y1 = dst_h;
    if (x0 >= x1 || y0 >= y1) return;
    if (src_len / 4u / src_w < src_h || dst_len / 4u / dst_w < dst_h) return;
    if (src_w == copy_w && src_h == copy_h && dx >= 0 && dy >= 0 &&
        dx + (int64_t)copy_w <= (int64_t)dst_w && dy + (int64_t)copy_h <= (int64_t)dst_h) {
        for (uint32_t row = 0; row < copy_h; row++) {
            size_t di = ((size_t)(dy + row) * dst_w + (size_t)dx) * 4u;
            size_t si = (size_t)row * src_w * 4u;
            memcpy(dst + di, src + si, (size_t)src_w * 4u);
        }
        return;
    }
    for (int64_t y = y0; y < y1; y++) {
        uint64_t row = (uint64_t)(y - dy) * src_h / copy_h * src_w;
        uint64_t out_row = (uint64_t)y * dst_w;
        for (int64_t x = x0; x < x1; x++) {
            uint64_t si = (row + (uint64_t)(x - dx) * src_w / copy_w) * 4u;
            uint64_t di = (out_row + (uint64_t)x) * 4u;
            if (si + 3 >= src_len || di + 3 >= dst_len) return;
            dst[di] = src[si];
            dst[di + 1] = src[si + 1];
            dst[di + 2] = src[si + 2];
            dst[di + 3] = src[si + 3];
        }
    }
}

static void reference_opaque_row(uint8_t *row, const uint8_t *curr,
                                 const uint8_t *prev, uint32_t width,
                                 int first_row) {
    row[0] = first_row ? 1 : 2;
    for (uint32_t x = 0; x < width; ++x) {
        const uint8_t *src = curr + (size_t)x * 4u;
        const uint8_t *left = x > 0 ? src - 4 : NULL;
        const uint8_t *up = first_row ? NULL : prev + (size_t)x * 4u;
        for (size_t c = 0; c < 3; ++c) {
            const uint8_t predictor = first_row ? (left != NULL ? left[c] : 0) : up[c];
            row[1 + (size_t)x * 3u + c] = (uint8_t)(src[c] - predictor);
        }
    }
}

static void reference_png_row(uint8_t *row, const uint8_t *curr,
                              const uint8_t *prev, uint32_t width,
                              size_t channels, int first_row) {
    row[0] = first_row ? 1 : 2;
    for (uint32_t x = 0; x < width; ++x) {
        const uint8_t *src = curr + (size_t)x * 4u;
        const uint8_t *left = x > 0 ? src - 4 : NULL;
        const uint8_t *up = first_row ? NULL : prev + (size_t)x * 4u;
        for (size_t c = 0; c < channels; ++c) {
            const uint8_t predictor = first_row ? (left != NULL ? left[c] : 0) : up[c];
            row[1 + (size_t)x * channels + c] = (uint8_t)(src[c] - predictor);
        }
    }
}

static size_t reference_png_encode(const uint8_t *pixels, uint32_t width,
                                   uint32_t height, uint8_t *dst, size_t cap) {
    assert(bd_png_zlib_load());
    int opaque = 1;
    size_t pixels_count = (size_t)width * height;
    for (size_t i = 0; i < pixels_count; ++i) {
        if (pixels[i * 4 + 3] != 255) { opaque = 0; break; }
    }
    size_t channels = opaque ? 3 : 4;
    size_t stride = 1 + (size_t)width * channels;
    size_t raw_size = stride * height;
    uint8_t *raw = malloc(raw_size);
    assert(raw != NULL);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *curr = pixels + (size_t)y * width * 4;
        reference_png_row(raw + (size_t)y * stride, curr,
                          y > 0 ? curr - (size_t)width * 4 : NULL,
                          width, channels, y == 0);
    }
    BdPngZULong zcap = bd_png_compress_bound((BdPngZULong)raw_size);
    uint8_t *zlib_bytes = malloc(zcap);
    assert(zlib_bytes != NULL);
    /* Mirrors the shipped encoder: level 1, 32KB window, default strategy. */
    BdPngZULong zlen = zcap;
    assert(bd_png_compress2(zlib_bytes, &zlen, raw, (BdPngZULong)raw_size, 1) == 0);
    assert(zlen <= cap - 57);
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
    bd_png_be32(dst + 33, (uint32_t)zlen);
    memcpy(dst + 37, "IDAT", 4);
    memcpy(dst + 41, zlib_bytes, zlen);
    bd_png_be32(dst + 41 + zlen, bd_png_crc(dst + 37, (size_t)zlen + 4));
    uint8_t *iend = dst + 45 + zlen;
    memset(iend, 0, 4);
    memcpy(iend + 4, "IEND", 4);
    bd_png_be32(iend + 8, 0xae426082);
    free(zlib_bytes);
    free(raw);
    return (size_t)zlen + 57;
}

static void test_png_equivalence(void) {
    const uint32_t widths[] = {1, 4, 5, 8, 9, 19};
    const uint32_t height = 3;
    for (size_t w = 0; w < sizeof(widths) / sizeof(widths[0]); ++w) {
        for (int translucent = 0; translucent <= 1; ++translucent) {
            uint32_t width = widths[w];
            size_t pixels_len = (size_t)width * height * 4;
            uint8_t *pixels = malloc(pixels_len);
            assert(pixels != NULL);
            for (size_t i = 0; i < pixels_len; ++i) pixels[i] = (uint8_t)(sample() >> 16);
            for (size_t i = 0; i < pixels_len; i += 4) {
                pixels[i + 3] = translucent ? (uint8_t)((i / 4) * 29 + 17) : 255;
            }
            int64_t cap = blooddrive_png_bound(pixels_len + height);
            assert(cap > 57);
            uint8_t *actual = malloc((size_t)cap);
            uint8_t *expected = malloc((size_t)cap);
            assert(actual != NULL && expected != NULL);
            memset(actual, 0xa5, (size_t)cap);
            memset(expected, 0xa5, (size_t)cap);
            size_t expected_len = reference_png_encode(pixels, width, height, expected, (size_t)cap);
            int64_t written = blooddrive_png_encode_rgba(pixels, pixels_len, width, height,
                                                          actual, (size_t)cap, cap);
            assert(written > 0 && (size_t)written == expected_len);
            if (memcmp(actual, expected, (size_t)cap) != 0) {
                size_t at = 0;
                while (at < (size_t)cap && actual[at] == expected[at]) ++at;
                fprintf(stderr, "PNG mismatch width=%u translucent=%d at=%zu actual=%02x expected=%02x written=%lld\n",
                        width, translucent, at, actual[at], expected[at], (long long)written);
                assert(0);
            }
            free(expected);
            free(actual);
            free(pixels);
        }
    }
    puts("opaque and translucent PNGs match scalar/zlib golden encodings");
}

static void test_png_scratch_reuse(void) {
    // Repeated encodes of one geometry reuse the filtered-row scratch buffer;
    // a larger geometry grows (and keeps) it without per-call mmap.
    enum { W = 8, H = 4, W2 = 16, H2 = 8 };
    size_t pixels_len = (size_t)W * H * 4;
    size_t pixels2_len = (size_t)W2 * H2 * 4;
    uint8_t *pixels = malloc(pixels_len), *pixels2 = malloc(pixels2_len);
    assert(pixels != NULL && pixels2 != NULL);
    for (size_t i = 0; i < pixels_len; ++i) pixels[i] = (uint8_t)(sample() >> 16);
    for (size_t i = 0; i < pixels_len; i += 4) pixels[i + 3] = 255;
    for (size_t i = 0; i < pixels2_len; ++i) pixels2[i] = (uint8_t)(sample() >> 20);
    // The +height margin covers the per-row filter-type byte, as in the
    // equivalence test.
    int64_t cap = blooddrive_png_bound(pixels_len + H);
    int64_t cap2 = blooddrive_png_bound(pixels2_len + H2);
    assert(cap > 57 && cap2 > 57);
    uint8_t *first = malloc((size_t)cap), *second = malloc((size_t)cap);
    uint8_t *larger = malloc((size_t)cap2), *larger2 = malloc((size_t)cap2);
    assert(first != NULL && second != NULL && larger != NULL && larger2 != NULL);
    memset(first, 0xa5, (size_t)cap);
    memset(second, 0xa5, (size_t)cap);
    memset(larger, 0xa5, (size_t)cap2);
    memset(larger2, 0xa5, (size_t)cap2);
    int64_t written1 = blooddrive_png_encode_rgba(pixels, pixels_len, W, H, first, (size_t)cap, cap);
    assert(written1 > 0);
    uint8_t *scratch = bd_png_raw;
    assert(scratch != NULL);
    int64_t written2 = blooddrive_png_encode_rgba(pixels, pixels_len, W, H, second, (size_t)cap, cap);
    assert(written2 == written1);
    assert(bd_png_raw == scratch); // same geometry: no reallocation
    assert(memcmp(first, second, (size_t)cap) == 0);
    assert(blooddrive_png_encode_rgba(pixels2, pixels2_len, W2, H2, larger, (size_t)cap2, cap2) > 0);
    assert(bd_png_raw_cap >= (size_t)W2 * H2 * 3 + H2); // opaque RGB rows
    uint8_t *grown = bd_png_raw;
    int64_t written3 = blooddrive_png_encode_rgba(pixels2, pixels2_len, W2, H2, larger2, (size_t)cap2, cap2);
    assert(written3 > 0);
    assert(bd_png_raw == grown); // grown buffer stays resident
    assert(memcmp(larger, larger2, (size_t)cap2) == 0);
    portal_png_buffers_release();
    assert(bd_png_raw == NULL && bd_png_raw_cap == 0);
    free(pixels); free(pixels2);
    free(first); free(second); free(larger); free(larger2);
    puts("PNG encode scratch reuse and growth passed");
}

static void test_opaque_filter(void) {
    enum { WIDTH = 19, HEIGHT = 5, SRC = WIDTH * HEIGHT * 4, ROW = WIDTH * 3 + 1 };
    uint8_t pixels[SRC], actual[ROW + 16], expected[ROW + 16];
    for (size_t i = 0; i < SRC; ++i) pixels[i] = (uint8_t)(sample() >> 16);
    for (size_t i = 0; i < SRC; i += 4) pixels[i + 3] = 255;
    for (uint32_t y = 0; y < HEIGHT; ++y) {
        memset(actual, 0xa5, sizeof(actual));
        memset(expected, 0xa5, sizeof(expected));
        bd_png_filter_opaque_row(actual, pixels + (size_t)y * WIDTH * 4,
                                 y > 0 ? pixels + (size_t)(y - 1) * WIDTH * 4 : NULL,
                                 WIDTH, y == 0);
        reference_opaque_row(expected, pixels + (size_t)y * WIDTH * 4,
                             y > 0 ? pixels + (size_t)(y - 1) * WIDTH * 4 : NULL,
                             WIDTH, y == 0);
        assert(memcmp(actual, expected, sizeof(actual)) == 0);
    }
    for (uint32_t width = 1; width <= 17; ++width) {
        uint8_t row_source[WIDTH * 4], row_actual[64], row_expected[64];
        for (size_t i = 0; i < sizeof(row_source); ++i) row_source[i] = (uint8_t)(sample() >> 20);
        for (size_t i = 3; i < sizeof(row_source); i += 4) row_source[i] = 255;
        memset(row_actual, 0x5a, sizeof(row_actual));
        memset(row_expected, 0x5a, sizeof(row_expected));
        bd_png_filter_opaque_row(row_actual, row_source, NULL, width, 1);
        reference_opaque_row(row_expected, row_source, NULL, width, 1);
        assert(memcmp(row_actual, row_expected, sizeof(row_actual)) == 0);
    }
    puts("opaque PNG filter matches scalar reference with guard bytes");
}

static void compare_portal_region(void) {
    enum { SRC_CAP = 4 * 3 * 4, DST_CAP = 8 * 7 * 4 };
    uint8_t src[SRC_CAP], dst[DST_CAP], ref[DST_CAP];
    for (size_t i = 0; i < SRC_CAP; ++i) src[i] = (uint8_t)(sample() >> 20);
    for (int i = 0; i < 20000; ++i) {
        uint32_t w = 1 + sample() % 9, h = 1 + sample() % 8;
        int64_t dx = (int64_t)(sample() % 35) - 18;
        int64_t dy = (int64_t)(sample() % 27) - 14;
        memset(dst, 0x80, sizeof(dst));
        memset(ref, 0x80, sizeof(ref));
        blooddrive_copy_portal_region(dst, sizeof(dst), 8, 7, src, sizeof(src), 4, 3, dx, dy, w, h);
        reference_portal_region(ref, sizeof(ref), 8, 7, src, sizeof(src), 4, 3, dx, dy, w, h);
        assert(memcmp(dst, ref, sizeof(dst)) == 0);
    }
    assert(blooddrive_copy_portal_region(dst, 3, 8, 7, src, sizeof(src), 4, 3, 0, 0, 4, 3) < 0);
    puts("20000 native portal region comparisons passed");
}

static void compare(void) {
    enum { CAP = 4 * 48 * 48 };
    uint8_t src[CAP], dst[CAP], ref[CAP];
    for (size_t i=0; i<CAP; ++i) src[i] = (uint8_t)(sample() >> 20);
    for (int i=0; i<20000; ++i) {
        int w = 1 + sample()%40, h = 1 + sample()%40;
        int fw = 1 + sample()%43, fh = 1 + sample()%43;
        int x = (int)(sample()%87) - 43, y = (int)(sample()%87) - 43;
        size_t stride = w + sample()%8;
        int64_t got = (i%3) ? fw*fh*4 : (int64_t)(sample() % (fw*fh*4));
        size_t cap = (i%5) ? stride*h*4 : sample()%(stride*h*4);
        memset(dst,0x5a,CAP); memset(ref,0x5a,CAP);
        reference_compose(ref,stride,w,h,x,y,fw,fh,src,got,cap);
        portal_compose_frame(dst,stride,w,h,x,y,fw,fh,src,got,cap);
        assert(memcmp(dst,ref,CAP)==0);
    }
    portal_compose_frame(dst,32,32,32,0,0,32,32,src,-1,CAP);
    assert(memcmp(dst,ref,CAP)==0);
    puts("20000 clipped RGBA comparisons passed, invalid read ignored");
}

static void test_batch_scope(void) {
    assert(blooddrive_portal_batch_scope(1)==0 && !bd_region_batch_enabled);
    assert(blooddrive_portal_batch_scope(3)==0 && bd_region_batch_enabled);
    bd_region_cache_order[0]=1;
    bd_region_cache_count=2;
    bd_region_cache_mask=3;
    bd_region_cache_frames[1]=malloc(16);
    assert(bd_region_cache_frames[1] && portal_region_cache_expected(1));
    assert(!portal_region_cache_expected(0));
    blooddrive_portal_batch_scope(3);  // new observation, same monitor order
    assert(!portal_region_cache_expected(1) && !bd_region_cache_frames[1]);
    blooddrive_portal_batch_scope(0);
    assert(!bd_region_batch_enabled && !bd_region_cache_mask);
}

static int compare_double(const void *a, const void *b) {
    double x=*(const double*)a, y=*(const double*)b;
    return (x>y)-(x<y);
}
static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec * 1e-6;
}
static void benchmark(void) {
    // Three synthetic tiles in a 7680x2920 canvas. Times exclude capture and PNG.
    enum { W=7680,H=2920,N=31 };
    const int tiles[3][4]={{0,0,1920,1080},{1920,0,3840,2160},{5760,0,1440,2560}};
    const size_t bytes=(size_t)W*H*4;
    uint8_t *src=malloc(bytes), *out[2]={calloc(1,bytes),calloc(1,bytes)};
    assert(src && out[0] && out[1]);
    for (size_t i=0; i<bytes; ++i) src[i]=(uint8_t)(sample()>>16);
    double times[2][N];
    for (int round=0; round<N+3; ++round) {
        for (int j=0; j<2; ++j) {
            int k=(round+j)%2;
            double start=now_ms();
            for (int i=0; i<3; ++i) {
                const int *t=tiles[i];
                (k ? portal_compose_frame : reference_compose)(out[k],W,W,H,t[0],t[1],t[2],t[3],src,(int64_t)t[2]*t[3]*4,bytes);
            }
            double elapsed=now_ms()-start;
            if (round>=3) times[k][round-3]=elapsed;
        }
    }
    assert(memcmp(out[0],out[1],bytes)==0);
    for (int k=0; k<2; ++k) {
        qsort(times[k],N,sizeof(double),compare_double);
        printf("%s median %.3f ms p95 %.3f ms\n", k?"rows":"reference",times[k][N/2],times[k][29]);
        free(out[k]);
    }
    free(src);
}
static void png_bench_case(uint32_t width, uint32_t height, int translucent) {
    enum { N = 31 };
    size_t pixels_len = (size_t)width * height * 4;
    uint8_t *pixels = malloc(pixels_len);
    assert(pixels != NULL);
    for (size_t i = 0; i < pixels_len; ++i) pixels[i] = (uint8_t)(sample() >> 16);
    for (size_t i = 0; i < pixels_len; i += 4) {
        pixels[i + 3] = translucent ? (uint8_t)((i / 4) * 29 + 17) : 255;
    }
    int64_t cap = blooddrive_png_bound(pixels_len + height);
    uint8_t *dst = malloc((size_t)cap);
    assert(dst != NULL);
    double times[N];
    for (int round = -3; round < N; ++round) {
        double start = now_ms();
        int64_t written = blooddrive_png_encode_rgba(pixels, pixels_len, width, height,
                                                     dst, (size_t)cap, cap);
        double elapsed = now_ms() - start;
        assert(written > 0);
        if (round >= 0) times[round] = elapsed;
    }
    qsort(times, N, sizeof(double), compare_double);
    printf("png %ux%u %s median %.3f ms p95 %.3f ms\n",
           width, height, translucent ? "rgba" : "opaque-rgb", times[N / 2], times[29]);
    free(pixels);
    free(dst);
}

static void png_bench(void) {
    png_bench_case(1920, 1080, 0);
    png_bench_case(2560, 1440, 0);
    png_bench_case(3840, 2160, 1);
}

static char test_executable[PATH_MAX];

// Save the real test binary before replacing PATH with the fake gst directory.
// realpath() also handles relative argv[0] values without allocating memory;
// the PATH search covers invocation by executable name alone.
static int save_test_executable(const char *argv0) {
    char resolved[PATH_MAX];
    if (argv0 == NULL || argv0[0] == '\0') return -1;
    if (realpath(argv0, resolved) != NULL) goto found;
    if (strchr(argv0, '/') == NULL) {
        const char *path = getenv("PATH");
        const char *cursor = path != NULL ? path : "";
        while (*cursor != '\0') {
            const char *colon = strchr(cursor, ':');
            size_t dir_len = colon != NULL ? (size_t)(colon - cursor) : strlen(cursor);
            if (dir_len > 0 && dir_len < PATH_MAX) {
                char candidate[PATH_MAX];
                int n = snprintf(candidate, sizeof(candidate), "%.*s/%s", (int)dir_len, cursor, argv0);
                if (n > 0 && (size_t)n < sizeof(candidate) && access(candidate, X_OK) == 0 &&
                    realpath(candidate, resolved) != NULL) goto found;
            }
            if (colon == NULL) break;
            cursor = colon + 1;
        }
    }
    return -1;

found:
    if (snprintf(test_executable, sizeof(test_executable), "%s", resolved) >= (int)sizeof(test_executable))
        return -1;
    return 0;
}

static int write_all(int fd, const uint8_t *bytes, size_t count) {
    size_t done = 0;
    while (done < count) {
        ssize_t n = write(fd, bytes + done, count - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

static int read_all(int fd, uint8_t *bytes, size_t count) {
    size_t done = 0;
    while (done < count) {
        ssize_t n = read(fd, bytes + done, count - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

static void append_test_pair(DBusMessageIter *dict, const char *key,
                             int32_t a, int32_t b, int malformed) {
    DBusMessageIter entry, variant;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    if (malformed) {
        uint32_t value = (uint32_t)b;
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &variant);
        dbus_message_iter_append_basic(&variant, DBUS_TYPE_UINT32, &value);
    } else {
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "(ii)", &variant);
        DBusMessageIter pair;
        dbus_message_iter_open_container(&variant, DBUS_TYPE_STRUCT, NULL, &pair);
        dbus_message_iter_append_basic(&pair, DBUS_TYPE_INT32, &a);
        dbus_message_iter_append_basic(&pair, DBUS_TYPE_INT32, &b);
        dbus_message_iter_close_container(&variant, &pair);
    }
    dbus_message_iter_close_container(&entry, &variant);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_test_stream(DBusMessageIter *arr, uint32_t node, int index, int mode) {
    DBusMessageIter stream, props;
    dbus_message_iter_open_container(arr, DBUS_TYPE_STRUCT, NULL, &stream);
    dbus_message_iter_append_basic(&stream, DBUS_TYPE_UINT32, &node);
    dbus_message_iter_open_container(&stream, DBUS_TYPE_ARRAY, "{sv}", &props);
    if (mode != 1 || index != 1)
        append_test_pair(&props, "position", -2 + index * 2, -1, 0);
    append_test_pair(&props, "size", 2, 2, mode == 2 && index == 1);
    dbus_message_iter_close_container(&stream, &props);
    dbus_message_iter_close_container(arr, &stream);
}

static DBusMessage *make_test_start_response(int mode) {
    DBusMessage *msg = dbus_message_new_signal("/blooddrive/test", BD_PORTAL_REQUEST, "Response");
    assert(msg != NULL);
    DBusMessageIter iter, dict;
    dbus_message_iter_init_append(msg, &iter);
    uint32_t accepted = 0;
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_UINT32, &accepted);
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);
    if (mode != 3) {
        DBusMessageIter entry, variant, arr;
        const char *key = "streams";
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "a(ua{sv})", &variant);
        dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "(ua{sv})", &arr);
        for (int i = 0; i < 3; i++) {
            if (mode == 5 && i == 1) continue; // authorized middle stream absent
            uint32_t node = mode == 4 && i == 1 ? 11u : (uint32_t)(11 + i);
            append_test_stream(&arr, node, i, mode);
        }
        dbus_message_iter_close_container(&variant, &arr);
        dbus_message_iter_close_container(&entry, &variant);
        dbus_message_iter_close_container(&dict, &entry);
    }
    dbus_message_iter_close_container(&iter, &dict);
    return msg;
}

static void test_start_stream_handshake(void) {
    DBusMessage *valid = make_test_start_response(0);
    assert(portal_parse_start_streams(valid) == 0);
    assert(bd_stream_count == 3);
    assert(bd_stream_node[0] == 11 && bd_stream_node[1] == 12 && bd_stream_node[2] == 13);
    assert(bd_stream_x[0] == -2 && bd_stream_x[1] == 0 && bd_stream_x[2] == 2);
    char descriptor[4096];
    assert(portal_write_descriptor(descriptor, sizeof(descriptor)) > 0);
    assert(strstr(descriptor, "canvas_x=-2 canvas_y=-1") != NULL);
    assert(strstr(descriptor, "stream=12:0:-1:2:2") != NULL);
    dbus_message_unref(valid);

    for (int mode = 1; mode <= 4; mode++) {
        DBusMessage *bad = make_test_start_response(mode);
        assert(portal_parse_start_streams(bad) < 0);
        dbus_message_unref(bad);
    }
    // A missing middle stream is a valid partial authorization at the C layer;
    // Blood must reject it when matching the requested native monitor set.
    DBusMessage *missing_middle = make_test_start_response(5);
    assert(portal_parse_start_streams(missing_middle) == 0);
    assert(bd_stream_count == 2);
    assert(portal_write_descriptor(descriptor, sizeof(descriptor)) > 0);
    assert(strstr(descriptor, "stream=12:") == NULL);
    dbus_message_unref(missing_middle);

    // Malformed Start data uses the same latch as denial and transport errors.
    DBusMessage *bad = make_test_start_response(1);
    int parse_rc = portal_parse_start_streams(bad);
    assert(parse_rc < 0);
    portal_ensure_session_finish(parse_rc);
    assert(bd_denied);
    dbus_message_unref(bad);
    assert(blooddrive_portal_remote_close() == 0);
    assert(!bd_denied);
    bd_stream_count = 0;
    puts("strict Start streams, shifted canvas origins, and handshake latch passed");
}

static void test_stale_token_and_checked_canvas(void) {
    DBusMessage *denied = dbus_message_new_signal("/blooddrive/test", BD_PORTAL_REQUEST, "Response");
    assert(denied != NULL);
    DBusMessageIter iter, dict;
    dbus_message_iter_init_append(denied, &iter);
    uint32_t code = 2;
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_UINT32, &code);
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);
    dbus_message_iter_close_container(&iter, &dict);
    assert(!portal_stale_token_response(denied));
    dbus_message_unref(denied);

    DBusMessage *stale = dbus_message_new_signal("/blooddrive/test", BD_PORTAL_REQUEST, "Response");
    assert(stale != NULL);
    dbus_message_iter_init_append(stale, &iter);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_UINT32, &code);
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);
    portal_dict_string(&dict, "error", "stale restore token");
    dbus_message_iter_close_container(&iter, &dict);
    assert(portal_stale_token_response(stale));
    dbus_message_unref(stale);

    snprintf(bd_restore_token, sizeof(bd_restore_token), "token");
    assert(!portal_select_devices_retry(2, 0)); // denial never retries
    assert(portal_select_devices_retry(3, 0));  // explicit stale token retries once
    assert(!portal_select_devices_retry(3, 1));
    bd_restore_token[0] = '\0';
    assert(!portal_select_devices_retry(3, 0));

    bd_stream_count = 2;
    bd_stream_x[0] = INT32_MAX - 1;
    bd_stream_x[1] = INT32_MAX;
    bd_stream_y[0] = bd_stream_y[1] = 0;
    bd_stream_w[0] = bd_stream_w[1] = 2;
    bd_stream_h[0] = bd_stream_h[1] = 1;
    uint32_t cw = 0, ch = 0;
    int64_t ox = 0, oy = 0;
    assert(portal_canvas(&cw, &ch, &ox, &oy) == 0);
    assert(ox == (int64_t)INT32_MAX - 1 && cw == 3 && ch == 1);
    bd_stream_x[0] = INT32_MIN;
    bd_stream_x[1] = INT32_MAX;
    bd_stream_w[0] = bd_stream_w[1] = 1;
    assert(portal_canvas(&cw, &ch, &ox, &oy) < 0);
    bd_stream_count = 0;
    puts("stale-token retry gate and checked 64-bit canvas arithmetic passed");
}

static void test_parent_window_override(void) {
    char parent[64];
    assert(setenv("BLOODDRIVE_PORTAL_PARENT_WINDOW", "x11:1234", 1) == 0);
    portal_parent_window(parent, sizeof(parent));
    assert(strcmp(parent, "x11:1234") == 0);
    assert(unsetenv("BLOODDRIVE_PORTAL_PARENT_WINDOW") == 0);
    puts("portal parent-window override passed");
}

static void test_dispatch_buffer(void) {
    enum { LARGE_LINE = 5000 };
    int fds[2];
    assert(pipe(fds) == 0);
    bd_dispatch_pid = -1;
    bd_dispatch_in = -1;
    bd_dispatch_err = -1;
    bd_dispatch_out = fds[0];
    size_t payload_len = 4 + LARGE_LINE + 1 + 6;
    uint8_t *payload = malloc(payload_len);
    assert(payload != NULL);
    memcpy(payload, "one\n", 4);
    memset(payload + 4, 'x', LARGE_LINE);
    payload[4 + LARGE_LINE] = '\n';
    memcpy(payload + 5 + LARGE_LINE, "three\n", 6);
    assert(write_all(fds[1], payload, payload_len) == 0);
    assert(close(fds[1]) == 0);

    uint8_t small[8], large[LARGE_LINE + 1], third[6];
    memset(small, 0x5a, sizeof(small));
    assert(blooddrive_dispatch_read_line((char *)small, sizeof(small), 1000) == 4);
    assert(memcmp(small, "one\n", 4) == 0);
    memset(small, 0x5a, sizeof(small));
    assert(blooddrive_dispatch_read_line((char *)small, sizeof(small), 1000) == -2);
    for (size_t i = 0; i < sizeof(small); ++i) assert(small[i] == 0x5a);
    assert(blooddrive_dispatch_read_line((char *)large, sizeof(large), 1000) == LARGE_LINE + 1);
    for (size_t i = 0; i < LARGE_LINE; ++i) assert(large[i] == 'x');
    assert(large[LARGE_LINE] == '\n');
    assert(blooddrive_dispatch_read_line((char *)third, sizeof(third), 1000) == 6);
    assert(memcmp(third, "three\n", 6) == 0);

    bd_dispatch_close_fds();
    free(payload);
    puts("dispatcher fragmented reads, queued lines, and retry buffers passed");
}

// The test executable is symlinked as gst-launch-1.0. posix_spawnp therefore
// exercises the production spawn path while this mode supplies deterministic
// PipeWire input and RGBA output without starting GStreamer itself.
static int fake_gst_main(int argc, char **argv) {
    const char *dir = getenv("BD_PORTAL_TEST_DIR");
    const char *source = NULL;
    const char *caps = NULL;
    int persistent = 0;
    assert(dir != NULL);
    for (int i = 1; i < argc; ++i) {
        if (!strncmp(argv[i], "target-object=", 14) || !strncmp(argv[i], "path=", 5)) source = argv[i];
        if (!strncmp(argv[i], "video/x-raw,format=RGBA,", 24)) caps = argv[i];
        if (!strcmp(argv[i], "num-buffers=-1")) persistent = 1;
    }
    assert(source != NULL && caps != NULL);
    char log_path[PATH_MAX];
    assert(snprintf(log_path, sizeof(log_path), "%s/%s.args", dir, source) > 0);
    int log = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(log >= 0);
    for (int i = 1; i < argc; ++i) assert(dprintf(log, "%s\n", argv[i]) > 0);
    assert(close(log) == 0);

    uint32_t width = 0, height = 0;
    assert(sscanf(caps, "video/x-raw,format=RGBA,width=%u,height=%u", &width, &height) == 2);
    uint8_t marker = 0;
    if (read_all(0, &marker, 1) != 0) return 0; // closed authorized remote
    size_t need = (size_t)width * height * 4u;
    uint8_t *frame = malloc(need);
    assert(frame != NULL);
    // 0xfe makes a persistent reader exit without a frame, while a one-shot
    // child still produces its normal frame.  This drives independent fallback.
    if (persistent && marker == 0xfe) {
        free(frame);
        return 0;
    }
    if (!persistent && marker == 0xee) {
        size_t short_need = need / 2;
        for (size_t i = 0; i < short_need; ++i) frame[i] = (uint8_t)(marker + i * 13u);
        (void)write_all(1, frame, short_need);
        free(frame);
        return 0;
    }
    for (;;) {
        for (size_t i = 0; i < need; ++i) frame[i] = (uint8_t)(marker + i * 13u);
        if (write_all(1, frame, need) != 0) break; // fdsink arrives as fd=1
        if (!persistent || marker == 0xff) break;   // 0xff exits after one frame
        marker++;
        usleep(1000);
    }
    free(frame);
    return 0;
}

static void read_args(const char *dir, const char *source, char *out, size_t cap) {
    char path[PATH_MAX];
    assert(snprintf(path, sizeof(path), "%s/%s.args", dir, source) > 0);
    int fd = open(path, O_RDONLY);
    assert(fd >= 0);
    struct stat st;
    assert(fstat(fd, &st) == 0);
    assert(st.st_size > 0 && (size_t)st.st_size < cap);
    assert(read_all(fd, (uint8_t *)out, (size_t)st.st_size) == 0);
    out[st.st_size] = '\0';
    assert(close(fd) == 0);
}

static void assert_pipeline_args(const char *args, const char *source, const char *caps) {
    assert(strstr(args, "pipewiresrc\n") != NULL);
    assert(strstr(args, "fd=0\n") != NULL);
    assert(strstr(args, source) != NULL);
    assert(strstr(args, "keepalive-time=250\n") != NULL);
    assert(strstr(args, "num-buffers=1\n") != NULL); // one fresh frame, then EOS
    assert(strstr(args, "videorate\n") != NULL);
    assert(strstr(args, "videoscale\n") != NULL);
    assert(strstr(args, caps) != NULL);
    assert(strstr(args, "fdsink\n") != NULL);
    assert(strstr(args, "fd=1\n") != NULL);
}

static void make_remote_pair(int sv[2]) {
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) == 0);
}

static void test_gst_spawn(void) {
    assert(setenv("BLOODDRIVE_DISABLE_PERSISTENT", "1", 1) == 0);
    char dir[] = "/tmp/opencode/portal-gst-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char exe[PATH_MAX];
    assert(snprintf(exe, sizeof(exe), "%s/gst-launch-1.0", dir) > 0);
    assert(test_executable[0] != '\0');
    assert(symlink(test_executable, exe) == 0);
    assert(setenv("BD_PORTAL_TEST_DIR", dir, 1) == 0);
    assert(setenv("PATH", dir, 1) == 0);
    bd_pw_remote_settle = 0;

    // Repeated one-shot calls consume new input and produce new output; no
    // frame or process is reused across calls.
    int primary[2];
    make_remote_pair(primary);
    bd_stream_count = 1;
    bd_stream_node[0] = 41;
    bd_stream_serial[0] = 987654;
    bd_pw_fd = primary[0];
    const uint32_t markers[2] = {0x31, 0xa7};
    for (int call = 0; call < 2; ++call) {
        uint8_t marker = (uint8_t)markers[call];
        assert(write_all(primary[1], &marker, 1) == 0);
        uint8_t frame[16];
        int64_t got = portal_consume_gst(41, 2, 2, portal_pw_fd_for_stream(0), frame, sizeof(frame));
        assert(got == (int64_t)sizeof(frame));
        for (size_t i = 0; i < sizeof(frame); ++i) assert(frame[i] == (uint8_t)(marker + i * 13u));
        assert(fcntl(primary[0], F_GETFD) >= 0); // parent retains its authorization
    }
    char args[4096], caps[160];
    snprintf(caps, sizeof(caps), "video/x-raw,format=RGBA,width=2,height=2");
    read_args(dir, "target-object=987654", args, sizeof(args));
    assert_pipeline_args(args, "target-object=987654", caps);
    close(primary[0]);
    close(primary[1]);

    // Concurrent children receive different authorized sockets as stdin. The
    // primary global fd and the secondary extra fd must never be interchanged.
    int secondaries[2];
    make_remote_pair(secondaries);
    bd_stream_count = 2;
    bd_stream_node[0] = 51;
    bd_stream_node[1] = 52;
    bd_stream_serial[0] = 1001;
    bd_stream_serial[1] = 2002;
    bd_stream_w[0] = bd_stream_w[1] = 2;
    bd_stream_h[0] = bd_stream_h[1] = 2;
    int primary_again[2];
    make_remote_pair(primary_again);
    bd_pw_fd = primary_again[0];
    bd_pw_extra_initialized = 1;
    bd_pw_extra_fd[0] = -1;
    bd_pw_extra_fd[1] = secondaries[0];
    assert(portal_pw_fd_for_stream(0) == primary_again[0]);
    assert(portal_pw_fd_for_stream(1) == secondaries[0]);

    pid_t pids[2] = {-1, -1};
    int outputs[2] = {-1, -1};
    int remotes[2] = {primary_again[0], secondaries[0]};
    uint8_t independent_markers[2] = {0x5c, 0xe3};
    for (int i = 0; i < 2; ++i) {
        assert(write_all(remotes[i] == primary_again[0] ? primary_again[1] : secondaries[1],
                         &independent_markers[i], 1) == 0);
        assert(portal_gst_spawn_child(bd_stream_node[i], 2, 2, portal_pw_fd_for_stream(i),
                                      &pids[i], &outputs[i]) == 0);
    }
    for (int i = 0; i < 2; ++i) {
        uint8_t frame[16];
        assert(read_all(outputs[i], frame, sizeof(frame)) == 0);
        for (size_t p = 0; p < sizeof(frame); ++p)
            assert(frame[p] == (uint8_t)(independent_markers[i] + p * 13u));
#if defined(F_GETPIPE_SZ)
        // The capture pipes carry multi-megabyte frames with fewer wake-ups
        // than the 64 KiB default; 256 KiB keeps the check robust under a
        // restrictive pipe-max-size.
        assert(fcntl(outputs[i], F_GETPIPE_SZ) >= (1 << 18));
#endif
        assert(close(outputs[i]) == 0);
        int status = 0;
        assert(waitpid(pids[i], &status, 0) == pids[i]);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        assert(fcntl(remotes[i], F_GETFD) >= 0);
    }
    read_args(dir, "target-object=1001", args, sizeof(args));
    assert_pipeline_args(args, "target-object=1001", caps);
    read_args(dir, "target-object=2002", args, sizeof(args));
    assert_pipeline_args(args, "target-object=2002", caps);

    // Closed standard descriptors must not break the spawn actions: the
    // socket and capture pipe are relocated before their dup2 operations.
    // Valgrind owns stderr for its own spawn/log bookkeeping. Preserve that
    // one descriptor only under Valgrind; normal and ASan runs still close all
    // three descriptors and exercise the complete low-fd path.
    const char *preload = getenv("LD_PRELOAD");
    int preserve_valgrind_stderr = preload != NULL && strstr(preload, "vgpreload") != NULL;
    int saved_std[3] = {-1, -1, -1};
    for (int i = 0; i < 3; ++i) {
        if (i == 2 && preserve_valgrind_stderr) continue;
        saved_std[i] = fcntl(i, F_DUPFD_CLOEXEC, 3);
        assert(saved_std[i] >= 0);
    }
    for (int i = 0; i < 3; ++i) {
        if (i == 2 && preserve_valgrind_stderr) continue;
        assert(close(i) == 0);
    }
    int low_remote[2];
    make_remote_pair(low_remote);
    assert(low_remote[0] == 0 && low_remote[1] == 1);
    bd_stream_count = 1;
    bd_stream_node[0] = 53;
    bd_stream_serial[0] = 3003;
    bd_pw_fd = low_remote[0];
    uint8_t low_marker = 0x79;
    assert(write_all(low_remote[1], &low_marker, 1) == 0);
    uint8_t low_frame[16];
    int64_t low_got = portal_consume_gst(53, 2, 2, low_remote[0], low_frame, sizeof(low_frame));
    assert(low_got == (int64_t)sizeof(low_frame));
    for (size_t i = 0; i < sizeof(low_frame); ++i)
        assert(low_frame[i] == (uint8_t)(low_marker + i * 13u));
    assert(fcntl(low_remote[0], F_GETFD) >= 0);
    assert(close(low_remote[0]) == 0);
    assert(close(low_remote[1]) == 0);
    for (int i = 0; i < 3; ++i) {
        if (i == 2 && preserve_valgrind_stderr) continue;
        assert(dup2(saved_std[i], i) == i);
        assert(close(saved_std[i]) == 0);
    }
    bd_pw_fd = -1;
    bd_stream_count = 0;
    read_args(dir, "target-object=3003", args, sizeof(args));
    assert_pipeline_args(args, "target-object=3003", caps);

    // Exercise the authorized capture core without opening D-Bus. An exactly
    // aligned frame goes straight to the destination; a clipped request still
    // uses the temporary frame and composition path.
    snprintf(bd_session, sizeof(bd_session), "/blooddrive/test");
    blooddrive_portal_batch_scope(0);
    bd_stream_count = 1;
    bd_stream_node[0] = 61;
    bd_stream_serial[0] = 4004;
    bd_stream_x[0] = bd_stream_y[0] = 0;
    bd_stream_w[0] = bd_stream_h[0] = 2;
    bd_pw_fd = secondaries[0];
    uint8_t exact_marker = 0x42;
    assert(write_all(secondaries[1], &exact_marker, 1) == 0);
    uint8_t exact[16];
    assert(portal_capture_region_connected(NULL, exact, sizeof(exact), 2, 2, 0, 0) == 16);
    for (size_t i = 0; i < sizeof(exact); ++i) assert(exact[i] == (uint8_t)(exact_marker + i * 13u));
    read_args(dir, "target-object=4004", args, sizeof(args));
    assert_pipeline_args(args, "target-object=4004", caps);

    uint8_t clip_marker = 0x43;
    assert(write_all(secondaries[1], &clip_marker, 1) == 0);
    uint8_t clipped[32];
    assert(portal_capture_region_connected(NULL, clipped, sizeof(clipped), 4, 2, -1, 0) == 32);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 4; ++x) {
            size_t p = ((size_t)y * 4u + (size_t)x) * 4u;
            if (x == 1 || x == 2) {
                size_t source_pixel = (size_t)y * 2u + (size_t)(x - 1);
                for (size_t c = 0; c < 4; ++c)
                    assert(clipped[p + c] == (uint8_t)(clip_marker + (source_pixel * 4u + c) * 13u));
            } else {
                for (size_t c = 0; c < 4; ++c) assert(clipped[p + c] == 0);
            }
        }
    }
    // The composition path reuses its scratch frame buffers across calls
    // instead of allocating per capture; the next one-shot frame must still
    // land completely fresh in the same buffer.
    uint8_t *clip_buffer = bd_capture_frames[0];
    assert(clip_buffer != NULL);
    uint8_t clip2_marker = 0x44;
    assert(write_all(secondaries[1], &clip2_marker, 1) == 0);
    uint8_t clipped2[32];
    assert(portal_capture_region_connected(NULL, clipped2, sizeof(clipped2), 4, 2, -1, 0) == 32);
    assert(bd_capture_frames[0] == clip_buffer);
    for (int y = 0; y < 2; ++y) {
        for (int x = 1; x <= 2; ++x) {
            size_t p = ((size_t)y * 4u + (size_t)x) * 4u;
            size_t source_pixel = (size_t)y * 2u + (size_t)(x - 1);
            for (size_t c = 0; c < 4; ++c)
                assert(clipped2[p + c] == (uint8_t)(clip2_marker + (source_pixel * 4u + c) * 13u));
        }
    }

    // A region intersecting only the secondary stream must use that stream's
    // extra authorized remote, not the primary global descriptor.
    bd_stream_count = 2;
    bd_stream_node[0] = 62;
    bd_stream_node[1] = 63;
    bd_stream_serial[0] = 4005;
    bd_stream_serial[1] = 4006;
    bd_stream_x[0] = 100;
    bd_stream_x[1] = 0;
    bd_stream_y[0] = bd_stream_y[1] = 0;
    bd_stream_w[0] = bd_stream_w[1] = 2;
    bd_stream_h[0] = bd_stream_h[1] = 2;
    bd_pw_fd = primary_again[0];
    bd_pw_extra_initialized = 1;
    bd_pw_extra_fd[0] = -1;
    bd_pw_extra_fd[1] = secondaries[0];
    uint8_t secondary_marker = 0x64;
    assert(write_all(secondaries[1], &secondary_marker, 1) == 0);
    uint8_t secondary[16];
    assert(portal_capture_region_connected(NULL, secondary, sizeof(secondary), 2, 2, 0, 0) == 16);
    for (size_t i = 0; i < sizeof(secondary); ++i)
        assert(secondary[i] == (uint8_t)(secondary_marker + i * 13u));
    read_args(dir, "target-object=4006", args, sizeof(args));
    assert_pipeline_args(args, "target-object=4006", caps);
    assert(fcntl(primary_again[0], F_GETFD) >= 0);
    assert(fcntl(secondaries[0], F_GETFD) >= 0);
    bd_session[0] = '\0';
    bd_stream_count = 0;
    bd_pw_fd = -1;
    bd_pw_extra_fd[1] = -1;
    bd_pw_extra_initialized = 0;

    close(primary_again[0]);
    close(primary_again[1]);
    close(secondaries[0]);
    close(secondaries[1]);
    bd_pw_fd = -1;
    bd_pw_extra_fd[1] = -1;
    bd_pw_extra_initialized = 0;
    bd_stream_count = 0;

    // A short one-shot frame is a delivery failure, never a successful partial
    // monitor image.
    int short_remote[2];
    make_remote_pair(short_remote);
    bd_stream_count = 1;
    bd_stream_node[0] = 64;
    bd_stream_serial[0] = 5005;
    bd_pw_fd = short_remote[0];
    uint8_t short_marker = 0xee;
    assert(write_all(short_remote[1], &short_marker, 1) == 0);
    uint8_t short_frame[16];
    assert(portal_consume_gst(64, 2, 2, short_remote[0], short_frame, sizeof(short_frame)) < 0);
    assert(close(short_remote[0]) == 0);
    assert(close(short_remote[1]) == 0);
    bd_pw_fd = -1;
    bd_stream_count = 0;

    const char *sources[] = {
        "target-object=987654", "target-object=1001", "target-object=2002", "target-object=3003",
        "target-object=4004", "target-object=4006", "target-object=5005"
    };
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i) {
        char path[PATH_MAX];
        assert(snprintf(path, sizeof(path), "%s/%s.args", dir, sources[i]) > 0);
        assert(unlink(path) == 0);
    }
    assert(unlink(exe) == 0);
    assert(rmdir(dir) == 0);
    assert(unsetenv("BD_PORTAL_TEST_DIR") == 0);
    assert(unsetenv("BLOODDRIVE_DISABLE_PERSISTENT") == 0);
    puts("fake gst spawn, short-frame rejection, region composition, fd ownership, and fresh frames passed");
}

// The fake gst labels each persistent frame with a marker that increments
// per frame, so a fresh capture from a child seeded with `base` may carry
// base + j for a small cadence drift j (the reader caches the newest
// complete frame).  This still proves the frame came from the current child
// rather than a stale one, without pinning which frame won the race.
static int frame_matches_base(const uint8_t *frame, size_t len, uint8_t base) {
    for (unsigned j = 0; j < 32; ++j) {
        int match = 1;
        for (size_t i = 0; i < len; ++i) {
            if (frame[i] != (uint8_t)(base + (uint8_t)j + i * 13u)) { match = 0; break; }
        }
        if (match) return 1;
    }
    return 0;
}

static void test_persistent_reader(void) {
    assert(unsetenv("BLOODDRIVE_DISABLE_PERSISTENT") == 0);
    char dir[] = "/tmp/opencode/portal-persistent-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char exe[PATH_MAX];
    assert(snprintf(exe, sizeof(exe), "%s/gst-launch-1.0", dir) > 0);
    assert(symlink(test_executable, exe) == 0);
    assert(setenv("BD_PORTAL_TEST_DIR", dir, 1) == 0);
    assert(setenv("PATH", dir, 1) == 0);

    int remote[2];
    make_remote_pair(remote);
    bd_stream_count = 1;
    bd_stream_node[0] = 71;
    bd_stream_serial[0] = 7001;
    bd_stream_x[0] = bd_stream_y[0] = 0;
    bd_stream_w[0] = bd_stream_h[0] = 2;
    bd_pw_fd = remote[0];
    bd_pw_extra_initialized = 0;
    bd_pw_remote_settle = 0;
    snprintf(bd_session, sizeof(bd_session), "/blooddrive/persistent-test");
    blooddrive_portal_batch_scope(0);

    uint8_t marker = 0x91;
    assert(write_all(remote[1], &marker, 1) == 0);
    uint8_t frame[16];
    assert(portal_capture_region_connected(NULL, frame, sizeof(frame), 2, 2, 0, 0) == 16);
    assert(frame_matches_base(frame, sizeof(frame), marker));
    assert(bd_persistent[0].active && bd_persistent[0].sequence > 0);

    char args[4096];
    read_args(dir, "target-object=7001", args, sizeof(args));
    assert(strstr(args, "num-buffers=-1\n") != NULL);
    assert(strstr(args, "max-rate=60\n") != NULL);

    // No new remote write is needed: the reader keeps producing complete frames.
    assert(portal_capture_region_connected(NULL, frame, sizeof(frame), 2, 2, 0, 0) == 16);
    bd_persistent_stop_all();
    assert(!bd_persistent[0].active && !bd_persistent[0].thread_started);
    assert(bd_persistent[0].read_fd == -1 && bd_persistent[0].pid == -1 && bd_persistent[0].frame == NULL);

    // A later explicit capture restarts the reader with a fresh authorized input.
    marker = 0xa7;
    assert(write_all(remote[1], &marker, 1) == 0);
    assert(portal_capture_region_connected(NULL, frame, sizeof(frame), 2, 2, 0, 0) == 16);
    assert(frame_matches_base(frame, sizeof(frame), marker));
    bd_persistent_stop_all();

    // A clipped capture composes through the reusable scratch frame instead
    // of allocating per call; the running reader keeps every frame fresh.
    marker = 0xc9;
    assert(write_all(remote[1], &marker, 1) == 0);
    uint8_t clipped[32];
    assert(portal_capture_region_connected(NULL, clipped, sizeof(clipped), 4, 2, -1, 0) == 32);
    assert(bd_capture_frames[0] != NULL);
    uint8_t *clip_buffer = bd_capture_frames[0];
    assert(portal_capture_region_connected(NULL, clipped, sizeof(clipped), 4, 2, -1, 0) == 32);
    assert(bd_capture_frames[0] == clip_buffer);
    bd_persistent_stop_all();

    // Idle cleanup releases the grant, the readers and the scratch frames.
    portal_clear_session();
    assert(bd_capture_frames[0] == NULL && bd_pw_fd == -1);
    assert(bd_session[0] == '\0' && bd_stream_count == 0);
    close(remote[1]);
    char path[PATH_MAX];
    assert(snprintf(path, sizeof(path), "%s/target-object=7001.args", dir) > 0);
    assert(unlink(path) == 0);
    assert(unlink(exe) == 0);
    assert(rmdir(dir) == 0);
    assert(unsetenv("BD_PORTAL_TEST_DIR") == 0);
    puts("persistent reader cache, cleanup, and restart passed");
}

static int wait_reader_state(int index, int want_stop) {
    for (int attempt = 0; attempt < 3000; attempt++) {
        BdPersistentCapture *s = &bd_persistent[index];
        pthread_mutex_lock(&s->mutex);
        int ready = want_stop ? s->stop : (s->sequence > 0);
        pthread_mutex_unlock(&s->mutex);
        if (ready) return 0;
        usleep(1000);
    }
    return -1;
}

static void assert_canvas_region_base(const uint8_t *canvas, uint32_t canvas_w,
                                      uint32_t x, uint32_t y, uint8_t base) {
    for (uint32_t row = 0; row < 2; row++) {
        for (uint32_t col = 0; col < 2; col++) {
            size_t di = ((size_t)(y + row) * canvas_w + x + col) * 4u;
            size_t si = ((size_t)row * 2u + col) * 4u;
            for (size_t c = 0; c < 4; c++)
                assert(canvas[di + c] == (uint8_t)(base + (si + c) * 13u));
        }
    }
}

static void test_independent_reader_recovery(void) {
    assert(unsetenv("BLOODDRIVE_DISABLE_PERSISTENT") == 0);
    char dir[] = "/tmp/opencode/portal-independent-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char exe[PATH_MAX];
    assert(snprintf(exe, sizeof(exe), "%s/gst-launch-1.0", dir) > 0);
    assert(symlink(test_executable, exe) == 0);
    assert(setenv("BD_PORTAL_TEST_DIR", dir, 1) == 0);
    assert(setenv("PATH", dir, 1) == 0);

    int first[2], second[2];
    make_remote_pair(first);
    make_remote_pair(second);
    bd_persistent_init_once();
    bd_persistent_stop_all();
    bd_stream_count = 2;
    bd_stream_node[0] = 81;
    bd_stream_node[1] = 82;
    bd_stream_serial[0] = 8001;
    bd_stream_serial[1] = 8002;
    bd_stream_x[0] = 0;
    bd_stream_x[1] = 2;
    bd_stream_y[0] = bd_stream_y[1] = 0;
    bd_stream_w[0] = bd_stream_w[1] = 2;
    bd_stream_h[0] = bd_stream_h[1] = 2;
    bd_pw_fd = first[0];
    bd_pw_extra_initialized = 1;
    bd_pw_extra_fd[0] = -1;
    bd_pw_extra_fd[1] = second[0];
    bd_pw_remote_settle = 0;
    snprintf(bd_session, sizeof(bd_session), "/blooddrive/independent-test");
    blooddrive_portal_batch_scope(0);

    uint8_t healthy_marker = 0x91, failed_marker = 0xff;
    assert(write_all(first[1], &healthy_marker, 1) == 0);
    assert(write_all(second[1], &failed_marker, 1) == 0);
    assert(bd_persistent_start_one(0) == 0);
    assert(bd_persistent_start_one(1) == 0);
    assert(wait_reader_state(0, 0) == 0);
    assert(wait_reader_state(1, 1) == 0);
    pthread_t healthy_thread = bd_persistent[0].thread;
    pid_t healthy_pid = bd_persistent[0].pid;
    assert(healthy_pid > 0 && bd_persistent[0].active);

    // The restarted persistent reader consumes two 0xfe markers and exits;
    // the one-shot fallback then consumes 0x64 and supplies the missing tile.
    uint8_t fallback_markers[3] = {0xfe, 0xfe, 0x64};
    assert(write_all(second[1], fallback_markers, sizeof(fallback_markers)) == 0);
    uint8_t canvas[32];
    int64_t got = portal_capture_region_connected(NULL, canvas, sizeof(canvas), 4, 2, 0, 0);
    assert(got == (int64_t)sizeof(canvas));
    assert(bd_persistent[0].active && bd_persistent[0].pid == healthy_pid);
    assert(pthread_equal(bd_persistent[0].thread, healthy_thread));
    assert(!bd_persistent[1].active);
    assert_canvas_region_base(canvas, 4, 2, 0, 0x64);

    // If the failed stream remains unavailable, acquisition fails without
    // stopping or replacing the healthy reader.
    assert(close(second[1]) == 0);
    second[1] = -1;
    got = portal_capture_region_connected(NULL, canvas, sizeof(canvas), 4, 2, 0, 0);
    assert(got < 0);
    assert(bd_persistent[0].active && bd_persistent[0].pid == healthy_pid);
    assert(pthread_equal(bd_persistent[0].thread, healthy_thread));
    assert(!bd_persistent[1].active);

    bd_persistent_stop_all();
    portal_clear_session();
    assert(close(first[1]) == 0);
    char path[PATH_MAX];
    const char *sources[] = {"target-object=8001", "target-object=8002"};
    for (size_t i = 0; i < 2; i++) {
        assert(snprintf(path, sizeof(path), "%s/%s.args", dir, sources[i]) > 0);
        assert(unlink(path) == 0);
    }
    assert(unlink(exe) == 0);
    assert(rmdir(dir) == 0);
    assert(unsetenv("BD_PORTAL_TEST_DIR") == 0);
    bd_stream_count = 0;
    bd_session[0] = '\0';
    puts("independent reader recovery preserves healthy identity and combines fallback frames");
}

int main(int argc,char **argv) {
    const char *slash = strrchr(argv[0], '/');
    const char *program = slash ? slash + 1 : argv[0];
    if (!strcmp(program, "gst-launch-1.0")) return fake_gst_main(argc, argv);
    assert(save_test_executable(argv[0]) == 0);
    compare();
    test_opaque_filter();
    test_png_equivalence();
    test_png_scratch_reuse();
    compare_portal_region();
    test_batch_scope();
    test_parent_window_override();
    test_dispatch_buffer();
    test_start_stream_handshake();
    test_stale_token_and_checked_canvas();
    test_gst_spawn();
    test_persistent_reader();
    test_independent_reader_recovery();
    if (argc>1 && !strcmp(argv[1],"--bench")) { benchmark(); png_bench(); }
    return 0;
}
