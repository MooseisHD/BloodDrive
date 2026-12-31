// Native tests for the Wayland xdg-toplevel overlay slice.
//
// The default test run is deterministic and does not need a compositor. The
// optional --smoke run uses the real WAYLAND_DISPLAY and exercises the public
// lifecycle; it is protocol evidence, not a visual/GNOME hardware verification.

#include "../blooddrive_wayland.c"

#include <sys/wait.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

static uint32_t read_pixel(const unsigned char *p) {
    uint32_t pixel;
    memcpy(&pixel, p, sizeof(pixel));
    return pixel;
}

static void test_rgba_conversion_and_strides(void) {
    unsigned char src[2 * 12];
    unsigned char dst[2 * 12];
    memset(src, 0xa5, sizeof(src));
    memset(dst, 0xcc, sizeof(dst));
    const unsigned char pixels[2][2][4] = {
        { { 1, 2, 3, 4 }, { 5, 6, 7, 8 } },
        { { 9, 10, 11, 12 }, { 13, 14, 15, 16 } },
    };
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 2; x++)
            memcpy(src + y * 12 + x * 4, pixels[y][x], 4);

    CHECK(bd_overlay_rgba_to_shm(dst, 12, src, 12, 2, 2,
                                 WL_SHM_FORMAT_ARGB8888) == 0);
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 2; x++) {
            uint32_t expected = ((uint32_t)pixels[y][x][3] << 24) |
                                ((uint32_t)pixels[y][x][0] << 16) |
                                ((uint32_t)pixels[y][x][1] << 8) |
                                pixels[y][x][2];
            CHECK(read_pixel(dst + y * 12 + x * 4) == expected);
        }
        // Both rows have four padding bytes which conversion must preserve.
        for (int i = 8; i < 12; i++) CHECK(dst[y * 12 + i] == 0xcc);
    }

    memset(dst, 0xcc, sizeof(dst));
    CHECK(bd_overlay_rgba_to_shm(dst, 12, src, 12, 2, 2,
                                 WL_SHM_FORMAT_XRGB8888) == 0);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 2; x++)
            CHECK((read_pixel(dst + y * 12 + x * 4) >> 24) == 0xff);
    CHECK(bd_overlay_rgba_to_shm(dst, 7, src, 12, 2, 2,
                                 WL_SHM_FORMAT_ARGB8888) == -1);
    CHECK(bd_overlay_rgba_to_shm(dst, 12, src, 7, 2, 2,
                                 WL_SHM_FORMAT_ARGB8888) == -1);
}

static void test_frame_layout(void) {
    size_t bytes = 0;
    int32_t tight = 0;
    CHECK(bd_overlay_frame_layout(2, 2, 12, 20, &bytes, &tight) == 0);
    CHECK(bytes == 16 && tight == 8);
    CHECK(bd_overlay_frame_layout(2, 2, 0, 16, &bytes, &tight) == 0);
    CHECK(bytes == 16 && tight == 8);
    CHECK(bd_overlay_frame_layout(2, 2, 12, 19, &bytes, &tight) == -1);
    CHECK(bd_overlay_frame_layout(2, 2, 7, 20, &bytes, &tight) == -1);
    CHECK(bd_overlay_frame_layout(0, 2, 0, 0, &bytes, &tight) == -1);
    CHECK(bd_overlay_frame_layout(2, 0, 0, 0, &bytes, &tight) == -1);
}

