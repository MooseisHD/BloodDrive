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

static void wayland_hud_fixture(struct bd_overlay *ov, int32_t width, int32_t height) {
    memset(ov, 0, sizeof(*ov));
    ov->width = width;
    ov->height = height;
    ov->scale_num = 256;
    ov->scale_den = 256;
    ov->pressed_button = BD_BUTTON_NONE;
    ov->panel_pressed = BD_PANEL_NONE;
    ov->panel_focus = BD_PANEL_NONE;
    strcpy(ov->hud_panel_tab, "Home");
}

static void wayland_output_fixture(struct bd_overlay *ov, struct bd_ctx *ctx,
                                   struct bd_output *output) {
    memset(ctx, 0, sizeof(*ctx));
    memset(output, 0, sizeof(*output));
    output->lx = -400;
    output->ly = -200;
    output->lw = 800;
    output->lh = 600;
    ctx->outs[0] = *output;
    ctx->nouts = 1;
    ov->ctx = ctx;
    ov->output = &ctx->outs[0];
    ov->placed_x = output->lx;
    ov->placed_y = output->ly;
    ov->request_x = output->lx;
    ov->request_y = output->ly;
}

static void wayland_reset_events(struct bd_overlay *ov) {
    ov->event_head = 0;
    ov->event_count = 0;
    memset(&ov->current_event, 0, sizeof(ov->current_event));
    bd_hud_reset_pointer(ov);
    ov->prompt_editing = 0;
}

static void wayland_expect_event(struct bd_overlay *ov, int32_t code, const char *text) {
    int32_t got = bd_hud_pop_event(ov);
    if (got != code || strcmp(ov->current_event.text, text) != 0) {
        fprintf(stderr, "intent mismatch: got code=%d text='%s', expected code=%d text='%s' (geometry %dx%d) state=%u\n",
                got, ov->current_event.text, code, text, ov->width, ov->height, ov->hud_state);
    }
    CHECK(got == code);
    CHECK(strcmp(ov->current_event.text, text) == 0);
    CHECK(bd_hud_pop_event(ov) == 0);
}

static void wayland_click_pill(struct bd_overlay *ov, int button) {
    BdHudRect rects[4];
    CHECK(bd_hud_control_rects(ov, rects) == 4);
    double x = rects[button].x + rects[button].width / 2.0;
    double y = rects[button].y + rects[button].height / 2.0;
    int32_t root_x = bd_hud_global_x(ov, x), root_y = bd_hud_global_y(ov, y);
    bd_hud_pointer_press(ov, x, y, root_x, root_y);
    CHECK(ov->event_count == 0);
    bd_hud_pointer_release(ov, x, y, root_x, root_y);
}

static void wayland_click_panel(struct bd_overlay *ov, int control) {
    BdHudRect rects[BD_HUD_PANEL_CONTROL_CAP];
    CHECK(bd_hud_panel_control_rects(ov, rects) == BD_HUD_PANEL_CONTROL_CAP);
    double x = rects[control].x + rects[control].width / 2.0;
    double y = rects[control].y + rects[control].height / 2.0;
    int32_t root_x = bd_hud_global_x(ov, x), root_y = bd_hud_global_y(ov, y);
    bd_hud_pointer_press(ov, x, y, root_x, root_y);
    CHECK(ov->event_count == 0);
    bd_hud_pointer_release(ov, x, y, root_x, root_y);
}

