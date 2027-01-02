// Hud-only native event tests. Include the shim directly so synthetic XEvent
// delivery can exercise the static state machine without requiring an X server.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "blooddrive_hud.c"

static HudCaptureOps production_capture_ops;
static void use_panel_fixture(void);

static void reset_fixture(void) {
    hud_display = NULL;
    hud_window = 0;
    hud_canvas_window = 0;
    hud_gc = NULL;
    hud_canvas_gc = NULL;
    hud_image = NULL;
    hud_canvas_image = NULL;
    hud_image_width = 240;
    hud_image_height = 44;
    hud_canvas_width = 0;
    hud_canvas_height = 0;
    hud_x = 100;
    hud_y = 200;
    hud_canvas_x = 0;
    hud_canvas_y = 0;
    hud_opaque_frame = 1;
    hud_canvas_opaque_frame = 1;
    hud_opacity = 1.0;
    hud_canvas_opacity = 1.0;
    hud_state = 0;
    hud_stop_keycode = 0;
    strcpy(hud_status, "READY");
    hud_model[0] = '\0';
    hud_task[0] = '\0';
    hud_prompt[0] = '\0';
    hud_confirmation_pending = 0;
    hud_annotations_shared = 0;
    hud_panel_tab[0] = '\0';
    strcpy(hud_panel_tab, "Home");
    hud_panel_prompt[0] = '\0';
    hud_prompt_editing = 0;
    hud_saved_focus_valid = 0;
    hud_event_head = 0;
    hud_event_count = 0;
    memset(&hud_current_event, 0, sizeof(hud_current_event));
    hud_capture_ops = production_capture_ops;
    hud_reset_pointer_state();
}

static XEvent button_event(int type, int x, int y, int root_x, int root_y) {
    XEvent event;
    memset(&event, 0, sizeof(event));
    event.type = type;
    event.xbutton.button = Button1;
    event.xbutton.x = x;
    event.xbutton.y = y;
    event.xbutton.x_root = root_x;
    event.xbutton.y_root = root_y;
    return event;
}

static XEvent motion_event(int x, int y, int root_x, int root_y) {
    XEvent event;
    memset(&event, 0, sizeof(event));
    event.type = MotionNotify;
    event.xmotion.x = x;
    event.xmotion.y = y;
    event.xmotion.x_root = root_x;
    event.xmotion.y_root = root_y;
    return event;
}

static void click_control(int button, int root_x, int root_y) {
    HudRect rects[4];
    assert(hud_control_rects(hud_state, rects) == 4);
    int x = rects[button].x + rects[button].width / 2;
    int y = rects[button].y + rects[button].height / 2;
    XEvent press = button_event(ButtonPress, x, y, root_x, root_y);
    hud_handle_event(&press);
    assert(hud_event_count == 0); /* release, not press, activates an intent */
    XEvent release = button_event(ButtonRelease, x, y, root_x, root_y);
    hud_handle_event(&release);
}

static void click_panel_control(int control, int root_x, int root_y) {
    HudRect rects[HUD_PANEL_CONTROL_CAP];
    assert(hud_panel_control_rects(rects) == HUD_PANEL_CONTROL_CAP);
    assert(control >= 0 && control < HUD_PANEL_CONTROL_CAP);
    int x = rects[control].x + rects[control].width / 2;
    int y = rects[control].y + rects[control].height / 2;
    XEvent press = button_event(ButtonPress, x, y, root_x, root_y);
    hud_handle_event(&press);
    assert(hud_event_count == 0);
    XEvent release = button_event(ButtonRelease, x, y, root_x, root_y);
    hud_handle_event(&release);
}

static void expect_event(int32_t code, int32_t x, int32_t y, const char *text) {
    assert(blooddrive_hud_poll_event() == code);
    assert(blooddrive_hud_event_x() == x);
    assert(blooddrive_hud_event_y() == y);
    char buffer[HUD_EVENT_TEXT_CAP];
    int64_t written = blooddrive_hud_event_text(buffer, sizeof(buffer));
    assert(written == (int64_t)strlen(text));
    assert(strcmp(buffer, text) == 0);
    assert(blooddrive_hud_poll_event() == 0);
}

static void test_geometry_and_click_through_gaps(void) {
    reset_fixture();
    assert(hud_is_collapsed());
    assert(!hud_rounded_pixel_inside(0, 0, 240, 44));
    assert(hud_rounded_pixel_inside(120, 22, 240, 44));
    HudRect rects[4];
    assert(hud_control_rects(0, rects) == 4);
    for (int i = 0; i < 4; i++) {
        int x = rects[i].x + rects[i].width / 2;
        int y = rects[i].y + rects[i].height / 2;
        assert(hud_hit_button_local(x, y) == i);
    }
    assert(hud_hit_button_local(0, 0) == HUD_BUTTON_NONE);
    int gap_x = rects[HUD_BUTTON_EXPAND].x + rects[HUD_BUTTON_EXPAND].width + 1;
    assert(hud_hit_button_local(gap_x, 1) == HUD_BUTTON_NONE);
    hud_image_width = 360;
    hud_image_height = 140;
    assert(!hud_is_collapsed());
    assert(hud_control_rects(0, rects) == 0);
}