static void test_monitor_geometry(void) {
    int32_t x = 0, y = 0;
    bd_overlay_clamp_position(-100, 50, 200, 100, -1000, 1000,
                              20, 30, &x, &y);
    CHECK(x == -100 && y == 120);
    bd_overlay_clamp_position(-100, 50, 200, 100, 0, 60,
                              20, 30, &x, &y);
    CHECK(x == 0 && y == 60);
    bd_overlay_clamp_position(-100, 50, 200, 100, 1000, -1000,
                              20, 30, &x, &y);
    CHECK(x == 80 && y == 50);
    bd_overlay_clamp_position(-100, 50, 200, 100, 999, 999,
                              200, 100, &x, &y);
    CHECK(x == -100 && y == 50);
    bd_overlay_clamp_position(0, 0, 0, 0, -7, 9, 20, 30, &x, &y);
    CHECK(x == -7 && y == 9);

    struct bd_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.nouts = 2;
    ctx.outs[0].lx = -200; ctx.outs[0].ly = 0;
    ctx.outs[0].lw = 200; ctx.outs[0].lh = 100;
    ctx.outs[1].lx = 0; ctx.outs[1].ly = 0;
    ctx.outs[1].lw = 300; ctx.outs[1].lh = 100;
    CHECK(bd_overlay_output_at(&ctx, -1, 99) == &ctx.outs[0]);
    CHECK(bd_overlay_output_at(&ctx, 0, 0) == &ctx.outs[1]);
    CHECK(bd_overlay_output_at(&ctx, 300, 0) == NULL);
    CHECK(bd_overlay_output_at(&ctx, -200, 100) == NULL);
}

static void test_unavailable_lifecycle(void) {
    CHECK(setenv("XDG_RUNTIME_DIR", "/tmp/opencode", 1) == 0);
    CHECK(setenv("WAYLAND_DISPLAY", "blooddrive-no-such-display", 1) == 0);
    CHECK(blooddrive_wl_overlay_create(NULL, 0, 0, 1) == NULL);
    char error[256];
    CHECK(blooddrive_wl_error(error, sizeof(error)) > 0);
    CHECK(strstr(error, "Wayland") != NULL || strstr(error, "compositor") != NULL);
    CHECK(blooddrive_wl_overlay_show(NULL, 8, 6) == -1);
    CHECK(blooddrive_wl_overlay_update(NULL, (const unsigned char *)"x", 1,
                                       1, 1, 0) == -1);
    CHECK(blooddrive_wl_overlay_hide(NULL) == -1);
    CHECK(blooddrive_wl_overlay_poll(NULL, 0) == -1);
    blooddrive_wl_overlay_destroy(NULL);
    CHECK(blooddrive_wl_overlay_slot_create(2, NULL, 0, 0, 1) == -1);
    CHECK(blooddrive_wl_overlay_slot_show(0, 8, 6) == -1);
    CHECK(blooddrive_wl_overlay_slot_update(0, (const unsigned char *)"x", 1, 1, 1, 0) == -1);
    CHECK(blooddrive_wl_overlay_slot_hide(0) == -1);
    CHECK(blooddrive_wl_overlay_slot_poll(0, 0) == -1);
    blooddrive_wl_overlay_slot_destroy(0);
}

static void pump_until_idle(struct bd_overlay *ov) {
    for (int i = 0; i < 250; i++) {
        if (!ov->frame_pending && !ov->present_queued && !ov->pending) return;
        CHECK(blooddrive_wl_overlay_poll(ov, 20) >= 0);
    }
    if (ov->frame_pending || ov->present_queued || ov->pending) {
        fprintf(stderr, "Wayland pump timeout: frame_pending=%d present_queued=%d pending=%d visible=%d configured=%d\n",
                ov->frame_pending, ov->present_queued, ov->pending != NULL, ov->visible, ov->configured);
    }
    CHECK(!ov->frame_pending && !ov->present_queued && !ov->pending);
}

static void fill_frame(unsigned char *frame, int32_t width, int32_t height,
                       int32_t stride, unsigned seed) {
    for (int32_t y = 0; y < height; y++) {
        for (int32_t x = 0; x < width * 4; x++)
            frame[(size_t)y * stride + x] =
                (unsigned char)(seed + y * 17 + x * 3);
        for (int32_t x = width * 4; x < stride; x++)
            frame[(size_t)y * stride + x] = 0xee;
    }
}