static void test_wayland_pill_intents(void) {
    struct bd_overlay ov;
    struct bd_ctx ctx;
    struct bd_output output;
    wayland_hud_fixture(&ov, 240, 44);
    wayland_output_fixture(&ov, &ctx, &output);
    CHECK(bd_hud_is_collapsed(&ov));
    wayland_click_pill(&ov, BD_BUTTON_EXPAND);
    wayland_expect_event(&ov, BD_HUD_EVENT_EXPAND, "expand");
    wayland_click_pill(&ov, BD_BUTTON_MIC);
    wayland_expect_event(&ov, BD_HUD_EVENT_MIC_ON, "mic_on");
    ov.hud_state = 1;
    wayland_click_pill(&ov, BD_BUTTON_MIC);
    wayland_expect_event(&ov, BD_HUD_EVENT_MIC_OFF, "mic_off");
    ov.hud_state = 6;
    wayland_click_pill(&ov, BD_BUTTON_PAUSE);
    wayland_expect_event(&ov, BD_HUD_EVENT_PAUSE, "pause");
    ov.hud_state = 5;
    wayland_click_pill(&ov, BD_BUTTON_PAUSE);
    wayland_expect_event(&ov, BD_HUD_EVENT_RESUME, "resume");
    wayland_click_pill(&ov, BD_BUTTON_STOP);
    wayland_expect_event(&ov, BD_HUD_EVENT_STOP, "stop");

    wayland_reset_events(&ov);
    bd_hud_handle_key(&ov, XK_Return, 0, NULL, 0);
    wayland_expect_event(&ov, BD_HUD_EVENT_EXPAND, "expand");
    bd_hud_handle_key(&ov, XK_m, 0, "m", 1);
    wayland_expect_event(&ov, BD_HUD_EVENT_MIC_ON, "mic_on");
    ov.hud_state = 6;
    bd_hud_handle_key(&ov, XK_p, 0, "p", 1);
    wayland_expect_event(&ov, BD_HUD_EVENT_PAUSE, "pause");
    bd_hud_handle_key(&ov, XK_s, BD_KEY_CONTROL | BD_KEY_ALT, "s", 1);
    wayland_expect_event(&ov, BD_HUD_EVENT_STOP, "stop");
    bd_hud_handle_key(&ov, XK_Escape, 0, NULL, 0);
    wayland_expect_event(&ov, BD_HUD_EVENT_HIDE, "hide");

    wayland_reset_events(&ov);
    BdHudRect rects[4];
    CHECK(bd_hud_control_rects(&ov, rects) == 4);
    double x = rects[BD_BUTTON_EXPAND].x + rects[BD_BUTTON_EXPAND].width / 2.0;
    double y = rects[BD_BUTTON_EXPAND].y + rects[BD_BUTTON_EXPAND].height / 2.0;
    int32_t root_x = bd_hud_global_x(&ov, x), root_y = bd_hud_global_y(&ov, y);
    bd_hud_pointer_press(&ov, x, y, root_x, root_y);
    bd_hud_pointer_motion(&ov, x + 20, y + 10, root_x + 20, root_y + 10);
    CHECK(ov.dragging && ov.event_count == 1);
    bd_hud_pointer_motion(&ov, x + 25, y + 12, root_x + 25, root_y + 12);
    CHECK(ov.event_count == 1); // newest drag position coalesces
    wayland_expect_event(&ov, BD_HUD_EVENT_DRAG, "drag");
    bd_hud_pointer_release(&ov, x + 25, y + 12, root_x + 25, root_y + 12);
    CHECK(bd_hud_pop_event(&ov) == 0); // no expand click after a drag
}

