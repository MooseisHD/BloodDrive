// Hud-only native event tests. Include the shim directly so synthetic XEvent
// delivery can exercise the static state machine without requiring an X server.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "blooddrive_hud.c"

static void reset_fixture(void) {
    hud_display = NULL;
    hud_window = 0;
    hud_image = NULL;
    hud_image_width = 240;
    hud_image_height = 44;
    hud_state = 0;
    hud_stop_keycode = 0;
    hud_x = 100;
    hud_y = 200;
    hud_confirmation_pending = 0;
    hud_panel_tab[0] = '\0';
    strcpy(hud_panel_tab, "Home");
    hud_panel_prompt[0] = '\0';
    hud_prompt_editing = 0;
    hud_saved_focus_valid = 0;
    hud_event_head = 0;
    hud_event_count = 0;
    memset(&hud_current_event, 0, sizeof(hud_current_event));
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
    assert(blooddrive_hud_set_panel_prompt("first\nsecond") == 0);
    assert(hud_hit_panel_control_local(20, 480) == HUD_PANEL_SUBMIT);
    assert(!hud_panel_control_enabled(HUD_PANEL_APPROVE));
    strcpy(hud_prompt, "Delete this file?");
    hud_confirmation_pending = 1;
    assert(hud_panel_control_enabled(HUD_PANEL_APPROVE));
    assert(hud_panel_control_enabled(HUD_PANEL_REJECT));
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

int main(void) {
    test_synthetic_release_cannot_approve();
    test_global_emergency_shortcut();
    test_geometry_and_click_through_gaps();
    test_button_intents_and_payloads();
    test_release_cancellation_and_drag();
    test_hide_intent();
    test_stop_survives_queue_pressure();
    test_panel_geometry_and_disabled_states();
    test_panel_intents_and_multiline_payload();
    test_panel_recording_controls();
    test_panel_context_quick_actions();
    test_panel_keyboard_editing_and_navigation();
    puts("hud_native_tests: all native HUD event tests passed");
    return 0;
}