static void check_last_frame_in_shm(struct bd_overlay *ov) {
    CHECK(ov->last_rgba != NULL);
    size_t bytes = ov->last_len;
    unsigned char *expected = malloc(bytes);
    CHECK(expected != NULL);
    CHECK(bd_overlay_rgba_to_shm(expected, ov->width * 4, ov->last_rgba,
                                 ov->width * 4, ov->width, ov->height,
                                 ov->format) == 0);
    int matched = 0;
    for (int i = 0; i < 2; i++) {
        struct bd_overlay_buffer *b = ov->buffers[i];
        if (!b || b->width != ov->width || b->height != ov->height) continue;
        int same = 1;
        for (int32_t y = 0; y < ov->height; y++)
            if (memcmp(b->mem + (size_t)y * b->stride,
                       expected + (size_t)y * (ov->width * 4),
                       (size_t)ov->width * 4) != 0) same = 0;
        if (same) matched = 1;
    }
    free(expected);
    CHECK(matched);
}

static void test_real_smoke(void) {
    const char *display = getenv("WAYLAND_DISPLAY");
    char records[16384];
    long record_len = blooddrive_wl_outputs(records, sizeof(records));
    CHECK(record_len > 0);
    size_t output_len = 0;
    while (output_len < (size_t)record_len && records[output_len] != '\x1f' &&
           records[output_len] != '\x1e') output_len++;
    CHECK(output_len > 0 && output_len < 128);
    char output_name[128];
    memcpy(output_name, records, output_len);
    output_name[output_len] = '\0';
    struct bd_overlay *ov = blooddrive_wl_overlay_create(output_name, 0, 0, 1);
    if (!ov) {
        char error[256];
        (void)blooddrive_wl_error(error, sizeof(error));
        fprintf(stderr, "real Wayland smoke create failed (display=%s): %s\n",
                display ? display : "(null)", error);
        exit(1);
    }
    CHECK(ov->configured);
    CHECK(ov->click_through);
    CHECK(blooddrive_wl_overlay_show(ov, 8, 6) == 0);
    CHECK(ov->visible && ov->frame_pending);

    unsigned char frame[6 * 40];
    fill_frame(frame, 8, 6, 40, 3);
    CHECK(blooddrive_wl_overlay_update(ov, frame, sizeof(frame), 8, 6, 40) == 0);
    pump_until_idle(ov);
    check_last_frame_in_shm(ov);

    // Several updates while the first callback is outstanding coalesce to the
    // newest frame rather than leaving a callback or allocation stuck.
    for (unsigned i = 0; i < 4; i++) {
        fill_frame(frame, 8, 6, 40, i + 20);
        CHECK(blooddrive_wl_overlay_update(ov, frame, sizeof(frame), 8, 6, 40) == 0);
    }
    pump_until_idle(ov);

    // Resize retires the old generation and allocates the new shm geometry.
    unsigned char small[3 * 24];
    fill_frame(small, 4, 3, 24, 99);
    CHECK(blooddrive_wl_overlay_update(ov, small, sizeof(small), 4, 3, 24) == 0);
    pump_until_idle(ov);
    CHECK(ov->width == 4 && ov->height == 3);
    CHECK(ov->buffers[0] && ov->buffers[1]);
    CHECK(ov->buffers[0]->width == 4 && ov->buffers[0]->height == 3);
    check_last_frame_in_shm(ov);

    // Repeated show and hide/show must re-present the retained RGBA frame.
    CHECK(blooddrive_wl_overlay_show(ov, 4, 3) == 0);
    pump_until_idle(ov);
    check_last_frame_in_shm(ov);

    CHECK(blooddrive_wl_overlay_hide(ov) == 0);
    CHECK(!ov->visible && !ov->frame_callback && !ov->frame_pending);
    CHECK(!ov->present_queued && !ov->pending);
    CHECK(blooddrive_wl_overlay_poll(ov, 0) >= 0);
    CHECK(blooddrive_wl_overlay_show(ov, 4, 3) == 0);
    pump_until_idle(ov);
    check_last_frame_in_shm(ov);
    CHECK(blooddrive_wl_overlay_hide(ov) == 0);

    // Destroy with an outstanding callback as well as after hide.
    int show_rc = blooddrive_wl_overlay_show(ov, 8, 6);
    if (show_rc != 0) {
        char show_error[256];
        (void)blooddrive_wl_error(show_error, sizeof(show_error));
        fprintf(stderr, "show after hide failed: %s\n", show_error);
    }
    CHECK(show_rc == 0);
    CHECK(blooddrive_wl_overlay_update(ov, frame, sizeof(frame), 8, 6, 40) == 0);
    blooddrive_wl_overlay_destroy(ov);
    blooddrive_wl_overlay_destroy(NULL);

    CHECK(blooddrive_wl_overlay_create("blooddrive-no-such-output",
                                       0, 0, 1) == NULL);
    char error[256];
    CHECK(blooddrive_wl_error(error, sizeof(error)) > 0);
    CHECK(strstr(error, "no Wayland output") != NULL);

    // Non-click-through mode uses the same lifecycle with a full input region.
    ov = blooddrive_wl_overlay_create(NULL, 0, 0, 0);
    CHECK(ov != NULL && !ov->click_through);
    unsigned char pixels[16];
    fill_frame(pixels, 2, 2, 8, 123);
    CHECK(blooddrive_wl_overlay_update(ov, pixels, sizeof(pixels), 2, 2, 0) == 0);
    CHECK(blooddrive_wl_overlay_show(ov, 2, 2) == 0);
    pump_until_idle(ov);
    check_last_frame_in_shm(ov);
    CHECK(blooddrive_wl_overlay_hide(ov) == 0);
    blooddrive_wl_overlay_destroy(ov);

    // The HUD's fixed slot adapter uses the same real lifecycle for both the
    // pill and the click-through canvas.
    CHECK(blooddrive_wl_overlay_slot_create(0, output_name, 0, 0, 0) == 0);
    CHECK(blooddrive_wl_overlay_slot_show(0, 2, 2) == 0);
    CHECK(blooddrive_wl_overlay_slot_update(0, pixels, sizeof(pixels), 2, 2, 0) == 0);
    for (int i = 0; i < 5; i++) CHECK(blooddrive_wl_overlay_slot_poll(0, 20) >= 0);
    CHECK(blooddrive_wl_overlay_slot_hide(0) == 0);
    blooddrive_wl_overlay_slot_destroy(0);
    CHECK(blooddrive_wl_overlay_slot_create(1, output_name, 0, 0, 1) == 0);
    CHECK(blooddrive_wl_overlay_slot_show(1, 2, 2) == 0);
    CHECK(blooddrive_wl_overlay_slot_update(1, pixels, sizeof(pixels), 2, 2, 0) == 0);
    for (int i = 0; i < 5; i++) CHECK(blooddrive_wl_overlay_slot_poll(1, 20) >= 0);
    CHECK(blooddrive_wl_overlay_slot_hide(1) == 0);
    blooddrive_wl_overlay_slot_destroy(1);

    printf("wayland_overlay_tests: REAL WAYLAND SMOKE PASSED display=%s output=%s; "
           "create/configure/show/update/coalesce/resize/hide/destroy completed\n",
           display ? display : "(default)", output_name);
}

int main(int argc, char **argv) {
    test_rgba_conversion_and_strides();
    test_frame_layout();
    test_monitor_geometry();

    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        test_unavailable_lifecycle();
        _exit(0);
    }
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    puts("wayland_overlay_tests: pixel conversion, strides, geometry, and unavailable lifecycle passed");

    if (argc == 2 && strcmp(argv[1], "--smoke") == 0)
        test_real_smoke();
    else if (argc != 1) {
        fprintf(stderr, "usage: %s [--smoke]\n", argv[0]);
        return 2;
    }
    return 0;
}