static void test_rounded_input_regions(void) {
    reset_fixture();
    assert(!hud_rounded_pixel_inside(0, 0, 240, 44));
    assert(!hud_rounded_pixel_inside(239, 0, 240, 44));
    assert(hud_rounded_pixel_inside(22, 0, 240, 44));
    assert(hud_rounded_pixel_inside(120, 22, 240, 44));

    /* A press in a rounded-off corner is not a drag surface. */
    XEvent press = button_event(ButtonPress, 0, 0, 100, 200);
    hud_handle_event(&press);
    assert(!hud_press_draggable);
    XEvent motion = motion_event(20, 10, 120, 210);
    hud_handle_event(&motion);
    assert(!hud_dragging && hud_event_count == 0);
    XEvent release = button_event(ButtonRelease, 0, 0, 100, 200);
    hud_handle_event(&release);
    assert(blooddrive_hud_poll_event() == 0);

    use_panel_fixture();
    HudRect rects[HUD_PANEL_CONTROL_CAP];
    assert(hud_panel_control_rects(rects) == HUD_PANEL_CONTROL_CAP);
    HudRect home = rects[HUD_PANEL_HOME];
    int radius = hud_panel_control_radius(HUD_PANEL_HOME, home);
    assert(radius > 1);
    assert(!hud_rounded_rect_contains(home, home.x, home.y, radius));
    assert(hud_rounded_rect_contains(home, home.x + radius, home.y, radius));
    press = button_event(ButtonPress, home.x, home.y, 100, 200);
    hud_handle_event(&press);
    assert(hud_panel_pressed == HUD_PANEL_NONE && !hud_press_draggable);
    motion = motion_event(home.x + 20, home.y + 10, 120, 210);
    hud_handle_event(&motion);
    assert(!hud_dragging && hud_event_count == 0);
}

static void test_button_intents_and_payloads(void) {
    reset_fixture();
    click_control(HUD_BUTTON_EXPAND, 111, 222);
    expect_event(HUD_EVENT_EXPAND, 111, 222, "expand");

    click_control(HUD_BUTTON_MIC, 112, 223);
    expect_event(HUD_EVENT_MIC_ON, 112, 223, "mic_on");
    hud_state = 1;
    click_control(HUD_BUTTON_MIC, 113, 224);
    expect_event(HUD_EVENT_MIC_OFF, 113, 224, "mic_off");

    hud_state = 6;
    click_control(HUD_BUTTON_PAUSE, 114, 225);
    expect_event(HUD_EVENT_PAUSE, 114, 225, "pause");
    hud_state = 5;
    click_control(HUD_BUTTON_PAUSE, 115, 226);
    expect_event(HUD_EVENT_RESUME, 115, 226, "resume");

    hud_state = 7;
    click_control(HUD_BUTTON_STOP, 116, 227);
    expect_event(HUD_EVENT_STOP, 116, 227, "stop");
    assert(blooddrive_hud_event_text(NULL, 0) == -1);
}

static void test_release_cancellation_and_drag(void) {
    reset_fixture();
    HudRect rects[4];
    assert(hud_control_rects(0, rects) == 4);
    int expand_x = rects[HUD_BUTTON_EXPAND].x + rects[HUD_BUTTON_EXPAND].width / 2;
    int expand_y = rects[HUD_BUTTON_EXPAND].y + rects[HUD_BUTTON_EXPAND].height / 2;
    XEvent press = button_event(ButtonPress, expand_x, expand_y, 110, 220);
    hud_handle_event(&press);
    XEvent release = button_event(ButtonRelease, 0, 0, 100, 200);
    hud_handle_event(&release);
    assert(blooddrive_hud_poll_event() == 0);

    press = button_event(ButtonPress, expand_x, expand_y, 110, 220);
    hud_handle_event(&press);
    XEvent motion = motion_event(expand_x + 20, expand_y + 10, 130, 230);
    hud_handle_event(&motion);
    assert(hud_dragging);
    assert(hud_x == 120 && hud_y == 210);
    /* A second motion coalesces into the same drag intent. */
    motion = motion_event(expand_x + 25, expand_y + 12, 135, 232);
    hud_handle_event(&motion);
    assert(hud_event_count == 1);
    expect_event(HUD_EVENT_DRAG, 125, 212, "drag");
    release = button_event(ButtonRelease, expand_x + 25, expand_y + 12, 135, 232);
    hud_handle_event(&release);
    assert(blooddrive_hud_poll_event() == 0); /* no expand click after a drag */

    /* Every control and every padding gap can initiate a surface drag. */
    int mic_x = rects[HUD_BUTTON_MIC].x + rects[HUD_BUTTON_MIC].width / 2;
    int mic_y = rects[HUD_BUTTON_MIC].y + rects[HUD_BUTTON_MIC].height / 2;
    press = button_event(ButtonPress, mic_x, mic_y, 150, 220);
    hud_handle_event(&press);
    motion = motion_event(mic_x + 20, mic_y + 10, 170, 230);
    hud_handle_event(&motion);
    assert(hud_dragging);
    assert(hud_event_count == 1);
    expect_event(HUD_EVENT_DRAG, 145, 222, "drag");
    release = button_event(ButtonRelease, mic_x + 20, mic_y + 10, 170, 230);
    hud_handle_event(&release);
    assert(blooddrive_hud_poll_event() == 0); /* no microphone click after drag */

    reset_fixture();
    int gap_x = rects[HUD_BUTTON_EXPAND].x + rects[HUD_BUTTON_EXPAND].width + 1;
    press = button_event(ButtonPress, gap_x, 1, 200, 220);
    hud_handle_event(&press);
    motion = motion_event(gap_x + 20, 11, 220, 230);
    hud_handle_event(&motion);
    assert(hud_dragging);
    assert(hud_event_count == 1);
}

static void test_hide_intent(void) {
    reset_fixture();
    hud_queue_event(HUD_EVENT_HIDE, 100, 200);
    expect_event(HUD_EVENT_HIDE, 100, 200, "hide");
}