static void test_wayland_panel_intents(void) {
    struct bd_overlay ov;
    struct bd_ctx ctx;
    struct bd_output output;
    wayland_hud_fixture(&ov, 520, 640);
    wayland_output_fixture(&ov, &ctx, &output);
    CHECK(bd_hud_is_expanded_panel(&ov));
    for (int tab = 0; tab < BD_HUD_PANEL_TAB_COUNT; tab++) {
        wayland_reset_events(&ov);
        wayland_click_panel(&ov, tab);
        wayland_expect_event(&ov, BD_HUD_EVENT_TAB, bd_hud_panel_tab_names[tab]);
    }
    wayland_reset_events(&ov);
    CHECK(blooddrive_wl_overlay_set_panel_prompt(&ov, "first\nsecond") == 0);
    wayland_click_panel(&ov, BD_PANEL_SUBMIT);
    wayland_expect_event(&ov, BD_HUD_EVENT_PROMPT_SUBMIT, "first\nsecond");
    CHECK(blooddrive_wl_overlay_set_confirmation(&ov, "Delete this file?") == 0);
    wayland_click_panel(&ov, BD_PANEL_APPROVE);
    wayland_expect_event(&ov, BD_HUD_EVENT_APPROVE, "approve");
    wayland_click_panel(&ov, BD_PANEL_REJECT);
    wayland_expect_event(&ov, BD_HUD_EVENT_REJECT, "reject");
    ov.panel_pressed = BD_PANEL_APPROVE;
    ov.panel_focus = BD_PANEL_REJECT;
    CHECK(blooddrive_wl_overlay_set_confirmation(&ov, NULL) == 0);
    CHECK(ov.hud_confirmation[0] == '\0');
    CHECK(ov.panel_pressed == BD_PANEL_NONE && ov.panel_focus == BD_PANEL_NONE);
    CHECK(!bd_hud_panel_control_enabled(&ov, BD_PANEL_APPROVE));

    wayland_reset_events(&ov);
    ov.hud_state = 6;
    wayland_click_panel(&ov, BD_PANEL_PAUSE);
    wayland_expect_event(&ov, BD_HUD_EVENT_PAUSE, "pause");
    ov.hud_state = 5;
    wayland_click_panel(&ov, BD_PANEL_PAUSE);
    wayland_expect_event(&ov, BD_HUD_EVENT_RESUME, "resume");
    wayland_click_panel(&ov, BD_PANEL_STOP);
    wayland_expect_event(&ov, BD_HUD_EVENT_STOP, "stop");
    wayland_click_panel(&ov, BD_PANEL_CLOSE);
    wayland_expect_event(&ov, BD_HUD_EVENT_PANEL_CLOSE, "panel_close");

    wayland_reset_events(&ov);
    CHECK(blooddrive_wl_overlay_set_confirmation(&ov, "keyboard decision") == 0);
    bd_hud_handle_key(&ov, XK_a, 0, "a", 1);
    wayland_expect_event(&ov, BD_HUD_EVENT_APPROVE, "approve");
    bd_hud_handle_key(&ov, XK_r, 0, "r", 1);
    wayland_expect_event(&ov, BD_HUD_EVENT_REJECT, "reject");
    CHECK(blooddrive_wl_overlay_set_confirmation(&ov, NULL) == 0);

    wayland_reset_events(&ov);
    CHECK(blooddrive_wl_overlay_set_panel_tab(&ov, "Automation") == 0);
    wayland_click_panel(&ov, BD_PANEL_RECORD_START);
    wayland_expect_event(&ov, BD_HUD_EVENT_PROMPT_SUBMIT, "record start");
    wayland_click_panel(&ov, BD_PANEL_RECORD_STOP);
    wayland_expect_event(&ov, BD_HUD_EVENT_PROMPT_SUBMIT, "record stop");
    wayland_click_panel(&ov, BD_PANEL_RECORD_STATUS);
    wayland_expect_event(&ov, BD_HUD_EVENT_PROMPT_SUBMIT, "record status");
}

static void test_wayland_quick_actions(void) {
    struct bd_overlay ov;
    struct bd_ctx ctx;
    struct bd_output output;
    wayland_hud_fixture(&ov, 520, 640);
    wayland_output_fixture(&ov, &ctx, &output);
    const int controls[3] = {
        BD_PANEL_RECORD_START, BD_PANEL_RECORD_STOP, BD_PANEL_RECORD_STATUS,
    };
    for (int tab = 0; tab < BD_HUD_PANEL_TAB_COUNT; tab++) {
        CHECK(blooddrive_wl_overlay_set_panel_tab(&ov, bd_hud_panel_tab_names[tab]) == 0);
        CHECK(blooddrive_wl_overlay_set_panel_prompt(&ov, "") == 0);
        for (int slot = 0; slot < 3; slot++) {
            wayland_reset_events(&ov);
            wayland_click_panel(&ov, controls[slot]);
            wayland_expect_event(&ov, BD_HUD_EVENT_PROMPT_SUBMIT,
                                 bd_hud_quick_commands[tab][slot]);
        }
    }
    CHECK(blooddrive_wl_overlay_set_panel_tab(&ov, "Memory") == 0);
    CHECK(blooddrive_wl_overlay_set_panel_prompt(&ov, "remember this") == 0);
    const char *expected[3] = {
        "memory add remember this", "memory search remember this",
        "memory edit last remember this",
    };
    for (int slot = 0; slot < 3; slot++) {
        wayland_reset_events(&ov);
        wayland_click_panel(&ov, controls[slot]);
        wayland_expect_event(&ov, BD_HUD_EVENT_PROMPT_SUBMIT, expected[slot]);
    }
}