static void test_stop_survives_queue_pressure(void) {
    reset_fixture();
    for (int i = 0; i < HUD_EVENT_QUEUE_CAP; i++) {
        hud_queue_event(HUD_EVENT_EXPAND, i, i + 1);
    }
    hud_queue_event(HUD_EVENT_STOP, 999, 999);
    /* Stop must be the very next dispatch even after a full queue. */
    assert(blooddrive_hud_poll_event() == HUD_EVENT_STOP);
    assert(blooddrive_hud_poll_event() == 0);
    assert(blooddrive_hud_event_x() == 999 && blooddrive_hud_event_y() == 999);

    reset_fixture();
    hud_queue_event(HUD_EVENT_STOP, 1000, 1000);
    for (int i = 0; i < HUD_EVENT_QUEUE_CAP - 1; i++) {
        hud_queue_event(HUD_EVENT_EXPAND, i, i + 1);
    }
    hud_queue_event(HUD_EVENT_EXPAND, 1001, 1001); /* dropped, stop retained */
    assert(blooddrive_hud_poll_event() == HUD_EVENT_STOP);
    assert(blooddrive_hud_event_x() == 1000 && blooddrive_hud_event_y() == 1000);
    assert(blooddrive_hud_poll_event() == 0);

    reset_fixture();
    hud_queue_event_payload(HUD_EVENT_PROMPT_SUBMIT, 0, 0, "already queued");
    hud_queue_event(HUD_EVENT_APPROVE, 1, 2);
    hud_queue_event(HUD_EVENT_STOP, 3, 4);
    hud_queue_event(HUD_EVENT_RESUME, 5, 6);
    hud_queue_event(HUD_EVENT_MIC_ON, 7, 8);
    expect_event(HUD_EVENT_STOP, 3, 4, "stop");
    assert(blooddrive_hud_poll_event() == 0);
}

static void use_panel_fixture(void) {
    reset_fixture();
    hud_image_width = 520;
    hud_image_height = 640;
    assert(hud_is_expanded_panel());
    assert(!hud_is_collapsed());
}

static void test_panel_geometry_and_disabled_states(void) {
    use_panel_fixture();
    HudRect rects[HUD_PANEL_CONTROL_CAP];
    assert(hud_panel_control_rects(rects) == HUD_PANEL_CONTROL_CAP);
    assert(rects[HUD_PANEL_HOME].x == 12 && rects[HUD_PANEL_HOME].y == 56);
    assert(rects[HUD_PANEL_HOME].width == 121 && rects[HUD_PANEL_HOME].height == 28);
    assert(rects[HUD_PANEL_DIAGNOSTICS].x == 262);
    assert(rects[HUD_PANEL_PROMPT].y == 358 && rects[HUD_PANEL_PROMPT].height == 104);
    assert(rects[HUD_PANEL_CLOSE].x == 352 && rects[HUD_PANEL_CLOSE].y == 518);
    assert(hud_hit_panel_control_local(2, 2) == HUD_PANEL_NONE);
    assert(hud_hit_panel_control_local(20, 70) == HUD_PANEL_HOME);
    assert(hud_hit_panel_control_local(20, 480) == HUD_PANEL_NONE); /* empty Submit */
    assert(blooddrive_hud_set_panel_prompt(" \t\n") == 0);
    assert(!hud_panel_control_enabled(HUD_PANEL_SUBMIT));
    click_panel_control(HUD_PANEL_SUBMIT, 120, 480);
    assert(blooddrive_hud_poll_event() == 0);
    assert(blooddrive_hud_set_panel_prompt("first\nsecond") == 0);
    assert(hud_hit_panel_control_local(20, 480) == HUD_PANEL_SUBMIT);
    assert(!hud_panel_control_enabled(HUD_PANEL_APPROVE));
    strcpy(hud_prompt, "Delete this file?");
    hud_confirmation_pending = 1;
    assert(hud_panel_control_enabled(HUD_PANEL_APPROVE));
    assert(hud_panel_control_enabled(HUD_PANEL_REJECT));
}

static HudRect expected_panel_rect(int w, int h, int dx, int dy, int dw, int dh) {
    int64_t x1 = ((int64_t)dx * w + 519) / 520;
    int64_t y1 = ((int64_t)dy * h + 639) / 640;
    int64_t x2 = ((int64_t)(dx + dw) * w + 519) / 520;
    int64_t y2 = ((int64_t)(dy + dh) * h + 639) / 640;
    HudRect result = { (int)x1, (int)y1, (int)(x2 - x1), (int)(y2 - y1) };
    if (result.width < 1) result.width = 1;
    if (result.height < 1) result.height = 1;
    return result;
}

static void test_fractional_hidpi_panel_geometry_and_hit_regions(void) {
    static const int sizes[][2] = {
        {260, 320}, {390, 480}, {520, 640}, {650, 800},
        {777, 957}, {780, 960}, {1040, 1280},
    };
    static const int design[HUD_PANEL_CONTROL_CAP][4] = {
        {12,56,121,28}, {137,56,121,28}, {262,56,121,28}, {387,56,121,28},
        {12,88,121,28}, {137,88,121,28}, {262,88,121,28}, {387,88,121,28},
        {12,120,121,28}, {137,120,121,28}, {262,120,121,28},
        {12,358,496,104}, {12,474,156,36}, {182,474,156,36}, {352,474,156,36},
        {12,518,156,36}, {182,518,156,36}, {352,518,156,36},
        {12,292,156,28}, {182,292,156,28}, {352,292,156,28},
    };
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        reset_fixture();
        hud_image_width = sizes[s][0];
        hud_image_height = sizes[s][1];
        assert(hud_is_expanded_panel());
        assert(blooddrive_hud_set_panel_prompt("prompt") == 0);
        HudRect rects[HUD_PANEL_CONTROL_CAP];
        assert(hud_panel_control_rects(rects) == HUD_PANEL_CONTROL_CAP);
        for (int control = 0; control < HUD_PANEL_CONTROL_CAP; control++) {
            HudRect expected = expected_panel_rect(hud_image_width, hud_image_height,
                                                    design[control][0], design[control][1],
                                                    design[control][2], design[control][3]);
            assert(rects[control].x == expected.x && rects[control].y == expected.y);
            assert(rects[control].width == expected.width && rects[control].height == expected.height);
            assert(rects[control].x >= 0 && rects[control].y >= 0);
            assert(rects[control].x + rects[control].width <= hud_image_width);
            assert(rects[control].y + rects[control].height <= hud_image_height);
        }
        /* All ordinary controls and all three quick actions have real hit
         * regions at fractional and hi-DPI sizes. */
        for (int control = 0; control < HUD_PANEL_CONTROL_CAP; control++) {
            if (control == HUD_PANEL_APPROVE || control == HUD_PANEL_REJECT) continue;
            int x = rects[control].x + rects[control].width / 2;
            int y = rects[control].y + rects[control].height / 2;
            assert(hud_hit_panel_control_local(x, y) == control);
        }
        strcpy(hud_prompt, "confirm");
        hud_confirmation_pending = 1;
        for (int control = HUD_PANEL_APPROVE; control <= HUD_PANEL_REJECT; control++) {
            int x = rects[control].x + rects[control].width / 2;
            int y = rects[control].y + rects[control].height / 2;
            assert(hud_hit_panel_control_local(x, y) == control);
        }
        hud_confirmation_pending = 0;
        HudRect home = rects[HUD_PANEL_HOME];
        assert(!hud_point_in_rect(home, home.x + home.width, home.y));
        assert(!hud_rounded_rect_contains(home, home.x, home.y,
                                          hud_panel_control_radius(HUD_PANEL_HOME, home)));
        assert(!hud_panel_input_contains(home.x, home.y));
        HudRect title = hud_panel_rect(0, 0, 520, 48);
        assert(hud_panel_input_contains(title.x, title.y));
        HudRect bottom = hud_panel_rect(0, 572, 520, 68);
        assert(bottom.x == 0 && bottom.width == hud_image_width);
        assert(bottom.y + bottom.height <= hud_image_height);
    }

    /* A concrete 1.5x case catches accidental floor-based rectangle math. */
    reset_fixture();
    hud_image_width = 780;
    hud_image_height = 960;
    HudRect rects[HUD_PANEL_CONTROL_CAP];
    assert(hud_panel_control_rects(rects) == HUD_PANEL_CONTROL_CAP);
    assert(rects[HUD_PANEL_HOME].x == 18 && rects[HUD_PANEL_HOME].y == 84);
    assert(rects[HUD_PANEL_HOME].width == 182 && rects[HUD_PANEL_HOME].height == 42);
}

static void test_panel_intents_and_multiline_payload(void) {
    use_panel_fixture();
    click_panel_control(HUD_PANEL_TASK, 111, 222);
    expect_event(HUD_EVENT_TAB, 111, 222, "Task");

    char prompt[650];
    memset(prompt, 'x', 600);
    prompt[600] = '\n';
    strcpy(prompt + 601, "second line");
    assert(blooddrive_hud_set_panel_prompt(prompt) == 0);
    click_panel_control(HUD_PANEL_SUBMIT, 112, 223);
    expect_event(HUD_EVENT_PROMPT_SUBMIT, 112, 223, prompt);

    strcpy(hud_prompt, "Delete this file?");
    hud_confirmation_pending = 1;
    click_panel_control(HUD_PANEL_APPROVE, 113, 224);
    expect_event(HUD_EVENT_APPROVE, 113, 224, "approve");
    click_panel_control(HUD_PANEL_REJECT, 114, 225);
    expect_event(HUD_EVENT_REJECT, 114, 225, "reject");
    hud_panel_focus = HUD_PANEL_APPROVE;
    hud_handle_panel_key_sym(XK_Return, 0, NULL, 0);
    expect_event(HUD_EVENT_APPROVE, hud_x, hud_y, "approve");
    hud_panel_focus = HUD_PANEL_REJECT;
    hud_handle_panel_key_sym(XK_Return, 0, NULL, 0);
    expect_event(HUD_EVENT_REJECT, hud_x, hud_y, "reject");

    hud_state = 6;
    click_panel_control(HUD_PANEL_PAUSE, 115, 226);
    expect_event(HUD_EVENT_PAUSE, 115, 226, "pause");
    hud_state = 5;
    click_panel_control(HUD_PANEL_PAUSE, 116, 227);
    expect_event(HUD_EVENT_RESUME, 116, 227, "resume");
    click_panel_control(HUD_PANEL_STOP, 117, 228);
    expect_event(HUD_EVENT_STOP, 117, 228, "stop");
    click_panel_control(HUD_PANEL_CLOSE, 118, 229);
    expect_event(HUD_EVENT_PANEL_CLOSE, 118, 229, "panel_close");
}

static void test_every_panel_tab_intent(void) {
    use_panel_fixture();
    for (int tab = 0; tab < HUD_PANEL_TAB_COUNT; tab++) {
        int root_x = 300 + tab;
        int root_y = 400 + tab;
        click_panel_control(tab, root_x, root_y);
        expect_event(HUD_EVENT_TAB, root_x, root_y, hud_panel_tab_names[tab]);
    }
    assert(blooddrive_hud_set_panel_tab("not a tab") == 0);
    assert(strcmp(hud_panel_tab, "not a tab") == 0);
    assert(!hud_panel_control_enabled(HUD_PANEL_RECORD_START));
}

static int64_t set_confirmation_headless(const char *prompt) {
    /* The native setter redraws only when a GC exists; a sentinel display lets
     * this headless test exercise confirmation state without an X server. */
    hud_display = (Display *)1;
    hud_window = 1;
    int64_t result = blooddrive_hud_set_confirmation(prompt);
    hud_display = NULL;
    hud_window = 0;
    return result;
}