static void test_wayland_keyboard_editing(void) {
    struct bd_overlay ov;
    struct bd_ctx ctx;
    struct bd_output output;
    wayland_hud_fixture(&ov, 520, 640);
    wayland_output_fixture(&ov, &ctx, &output);
    wayland_click_panel(&ov, BD_PANEL_PROMPT);
    CHECK(ov.prompt_editing);
    bd_hud_handle_key(&ov, XK_b, 0, "b", 1);
    bd_hud_handle_key(&ov, XK_Return, 0, "\r", 1);
    CHECK(strcmp(ov.hud_panel_prompt, "b\n") == 0);
    bd_hud_handle_key(&ov, XK_Return, BD_KEY_CONTROL, "\r", 1);
    wayland_expect_event(&ov, BD_HUD_EVENT_PROMPT_SUBMIT, "b\n");
    bd_hud_handle_key(&ov, XK_Escape, 0, NULL, 0);
    CHECK(!ov.prompt_editing);
    bd_hud_handle_key(&ov, XK_Escape, 0, NULL, 0);
    wayland_expect_event(&ov, BD_HUD_EVENT_PANEL_CLOSE, "panel_close");

    wayland_reset_events(&ov);
    CHECK(blooddrive_wl_overlay_set_panel_prompt(&ov, "x") == 0);
    wayland_click_panel(&ov, BD_PANEL_PROMPT);
    bd_hud_handle_key(&ov, XK_Tab, 0, NULL, 0);
    CHECK(ov.panel_focus == BD_PANEL_SUBMIT);
    bd_hud_handle_key(&ov, XK_ISO_Left_Tab, BD_KEY_SHIFT, NULL, 0);
    CHECK(ov.panel_focus == BD_PANEL_PROMPT);
}

static void test_wayland_fractional_and_rounded_geometry(void) {
    struct bd_overlay ov;
    memset(&ov, 0, sizeof(ov));
    ov.width = 101;
    ov.height = 61;
    ov.scale_num = 384;
    ov.scale_den = 256;
    CHECK(bd_overlay_recompute_buffer_geometry(&ov) == 0);
    CHECK(ov.buffer_width == 152 && ov.buffer_height == 92);
    ov.width = 780;
    ov.height = 960;
    CHECK(bd_overlay_recompute_buffer_geometry(&ov) == 0);
    CHECK(ov.buffer_width == 1170 && ov.buffer_height == 1440);
    CHECK(bd_hud_is_expanded_panel(&ov));
    BdHudRect rects[BD_HUD_PANEL_CONTROL_CAP];
    CHECK(bd_hud_panel_control_rects(&ov, rects) == BD_HUD_PANEL_CONTROL_CAP);
    BdHudRect home = bd_hud_panel_rect(&ov, 12, 56, 121, 28);
    CHECK(rects[BD_PANEL_HOME].x == home.x && rects[BD_PANEL_HOME].y == home.y);
    CHECK(rects[BD_PANEL_HOME].width == home.width && rects[BD_PANEL_HOME].height == home.height);

    CHECK(!bd_hud_rounded_pixel_inside(0, 0, 240, 44));
    CHECK(!bd_hud_rounded_pixel_inside(239, 43, 240, 44));
    CHECK(bd_hud_rounded_pixel_inside(120, 22, 240, 44));
    CHECK(bd_hud_round_inset(0, 22) > 0);

    unsigned char src[2 * 2 * 4] = {
        255, 0, 0, 255, 0, 255, 0, 255,
        0, 0, 255, 255, 255, 255, 255, 255,
    };
    unsigned char dst[4 * 4 * 4];
    memset(dst, 0, sizeof(dst));
    CHECK(bd_overlay_rgba_to_shm_scaled(dst, 16, src, 8, 2, 2, 4, 4,
                                       WL_SHM_FORMAT_ARGB8888) == 0);
    CHECK(read_pixel(dst) == 0xffff0000u);
    CHECK(read_pixel(dst + 15 * 4) == 0xffffffffu);

    struct bd_output output;
    memset(&output, 0, sizeof(output));
    output.scale = 2;
    ov.output = &output;
    ov.fractional_scale = NULL;
    ov.width = 100;
    ov.height = 50;
    bd_overlay_select_output_scale(&ov);
    CHECK(ov.scale_num == 512 && ov.scale_den == 256);
    CHECK(ov.buffer_width == 200 && ov.buffer_height == 100);
    ov.fractional_scale = (struct wl_proxy *)&ov;
    output.scale = 3;
    bd_overlay_select_output_scale(&ov);
    CHECK(ov.scale_num == 512); // compositor preference wins

    struct bd_overlay scale_ov;
    memset(&scale_ov, 0, sizeof(scale_ov));
    CHECK(blooddrive_wl_overlay_set_scale(&scale_ov, 2, 1) == 0);
    CHECK(blooddrive_wl_overlay_set_scale(&scale_ov, 3, 2) == -1);

    struct bd_overlay huge;
    memset(&huge, 0, sizeof(huge));
    huge.width = INT32_MAX;
    huge.height = 640;
    BdHudRect huge_rects[4];
    CHECK(bd_hud_control_rects(&huge, huge_rects) == 4);
}