static void test_confirmation_display_clear_and_decision_cancellation(void) {
    use_panel_fixture();
    assert(set_confirmation_headless("Delete this file?") == 0);
    assert(hud_confirmation_pending == 1);
    assert(strcmp(hud_prompt, "Delete this file?") == 0);
    assert(hud_panel_control_enabled(HUD_PANEL_APPROVE));
    assert(hud_panel_control_enabled(HUD_PANEL_REJECT));

    /* A pressed decision is cancelled by every confirmation update, including
     * clearing it.  The subsequent release must not emit a stale intent. */
    HudRect rects[HUD_PANEL_CONTROL_CAP];
    assert(hud_panel_control_rects(rects) == HUD_PANEL_CONTROL_CAP);
    HudRect approve = rects[HUD_PANEL_APPROVE];
    int ax = approve.x + approve.width / 2;
    int ay = approve.y + approve.height / 2;
    XEvent press = button_event(ButtonPress, ax, ay, 500, 600);
    hud_handle_event(&press);
    assert(hud_panel_pressed == HUD_PANEL_APPROVE);
    assert(set_confirmation_headless(NULL) == 0);
    assert(hud_confirmation_pending == 0 && hud_prompt[0] == '\0');
    assert(hud_panel_pressed == HUD_PANEL_NONE);
    assert(hud_panel_focus == HUD_PANEL_NONE);
    XEvent release = button_event(ButtonRelease, ax, ay, 500, 600);
    hud_handle_event(&release);
    assert(blooddrive_hud_poll_event() == 0);

    /* Focused keyboard decisions are cancelled as well as pointer presses. */
    for (int decision = HUD_PANEL_APPROVE; decision <= HUD_PANEL_REJECT; decision++) {
        assert(set_confirmation_headless("Keep this?") == 0);
        hud_panel_focus = decision;
        hud_panel_pressed = HUD_PANEL_NONE;
        assert(set_confirmation_headless(decision == HUD_PANEL_APPROVE ? "" : NULL) == 0);
        assert(hud_panel_focus == HUD_PANEL_NONE);
        assert(hud_panel_pressed == HUD_PANEL_NONE);
        hud_panel_activate_keyboard();
        assert(blooddrive_hud_poll_event() == 0);
    }
    assert(set_confirmation_headless(" \t\n") == 0);
    assert(hud_confirmation_pending == 0);
    assert(blooddrive_hud_poll_event() == 0);

    /* Clearing also disables both decisions and leaves no queued event. */
    click_panel_control(HUD_PANEL_APPROVE, 510, 610);
    click_panel_control(HUD_PANEL_REJECT, 511, 611);
    assert(blooddrive_hud_poll_event() == 0);
}

static void test_panel_recording_controls(void) {
    use_panel_fixture();
    assert(hud_panel_control_enabled(HUD_PANEL_RECORD_START));
    assert(blooddrive_hud_set_panel_tab("Automation") == 0);
    HudRect rects[HUD_PANEL_CONTROL_CAP];
    assert(hud_panel_control_rects(rects) == HUD_PANEL_CONTROL_CAP);
    assert(hud_panel_control_enabled(HUD_PANEL_RECORD_START));
    assert(hud_panel_control_enabled(HUD_PANEL_RECORD_STOP));
    assert(hud_panel_control_enabled(HUD_PANEL_RECORD_STATUS));
    click_panel_control(HUD_PANEL_RECORD_START, 120, 230);
    expect_event(HUD_EVENT_PROMPT_SUBMIT, 120, 230, "record start");
    click_panel_control(HUD_PANEL_RECORD_STOP, 121, 231);
    expect_event(HUD_EVENT_PROMPT_SUBMIT, 121, 231, "record stop");
    click_panel_control(HUD_PANEL_RECORD_STATUS, 122, 232);
    expect_event(HUD_EVENT_PROMPT_SUBMIT, 122, 232, "record status");
    hud_confirmation_pending = 1;
    strcpy(hud_prompt, "Delete this file?");
    assert(!hud_panel_control_enabled(HUD_PANEL_RECORD_START));
    assert(blooddrive_hud_set_panel_tab("Home") == 0);
    assert(!hud_panel_control_enabled(HUD_PANEL_RECORD_STOP));
    click_panel_control(HUD_PANEL_RECORD_STOP, 121, 231);
    assert(blooddrive_hud_poll_event() == 0);
}

static void test_panel_context_quick_actions(void) {
    use_panel_fixture();
    const char *tabs[HUD_PANEL_TAB_COUNT] = {
        "Home", "Task", "Models", "Voice", "Desktop", "Automation",
        "Connections", "Memory", "History", "Settings", "Diagnostics",
    };
    const int controls[3] = {
        HUD_PANEL_RECORD_START, HUD_PANEL_RECORD_STOP, HUD_PANEL_RECORD_STATUS,
    };
    for (int tab = 0; tab < HUD_PANEL_TAB_COUNT; tab++) {
        assert(blooddrive_hud_set_panel_tab(tabs[tab]) == 0);
        assert(blooddrive_hud_set_panel_prompt("") == 0);
        for (int slot = 0; slot < 3; slot++) {
            assert(hud_panel_control_enabled(controls[slot]));
            assert(hud_quick_labels[tab][slot][0] != '\0');
            click_panel_control(controls[slot], 120 + slot, 230 + slot);
            expect_event(HUD_EVENT_PROMPT_SUBMIT, 120 + slot, 230 + slot,
                         hud_quick_commands[tab][slot]);
        }
    }

    assert(blooddrive_hud_set_panel_tab("Memory") == 0);
    assert(blooddrive_hud_set_panel_prompt("remember this") == 0);
    click_panel_control(HUD_PANEL_RECORD_START, 120, 230);
    expect_event(HUD_EVENT_PROMPT_SUBMIT, 120, 230, "memory add remember this");
    click_panel_control(HUD_PANEL_RECORD_STOP, 121, 231);
    expect_event(HUD_EVENT_PROMPT_SUBMIT, 121, 231, "memory search remember this");
    click_panel_control(HUD_PANEL_RECORD_STATUS, 122, 232);
    expect_event(HUD_EVENT_PROMPT_SUBMIT, 122, 232, "memory edit last remember this");

    assert(blooddrive_hud_set_panel_tab("Models") == 0);
    click_panel_control(HUD_PANEL_RECORD_STATUS, 122, 232);
    expect_event(HUD_EVENT_PROMPT_SUBMIT, 122, 232, "model use remember this");
    assert(blooddrive_hud_set_panel_tab("Desktop") == 0);
    click_panel_control(HUD_PANEL_RECORD_STATUS, 122, 232);
    expect_event(HUD_EVENT_PROMPT_SUBMIT, 122, 232, "capture region remember this");

    strcpy(hud_prompt, "Delete this file?");
    hud_confirmation_pending = 1;
    assert(!hud_panel_control_enabled(HUD_PANEL_RECORD_START));
}

static void test_panel_keyboard_editing_and_navigation(void) {
    use_panel_fixture();
    click_panel_control(HUD_PANEL_PROMPT, 120, 230);
    assert(hud_prompt_editing);
    hud_handle_panel_key_sym(XK_Return, 0, "\r", 1);
    hud_handle_panel_key_sym(XK_b, 0, "b", 1);
    assert(strcmp(hud_panel_prompt, "\nb") == 0);
    hud_handle_panel_key_sym(XK_Return, ControlMask, "\r", 1);
    expect_event(HUD_EVENT_PROMPT_SUBMIT, hud_x, hud_y, "\nb");

    hud_handle_panel_key_sym(XK_Escape, 0, NULL, 0);
    assert(!hud_prompt_editing);
    assert(blooddrive_hud_poll_event() == 0);
    hud_handle_panel_key_sym(XK_Escape, 0, NULL, 0);
    expect_event(HUD_EVENT_PANEL_CLOSE, hud_x, hud_y, "panel_close");

    use_panel_fixture();
    assert(blooddrive_hud_set_panel_prompt("x") == 0);
    click_panel_control(HUD_PANEL_PROMPT, 121, 231);
    hud_handle_panel_key_sym(XK_Tab, 0, NULL, 0);
    assert(hud_panel_focus == HUD_PANEL_SUBMIT);
    hud_handle_panel_key_sym(XK_Tab, ShiftMask, NULL, 0);
    assert(hud_panel_focus == HUD_PANEL_PROMPT);
}

static void test_global_emergency_shortcut(void) {
    reset_fixture();
    hud_stop_keycode = 53;
    XEvent event;
    memset(&event, 0, sizeof(event));
    event.type = KeyPress;
    event.xkey.keycode = 53;
    event.xkey.state = ControlMask | Mod1Mask;
    event.xkey.x_root = 300;
    event.xkey.y_root = 400;
    hud_handle_event(&event);
    expect_event(HUD_EVENT_STOP, 300, 400, "stop");
    event.xkey.state = ControlMask;
    hud_handle_event(&event);
    assert(blooddrive_hud_poll_event() == 0);
    event.xkey.state = Mod1Mask;
    hud_handle_event(&event);
    assert(blooddrive_hud_poll_event() == 0);
    event.xkey.state = ControlMask | Mod1Mask | LockMask | Mod2Mask;
    hud_handle_event(&event);
    expect_event(HUD_EVENT_STOP, 300, 400, "stop");
    hud_ungrab_emergency_stop();
    assert(hud_stop_keycode == 0);
}

static void test_synthetic_release_cannot_approve(void) {
    use_panel_fixture();
    strcpy(hud_prompt, "Confirm test");
    hud_confirmation_pending = 1;
    HudRect rects[HUD_PANEL_CONTROL_CAP];
    assert(hud_panel_control_rects(rects) == HUD_PANEL_CONTROL_CAP);
    HudRect r = rects[HUD_PANEL_APPROVE];
    int x = r.x + r.width/2, y = r.y + r.height/2;
    XEvent press = button_event(ButtonPress, x, y, 111, 222);
    XEvent release = button_event(ButtonRelease, x, y, 111, 222);
    hud_handle_event(&press);
    release.xbutton.send_event = True;
    hud_handle_event(&release);
    assert(blooddrive_hud_poll_event() == 0);
    release.xbutton.send_event = False;
    hud_handle_event(&release);
    assert(blooddrive_hud_poll_event() == 0);
}

/* Deterministic X11 capture-probe fixture.  The production probe uses the
 * private HudCaptureOps seam; these fakes model root pixels and map state and
 * never open an X display. */
typedef struct {
    int mapped;
    int x;
    int y;
    int width;
    int height;
} FakeHudSurface;

static int fake_display_token;
static int fake_pill_image_token;
static int fake_canvas_image_token;
static FakeHudSurface fake_surfaces[2];
static int fake_include_mask;
static int fake_backend_unavailable_flag;
static int fake_root_none;
static int fake_fail_attributes_window;
static int fake_fail_get_call;
static int fake_fail_sync_call;
static int fake_get_call_count;
static int fake_sync_call_count;
static int fake_unmap_count;
static int fake_map_count;
static int fake_handler_sets;
static XErrorHandler fake_handler;
static char fake_sequence[256];
static size_t fake_sequence_length;
static int fake_last_root_x;
static int fake_last_root_y;
static unsigned int fake_last_root_width;
static unsigned int fake_last_root_height;

static void fake_mark(char mark) {
    if (fake_sequence_length + 1 < sizeof(fake_sequence)) {
        fake_sequence[fake_sequence_length++] = mark;
        fake_sequence[fake_sequence_length] = '\0';
    }
}

static FakeHudSurface *fake_surface(Window window) {
    if (window == 101) return &fake_surfaces[0];
    if (window == 202) return &fake_surfaces[1];
    return NULL;
}

static int fake_get_attributes(Display *display, Window window, XWindowAttributes *attributes) {
    (void)display;
    FakeHudSurface *surface = fake_surface(window);
    if (surface == NULL) return 0;
    fake_mark('a');
    if (window == (Window)fake_fail_attributes_window) return 0;
    attributes->map_state = surface->mapped ? IsViewable : IsUnmapped;
    attributes->x = surface->x;
    attributes->y = surface->y;
    attributes->width = surface->width;
    attributes->height = surface->height;
    return 1;
}