static void test_wayland_output_and_exclusion_state(void) {
    struct bd_overlay ov;
    struct bd_ctx ctx;
    struct bd_output output;
    wayland_hud_fixture(&ov, 240, 44);
    wayland_output_fixture(&ov, &ctx, &output);
    CHECK(bd_hud_global_x(&ov, 10) == -390);
    CHECK(bd_hud_global_y(&ov, 20) == -180);
    ctx.overlay = &ov;
    ov.surface = (struct wl_surface *)&ov;
    ctx.outs[0].reg_name = 42;
    bd_registry_remove(&ctx, NULL, 42);
    CHECK(ctx.outs[0].removed && ov.output_lost && ov.close_requested);

    memset(&ov, 0, sizeof(ov));
    ov.capture_exclusion = (struct wl_proxy *)&ov;
    CHECK(blooddrive_wl_overlay_capture_exclusion(&ov) == -1);
    bd_capture_exclusion_state(&ov, NULL, 0, 0);
    CHECK(blooddrive_wl_overlay_capture_exclusion(&ov) == 0);
    bd_capture_exclusion_state(&ov, NULL, 1, 1);
    CHECK(blooddrive_wl_overlay_capture_exclusion(&ov) == 1);
    bd_capture_exclusion_state(&ov, NULL, 0, 0); // revocation fails closed
    CHECK(blooddrive_wl_overlay_capture_exclusion(&ov) == 0);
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
    CHECK(blooddrive_wl_overlay_slot_place(2, NULL, 0, 0) == -1);
    CHECK(blooddrive_wl_overlay_slot_show(0, 8, 6) == -1);
    CHECK(blooddrive_wl_overlay_slot_update(0, (const unsigned char *)"x", 1, 1, 1, 0) == -1);
    CHECK(blooddrive_wl_overlay_slot_hide(0) == -1);
    CHECK(blooddrive_wl_overlay_slot_poll(0, 0) == -1);
    blooddrive_wl_overlay_slot_destroy(0);

    // A changed request must dispose the old slot even when the replacement
    // cannot be created because this child has no compositor.
    struct bd_overlay *old = calloc(1, sizeof(*old));
    CHECK(old != NULL);
    strcpy(old->requested_output, "old-output");
    old->request_x = 1;
    old->request_y = 2;
    bd_overlay_slots[0] = old;
    CHECK(blooddrive_wl_overlay_slot_create(0, "new-output", 3, 4, 0) == -1);
    CHECK(bd_overlay_slots[0] == NULL);
}

static void pump_until_idle(struct bd_overlay *ov) {
    for (int i = 0; i < 1500; i++) {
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
    size_t bytes = (size_t)ov->buffer_width * (size_t)ov->buffer_height * 4u;
    unsigned char *expected = malloc(bytes);
    CHECK(expected != NULL);
    CHECK(bd_overlay_rgba_to_shm_scaled(expected, ov->buffer_width * 4,
                                         ov->last_rgba, ov->width * 4,
                                         ov->width, ov->height,
                                         ov->buffer_width, ov->buffer_height,
                                         ov->format) == 0);
    int matched = 0;
    for (int i = 0; i < 2; i++) {
        struct bd_overlay_buffer *b = ov->buffers[i];
        if (!b || b->width != ov->buffer_width || b->height != ov->buffer_height) continue;
        int same = 1;
        for (int32_t y = 0; y < ov->buffer_height; y++)
            if (memcmp(b->mem + (size_t)y * b->stride,
                       expected + (size_t)y * (ov->buffer_width * 4),
                       (size_t)ov->buffer_width * 4) != 0) same = 0;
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
    CHECK(ov->buffers[0]->width == ov->buffer_width &&
          ov->buffers[0]->height == ov->buffer_height);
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
    test_wayland_pill_intents();
    test_wayland_panel_intents();
    test_wayland_quick_actions();
    test_wayland_keyboard_editing();
    test_wayland_fractional_and_rounded_geometry();
    test_wayland_output_and_exclusion_state();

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