static XImage *fake_root_image(unsigned int width, unsigned int height, int root_x, int root_y) {
    XImage *image = (XImage *)calloc(1, sizeof(*image));
    if (image == NULL) return NULL;
    image->width = (int)width;
    image->height = (int)height;
    image->data = (char *)calloc((size_t)width * (size_t)height, sizeof(unsigned long));
    if (image->data == NULL) {
        free(image);
        return NULL;
    }
    for (unsigned int y = 0; y < height; y++) {
        for (unsigned int x = 0; x < width; x++) {
            int gx = root_x + (int)x;
            int gy = root_y + (int)y;
            unsigned long pixel = 0;
            for (int surface = 0; surface < 2; surface++) {
                FakeHudSurface *s = &fake_surfaces[surface];
                if ((fake_include_mask & (1 << surface)) && s->mapped &&
                    gx >= s->x && gy >= s->y &&
                    gx < s->x + s->width && gy < s->y + s->height) {
                    pixel = (unsigned long)(surface + 1);
                }
            }
            ((unsigned long *)image->data)[(size_t)y * width + x] = pixel;
        }
    }
    return image;
}

static XImage *fake_get_root_image(Display *display, Window root, int x, int y,
                                   unsigned int width, unsigned int height) {
    (void)display;
    (void)root;
    fake_get_call_count++;
    fake_mark(fake_get_call_count == 1 ? 'V' : 'H');
    fake_last_root_x = x;
    fake_last_root_y = y;
    fake_last_root_width = width;
    fake_last_root_height = height;
    if (fake_fail_get_call == fake_get_call_count) {
        hud_probe_error = 1;
        return NULL;
    }
    return fake_root_image(width, height, x, y);
}

static Window fake_get_root(Display *display) {
    (void)display;
    return fake_root_none ? None : 1;
}

static int fake_sync(Display *display) {
    (void)display;
    fake_sync_call_count++;
    if (fake_fail_sync_call == fake_sync_call_count) {
        hud_probe_error = 1;
        return 0;
    }
    return 1;
}

static int fake_unmap_window(Display *display, Window window) {
    (void)display;
    FakeHudSurface *surface = fake_surface(window);
    if (surface == NULL) return 0;
    fake_mark(window == 101 ? 'u' : 'n');
    surface->mapped = 0;
    fake_unmap_count++;
    return 1;
}

static int fake_map_window(Display *display, Window window) {
    (void)display;
    FakeHudSurface *surface = fake_surface(window);
    if (surface == NULL) return 0;
    fake_mark(window == 101 ? 'U' : 'N');
    surface->mapped = 1;
    fake_map_count++;
    return 1;
}

static XErrorHandler fake_set_error_handler(XErrorHandler handler) {
    XErrorHandler previous = fake_handler;
    fake_handler = handler;
    fake_handler_sets++;
    return previous;
}

static unsigned long fake_get_pixel(XImage *image, int x, int y) {
    assert(x >= 0 && y >= 0 && x < image->width && y < image->height);
    return ((unsigned long *)image->data)[(size_t)y * (size_t)image->width + (size_t)x];
}

static int fake_destroy_image(XImage *image) {
    free(image->data);
    free(image);
    return 1;
}

static int fake_backend_unavailable(Display *display) {
    (void)display;
    return fake_backend_unavailable_flag;
}

static void fake_reset(void) {
    memset(fake_surfaces, 0, sizeof(fake_surfaces));
    fake_surfaces[0] = (FakeHudSurface){ 1, 10, 20, 16, 8 };
    fake_surfaces[1] = (FakeHudSurface){ 1, 40, 30, 12, 10 };
    fake_include_mask = 0;
    fake_backend_unavailable_flag = 0;
    fake_root_none = 0;
    fake_fail_attributes_window = 0;
    fake_fail_get_call = 0;
    fake_fail_sync_call = 0;
    fake_get_call_count = 0;
    fake_sync_call_count = 0;
    fake_unmap_count = 0;
    fake_map_count = 0;
    fake_handler_sets = 0;
    fake_handler = NULL;
    fake_sequence_length = 0;
    fake_sequence[0] = '\0';
    fake_last_root_x = fake_last_root_y = 0;
    fake_last_root_width = fake_last_root_height = 0;
}

static void use_capture_fixture(void) {
    reset_fixture();
    hud_display = (Display *)&fake_display_token;
    hud_window = 101;
    hud_canvas_window = 202;
    hud_image = (XImage *)&fake_pill_image_token;
    hud_canvas_image = (XImage *)&fake_canvas_image_token;
    hud_image_width = 16;
    hud_image_height = 8;
    hud_canvas_width = 12;
    hud_canvas_height = 10;
    hud_x = 10;
    hud_y = 20;
    hud_canvas_x = 40;
    hud_canvas_y = 30;
    hud_opacity = 1.0;
    hud_canvas_opacity = 1.0;
    fake_reset();
    HudCaptureOps fake_ops = {
        .get_attributes = fake_get_attributes,
        .get_root_image = fake_get_root_image,
        .get_root = fake_get_root,
        .sync = fake_sync,
        .unmap_window = fake_unmap_window,
        .map_window = fake_map_window,
        .set_error_handler = fake_set_error_handler,
        .get_pixel = fake_get_pixel,
        .destroy_image = fake_destroy_image,
        .backend_unavailable = fake_backend_unavailable,
    };
    hud_capture_ops = fake_ops;
}

static void assert_capture_restored(void) {
    assert(fake_unmap_count == 2 && fake_map_count == 2);
    assert(fake_surfaces[0].mapped && fake_surfaces[1].mapped);
    assert(fake_handler_sets == 2 && fake_handler == NULL);
    assert(strstr(fake_sequence, "VunHUN") != NULL);
}

static void test_rgba_opacity_tracking(void) {
    uint8_t opaque[8] = { 1, 2, 3, 255, 4, 5, 6, 255 };
    uint8_t translucent[8] = { 1, 2, 3, 255, 4, 5, 6, 254 };
    uint8_t transparent[4] = { 1, 2, 3, 0 };
    assert(hud_rgba_frame_is_opaque(opaque, sizeof(opaque)));
    assert(!hud_rgba_frame_is_opaque(translucent, sizeof(translucent)));
    assert(!hud_rgba_frame_is_opaque(transparent, sizeof(transparent)));
    assert(!hud_rgba_frame_is_opaque(NULL, 4));
    assert(!hud_rgba_frame_is_opaque(opaque, 3));
    assert(!hud_rgba_frame_is_opaque(opaque, 5));
}

static void test_annotation_sharing_fail_closed(void) {
    reset_fixture();
    assert(blooddrive_hud_set_annotations_shared(1) == 0);
    assert(blooddrive_hud_annotations_shared() == 1);
    hud_canvas_opaque_frame = 0;
    assert(blooddrive_hud_set_annotations_shared(1) == 0);
    assert(blooddrive_hud_annotations_shared() == 0);
    hud_canvas_opaque_frame = 1;
    hud_canvas_opacity = 0.85;
    assert(blooddrive_hud_set_annotations_shared(1) == 0);
    assert(blooddrive_hud_annotations_shared() == 0);
}

static void test_capture_probe_excludes_and_includes_both_surfaces(void) {
    use_capture_fixture();
    assert(blooddrive_hud_capture_exclusion() == 1);
    assert_capture_restored();
    assert(fake_last_root_x == 10 && fake_last_root_y == 20);
    assert(fake_last_root_width == 42 && fake_last_root_height == 20);

    use_capture_fixture();
    fake_include_mask = 1; /* pill included, canvas excluded */
    assert(blooddrive_hud_capture_exclusion() == 0);
    assert_capture_restored();

    use_capture_fixture();
    fake_include_mask = 2; /* canvas included, pill excluded */
    assert(blooddrive_hud_capture_exclusion() == 0);
    assert_capture_restored();

    use_capture_fixture();
    fake_include_mask = 3;
    assert(blooddrive_hud_capture_exclusion() == 0);
    assert_capture_restored();
}

static void test_capture_probe_fails_closed_for_state_and_backend(void) {
    use_capture_fixture();
    hud_opaque_frame = 0;
    assert(blooddrive_hud_capture_exclusion() == -1);
    assert(fake_get_call_count == 0);

    use_capture_fixture();
    hud_canvas_opaque_frame = 0;
    assert(blooddrive_hud_capture_exclusion() == -1);
    assert(fake_get_call_count == 0);

    use_capture_fixture();
    hud_opacity = 0.85;
    assert(blooddrive_hud_capture_exclusion() == -1);
    assert(fake_get_call_count == 0);

    use_capture_fixture();
    hud_canvas_opacity = 0.85;
    assert(blooddrive_hud_capture_exclusion() == -1);
    assert(fake_get_call_count == 0);

    use_capture_fixture();
    fake_backend_unavailable_flag = 1; /* Wayland or XWayland helper result */
    assert(blooddrive_hud_capture_exclusion() == -1);
    assert(fake_get_call_count == 0 && fake_unmap_count == 0);
    assert(fake_handler_sets == 2 && fake_handler == NULL);

    use_capture_fixture();
    hud_canvas_image = NULL;
    assert(blooddrive_hud_capture_exclusion() == -1);
    use_capture_fixture();
    hud_canvas_window = 0;
    assert(blooddrive_hud_capture_exclusion() == -1);
    use_capture_fixture();
    fake_surfaces[1].mapped = 0;
    assert(blooddrive_hud_capture_exclusion() == -1);
    assert(fake_get_call_count == 0);
}

static void test_capture_probe_partial_errors_restore_both(void) {
    use_capture_fixture();
    fake_fail_get_call = 1; /* visible root capture failed before unmapping */
    assert(blooddrive_hud_capture_exclusion() == -1);
    assert(fake_unmap_count == 0 && fake_map_count == 0);
    assert(fake_handler_sets == 2 && fake_handler == NULL);

    use_capture_fixture();
    fake_fail_get_call = 2; /* hidden root capture failed after both unmapped */
    assert(blooddrive_hud_capture_exclusion() == -1);
    assert_capture_restored();

    use_capture_fixture();
    fake_fail_sync_call = 4; /* asynchronous error after the hidden capture */
    assert(blooddrive_hud_capture_exclusion() == -1);
    assert_capture_restored();

    use_capture_fixture();
    fake_fail_attributes_window = 202; /* one required surface attribute failed */
    assert(blooddrive_hud_capture_exclusion() == -1);
    assert(fake_get_call_count == 0 && fake_unmap_count == 0);
    assert(fake_handler_sets == 2 && fake_handler == NULL);

    use_capture_fixture();
    fake_root_none = 1;
    assert(blooddrive_hud_capture_exclusion() == -1);
    assert(fake_get_call_count == 0 && fake_unmap_count == 0);
    assert(fake_handler_sets == 2 && fake_handler == NULL);

    use_capture_fixture();
    hud_capture_ops.sync = NULL; /* unavailable helper must not crash or probe */
    assert(blooddrive_hud_capture_exclusion() == -1);
    assert(fake_get_call_count == 0 && fake_handler_sets == 0);
}

int main(void) {
    production_capture_ops = hud_capture_ops;
    test_synthetic_release_cannot_approve();
    test_global_emergency_shortcut();
    test_geometry_and_click_through_gaps();
    test_rounded_input_regions();
    test_button_intents_and_payloads();
    test_release_cancellation_and_drag();
    test_hide_intent();
    test_stop_survives_queue_pressure();
    test_panel_geometry_and_disabled_states();
    test_fractional_hidpi_panel_geometry_and_hit_regions();
    test_every_panel_tab_intent();
    test_confirmation_display_clear_and_decision_cancellation();
    test_panel_intents_and_multiline_payload();
    test_panel_recording_controls();
    test_panel_context_quick_actions();
    test_panel_keyboard_editing_and_navigation();
    test_rgba_opacity_tracking();
    test_annotation_sharing_fail_closed();
    test_capture_probe_excludes_and_includes_both_surfaces();
    test_capture_probe_fails_closed_for_state_and_backend();
    test_capture_probe_partial_errors_restore_both();
    puts("hud_native_tests: all native HUD event and capture-probe tests passed");
    return 0;
}
