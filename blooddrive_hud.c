// blooddrive_hud.c — X11/XWayland presentation for the retained Blood HUD.
//
// The collapsed pill remains an override-redirect X11 window with a rounded
// bounding shape and an input shape containing only its controls. GNOME
// Wayland reaches it through XWayland; this file deliberately does not claim
// native wl_surface presentation. A second, fully click-through window carries
// the Guide annotation canvas. Native chrome updates the real window when
// Blood asks for lifecycle/model/task/confirmation changes; the pure RGBA
// renderer in overlay.blood remains the reference for layout and geometry.
// Button releases and expand-button drags are queued as intent events only.
// Polling never invokes a backend and never claims that an intent succeeded.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/shape.h>
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <dlfcn.h>

#define HUD_TEXT_CAP 256
#define HUD_PROMPT_CAP 1024
#define HUD_MAX_FRAME_BYTES 268435456u
#define HUD_PANEL_BASE_WIDTH 520
#define HUD_PANEL_BASE_HEIGHT 640
#define HUD_PANEL_TAB_COUNT 11
#define HUD_PANEL_CONTROL_CAP 21

/* Stable native intent ABI. Zero means that no event is queued; -1 requests
 * the controller to close its HUD polling loop. */
#define HUD_EVENT_HIDE        -1
#define HUD_EVENT_EXPAND       1
#define HUD_EVENT_MIC_ON       2
#define HUD_EVENT_MIC_OFF      3
#define HUD_EVENT_PAUSE        4
#define HUD_EVENT_RESUME       5
#define HUD_EVENT_STOP         6
#define HUD_EVENT_DRAG         7
#define HUD_EVENT_PANEL_CLOSE  8
#define HUD_EVENT_TAB          9
#define HUD_EVENT_PROMPT_SUBMIT 10
#define HUD_EVENT_APPROVE      11
#define HUD_EVENT_REJECT       12
#define HUD_EVENT_QUEUE_CAP    64
/* Tab names and complete multiline prompts travel in the existing text slot. */
#define HUD_EVENT_TEXT_CAP     1024

static Display *hud_display = NULL;
static Window hud_window = 0;
static Window hud_canvas_window = 0;
static GC hud_gc = NULL;
static GC hud_canvas_gc = NULL;
static XFontStruct *hud_font = NULL;
static int hud_xft_ready = 0;
static int hud_xft_attempted = 0;
static void *hud_xft_library = NULL;
static void *hud_xft_font = NULL;
static void *hud_xft_small_font = NULL;
static void *hud_xft_draw_font = NULL;
static void *hud_xft_draw = NULL;
static uint64_t hud_xft_color[4] = {0};
static XImage *hud_image = NULL;
static int hud_cleanup_registered = 0;
static int hud_image_width = 0;
static int hud_image_height = 0;
static int hud_x = 0;
static int hud_y = 0;
static int hud_opaque_frame = 1;
static double hud_opacity = 0.82;
static KeyCode hud_stop_keycode = 0;
static void hud_ungrab_emergency_stop(void);

typedef struct {
    int x;
    int y;
    int width;
    int height;
} HudRect;

enum HudNativeButton {
    HUD_BUTTON_NONE = -1,
    HUD_BUTTON_EXPAND = 0,
    HUD_BUTTON_MIC = 1,
    HUD_BUTTON_PAUSE = 2,
    HUD_BUTTON_STOP = 3,
};

/* The first eleven controls are tabs in display order. Keeping the remaining
 * controls contiguous makes keyboard navigation and ShapeInput construction
 * straightforward without changing the collapsed button ABI. */
enum HudPanelControl {
    HUD_PANEL_NONE = -1,
    HUD_PANEL_HOME = 0,
    HUD_PANEL_TASK = 1,
    HUD_PANEL_MODELS = 2,
    HUD_PANEL_VOICE = 3,
    HUD_PANEL_DESKTOP = 4,
    HUD_PANEL_AUTOMATION = 5,
    HUD_PANEL_CONNECTIONS = 6,
    HUD_PANEL_MEMORY = 7,
    HUD_PANEL_HISTORY = 8,
    HUD_PANEL_SETTINGS = 9,
    HUD_PANEL_DIAGNOSTICS = 10,
    HUD_PANEL_PROMPT = 11,
    HUD_PANEL_SUBMIT = 12,
    HUD_PANEL_APPROVE = 13,
    HUD_PANEL_REJECT = 14,
    HUD_PANEL_PAUSE = 15,
    HUD_PANEL_STOP = 16,
    HUD_PANEL_CLOSE = 17,
    HUD_PANEL_RECORD_START = 18,
    HUD_PANEL_RECORD_STOP = 19,
    HUD_PANEL_RECORD_STATUS = 20,
};

typedef struct {
    int32_t code;
    int32_t x;
    int32_t y;
    char text[HUD_EVENT_TEXT_CAP];
} HudQueuedEvent;

static HudQueuedEvent hud_event_queue[HUD_EVENT_QUEUE_CAP];
static size_t hud_event_head = 0;
static size_t hud_event_count = 0;
static HudQueuedEvent hud_current_event;
static int hud_pressed_button = HUD_BUTTON_NONE;
static int hud_hover_button = HUD_BUTTON_NONE;
static int hud_dragging = 0;
static int hud_press_draggable = 0;
static int hud_press_root_x = 0;
static int hud_press_root_y = 0;
static int hud_press_window_x = 0;
static int hud_press_window_y = 0;
static int hud_panel_pressed = HUD_PANEL_NONE;
static int hud_panel_hover = HUD_PANEL_NONE;
static int hud_panel_focus = HUD_PANEL_NONE;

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
static char hud_panel_tab[HUD_TEXT_CAP] = "Home";
static char hud_panel_prompt[HUD_PROMPT_CAP] = "";
static int hud_prompt_editing = 0;
static Window hud_saved_focus = None;
static int hud_saved_focus_revert = RevertToParent;
static int hud_saved_focus_valid = 0;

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

static int hud_max_int(int a, int b) {
    return a > b ? a : b;
}

/* Only the collapsed pill is interactive. Panels and metadata surfaces stay
 * click-through, and the Guide canvas never uses this geometry. */
static int hud_dimensions_are_collapsed(int w, int h) {
    return w >= 140 && h >= 28 && w >= h * 7 / 2;
}

static int hud_is_collapsed(void) {
    return hud_dimensions_are_collapsed(hud_image_width, hud_image_height);
}

/* Panel geometry is the 520x640 design scaled by the recorder. The aspect
 * test also recognizes fractional/hi-DPI sizes while excluding the old wide
 * metadata surface. */
static int hud_dimensions_are_expanded_panel(int w, int h) {
    if (hud_dimensions_are_collapsed(w, h)) return 0;
    return w >= 100 && h >= 200 &&
           w * 5 >= h * 4 && w * 5 <= h * 6;
}

static int hud_is_expanded_panel(void) {
    return hud_dimensions_are_expanded_panel(hud_image_width, hud_image_height);
}

/* Keep this geometry in sync with hud_control_rects in overlay.blood. The
 * returned rectangles are window-local and ordered expand, mic, pause/resume,
 * stop. Stop is always present, including in Stopped and Paused states. */
static int hud_control_rects(uint32_t state, HudRect out[4]) {
    (void)state;
    if (!hud_is_collapsed()) return 0;
    int w = hud_image_width;
    int h = hud_image_height;
    int pad = hud_max_int(3, h / 11);
    if (pad > h / 4) pad = h / 4;
    int button_h = h - pad * 2;
    if (button_h <= 0) return 0;
    int gap = hud_max_int(3, w / 60);
    if (gap > pad) gap = pad;
    int expand_w = hud_max_int(30, w * 15 / 100);
    int mic_w = hud_max_int(28, w * 14 / 100);
    int pause_w = mic_w;
    int stop_w = hud_max_int(36, w * 16 / 100);
    int x = pad;
    out[HUD_BUTTON_EXPAND] = (HudRect){ x, pad, expand_w, button_h };
    x += expand_w + gap;
    out[HUD_BUTTON_MIC] = (HudRect){ x, pad, mic_w, button_h };
    x += mic_w + gap;
    out[HUD_BUTTON_PAUSE] = (HudRect){ x, pad, pause_w, button_h };
    out[HUD_BUTTON_STOP] = (HudRect){ w - pad - stop_w, pad, stop_w, button_h };
    return 4;
}

static const char *const hud_panel_tab_names[HUD_PANEL_TAB_COUNT] = {
    "Home", "Task", "Models", "Voice", "Desktop", "Automation",
    "Connections", "Memory", "History", "Settings", "Diagnostics",
};

/* The final three panel slots are shared quick actions. Automation keeps its
 * recording commands; every other tab gets real natural-command payloads. */
static const char *const hud_quick_labels[HUD_PANEL_TAB_COUNT][3] = {
    {"Status", "Retry", "Cancel"},
    {"Run mode", "Plan mode", "Guide mode"},
    {"Discover", "Test", "Use model"},
    {"Mic on", "Mic off", "Test mic"},
    {"Monitor", "Full", "Region"},
    {"Record", "Stop rec", "Status"},
    {"Status", "Reconnect", "OpenCode"},
    {"Add", "Find", "Edit last"},
    {"Refresh", "Export", "Recordings"},
    {"Scale -", "Scale +", "Backup"},
    {"Health", "Capture", "Audio"},
};

static const char *const hud_quick_commands[HUD_PANEL_TAB_COUNT][3] = {
    {"session status", "retry task", "cancel task"},
    {"mode run", "mode plan", "mode guide"},
    {"model discover", "model test", "model use"},
    {"mic on", "mic off", "voice test"},
    {"capture monitor", "capture full", "capture region"},
    {"record start", "record stop", "record status"},
    {"connections status", "daemon reconnect", "opencode reconnect"},
    {"memory add", "memory search", "memory edit last"},
    {"history refresh", "history export", "recording history"},
    {"scale down", "scale up", "backup config"},
    {"diagnostics health", "diagnostics capture", "diagnostics audio"},
};

static int hud_quick_uses_prompt(int tab, int slot) {
    return tab == HUD_PANEL_MEMORY ||
           (tab == HUD_PANEL_MODELS && slot == 2) ||
           (tab == HUD_PANEL_DESKTOP && slot == 2);
}

static const char *hud_panel_tab_name(int control) {
    if (control < HUD_PANEL_HOME || control > HUD_PANEL_DIAGNOSTICS) return "";
    return hud_panel_tab_names[control];
}

static int hud_panel_tab_index(const char *tab) {
    if (tab == NULL) return -1;
    for (int i = 0; i < HUD_PANEL_TAB_COUNT; i++) {
        if (strcasecmp(tab, hud_panel_tab_names[i]) == 0) return i;
    }
    return -1;
}

static int hud_text_has_nonspace(const char *text) {
    if (text == NULL) return 0;
    for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; p++) {
        if (!isspace(*p)) return 1;
    }
    return 0;
}

static int hud_panel_control_enabled(int control) {
    switch (control) {
    case HUD_PANEL_SUBMIT:
        return hud_text_has_nonspace(hud_panel_prompt);
    case HUD_PANEL_APPROVE:
    case HUD_PANEL_REJECT:
        return hud_confirmation_pending && hud_text_has_nonspace(hud_prompt);
    case HUD_PANEL_HOME:
    case HUD_PANEL_TASK:
    case HUD_PANEL_MODELS:
    case HUD_PANEL_VOICE:
    case HUD_PANEL_DESKTOP:
    case HUD_PANEL_AUTOMATION:
    case HUD_PANEL_CONNECTIONS:
    case HUD_PANEL_MEMORY:
    case HUD_PANEL_HISTORY:
    case HUD_PANEL_SETTINGS:
    case HUD_PANEL_DIAGNOSTICS:
    case HUD_PANEL_PROMPT:
    case HUD_PANEL_PAUSE:
    case HUD_PANEL_STOP:
    case HUD_PANEL_CLOSE:
        return 1;
    case HUD_PANEL_RECORD_START:
    case HUD_PANEL_RECORD_STOP:
    case HUD_PANEL_RECORD_STATUS:
        return hud_panel_tab_index(hud_panel_tab) >= 0 && !hud_confirmation_pending;
    default:
        return 0;
    }
}

/* All coordinates are design pixels at scale 1. Integer scaling keeps the C
 * hit regions identical to the pure Blood recorder at every UI scale. */
static HudRect hud_panel_rect(int dx, int dy, int dw, int dh) {
    /* Match resample_frame_rgba's forward edge mapping. Each design pixel
     * starts at ceil(design * destination / source), so native chrome and the
     * upscaled RGBA controls share exactly the same edges. */
    int x1 = (dx * hud_image_width + HUD_PANEL_BASE_WIDTH - 1) / HUD_PANEL_BASE_WIDTH;
    int y1 = (dy * hud_image_height + HUD_PANEL_BASE_HEIGHT - 1) / HUD_PANEL_BASE_HEIGHT;
    int x2 = ((dx + dw) * hud_image_width + HUD_PANEL_BASE_WIDTH - 1) / HUD_PANEL_BASE_WIDTH;
    int y2 = ((dy + dh) * hud_image_height + HUD_PANEL_BASE_HEIGHT - 1) / HUD_PANEL_BASE_HEIGHT;
    HudRect rect = {
        .x = x1,
        .y = y1,
        .width = x2 - x1,
        .height = y2 - y1,
    };
    if (rect.width < 1) rect.width = 1;
    if (rect.height < 1) rect.height = 1;
    return rect;
}

/* Order is eleven tabs, prompt, Submit, Approve, Reject, Pause/Resume, Stop,
 * Close, then three context-sensitive quick actions. Disabled controls remain
 * in ShapeInput so their state is visible, but hit-testing does not arm them. */
static int hud_panel_control_rects(HudRect out[HUD_PANEL_CONTROL_CAP]) {
    if (!hud_is_expanded_panel()) return 0;
    for (int i = 0; i < HUD_PANEL_TAB_COUNT; i++) {
        int column = i % 4;
        int row = i / 4;
        out[i] = hud_panel_rect(12 + column * 125, 56 + row * 32, 121, 28);
    }
    out[HUD_PANEL_PROMPT] = hud_panel_rect(12, 358, 496, 104);
    out[HUD_PANEL_SUBMIT] = hud_panel_rect(12, 474, 156, 36);
    out[HUD_PANEL_APPROVE] = hud_panel_rect(182, 474, 156, 36);
    out[HUD_PANEL_REJECT] = hud_panel_rect(352, 474, 156, 36);
    out[HUD_PANEL_PAUSE] = hud_panel_rect(12, 518, 156, 36);
    out[HUD_PANEL_STOP] = hud_panel_rect(182, 518, 156, 36);
    out[HUD_PANEL_CLOSE] = hud_panel_rect(352, 518, 156, 36);
    out[HUD_PANEL_RECORD_START] = hud_panel_rect(12, 292, 156, 28);
    out[HUD_PANEL_RECORD_STOP] = hud_panel_rect(182, 292, 156, 28);
    out[HUD_PANEL_RECORD_STATUS] = hud_panel_rect(352, 292, 156, 28);
    return HUD_PANEL_CONTROL_CAP;
}

static int hud_point_in_rect(HudRect rect, int x, int y) {
    return x >= rect.x && y >= rect.y &&
           x < rect.x + rect.width && y < rect.y + rect.height;
}

static int hud_hit_button_local(int x, int y) {
    HudRect rects[4];
    if (hud_control_rects(hud_state, rects) != 4) return HUD_BUTTON_NONE;
    /* Check stop first so its emergency area always wins any narrow-layout
     * overlap. */
    for (int i = HUD_BUTTON_STOP; i >= HUD_BUTTON_EXPAND; i--) {
        if (hud_point_in_rect(rects[i], x, y)) return i;
    }
    return HUD_BUTTON_NONE;
}

static int hud_hit_panel_control_local(int x, int y) {
    HudRect rects[HUD_PANEL_CONTROL_CAP];
    if (hud_panel_control_rects(rects) != HUD_PANEL_CONTROL_CAP) return HUD_PANEL_NONE;
    for (int i = 0; i < HUD_PANEL_CONTROL_CAP; i++) {
        if (hud_panel_control_enabled(i) && hud_point_in_rect(rects[i], x, y)) return i;
    }
    return HUD_PANEL_NONE;
}

static const char *hud_event_name(int32_t code) {
    switch (code) {
    case HUD_EVENT_HIDE: return "hide";
    case HUD_EVENT_EXPAND: return "expand";
    case HUD_EVENT_MIC_ON: return "mic_on";
    case HUD_EVENT_MIC_OFF: return "mic_off";
    case HUD_EVENT_PAUSE: return "pause";
    case HUD_EVENT_RESUME: return "resume";
    case HUD_EVENT_STOP: return "stop";
    case HUD_EVENT_DRAG: return "drag";
    case HUD_EVENT_PANEL_CLOSE: return "panel_close";
    case HUD_EVENT_TAB: return "tab";
    case HUD_EVENT_PROMPT_SUBMIT: return "prompt_submit";
    case HUD_EVENT_APPROVE: return "approve";
    case HUD_EVENT_REJECT: return "reject";
    default: return "";
    }
}

static void hud_queue_event_payload(int32_t code, int32_t x, int32_t y,
                                    const char *payload) {
    if (code == 0) return;
    /* Stop preempts pending work. The owner exits on delivery, so do not
     * dispatch an earlier prompt, approval or a later Resume first. */
    if (hud_event_count && hud_event_queue[hud_event_head].code == HUD_EVENT_STOP)
        return;
    if (code == HUD_EVENT_STOP) {
        hud_event_head = 0;
        hud_event_count = 0;
    }
    /* Keep the newest drag position and retain FIFO for normal intents. */
    if (code == HUD_EVENT_DRAG && hud_event_count > 0) {
        size_t last = (hud_event_head + hud_event_count - 1) % HUD_EVENT_QUEUE_CAP;
        if (hud_event_queue[last].code == HUD_EVENT_DRAG) {
            hud_event_queue[last].x = x;
            hud_event_queue[last].y = y;
            return;
        }
    }
    if (hud_event_count == HUD_EVENT_QUEUE_CAP) {
        hud_event_head = (hud_event_head + 1) % HUD_EVENT_QUEUE_CAP;
        hud_event_count--;
    }
    size_t at = (hud_event_head + hud_event_count) % HUD_EVENT_QUEUE_CAP;
    HudQueuedEvent *event = &hud_event_queue[at];
    event->code = code;
    event->x = x;
    event->y = y;
    snprintf(event->text, sizeof(event->text), "%s",
             payload == NULL ? hud_event_name(code) : payload);
    hud_event_count++;
}

static void hud_queue_event(int32_t code, int32_t x, int32_t y) {
    hud_queue_event_payload(code, x, y, hud_event_name(code));
}

static void hud_queue_button_event(int button, int32_t x, int32_t y) {
    int32_t code = 0;
    switch (button) {
    case HUD_BUTTON_EXPAND: code = HUD_EVENT_EXPAND; break;
    case HUD_BUTTON_MIC:
        code = hud_state == 1 ? HUD_EVENT_MIC_OFF : HUD_EVENT_MIC_ON;
        break;
    case HUD_BUTTON_PAUSE: code = hud_state == 5 ? HUD_EVENT_RESUME : HUD_EVENT_PAUSE; break;
    case HUD_BUTTON_STOP: code = HUD_EVENT_STOP; break;
    default: return;
    }
    hud_queue_event(code, x, y);
}

static void hud_queue_quick_action(int control, int32_t x, int32_t y) {
    if (!hud_panel_control_enabled(control)) return;
    int tab = hud_panel_tab_index(hud_panel_tab);
    int slot = control - HUD_PANEL_RECORD_START;
    if (tab < 0 || slot < 0 || slot >= 3) return;
    const char *command = hud_quick_commands[tab][slot];
    char payload[HUD_PROMPT_CAP + 64];
    if (hud_quick_uses_prompt(tab, slot) && hud_text_has_nonspace(hud_panel_prompt)) {
        snprintf(payload, sizeof(payload), "%s %s", command, hud_panel_prompt);
        command = payload;
    }
    hud_queue_event_payload(HUD_EVENT_PROMPT_SUBMIT, x, y, command);
}

static void hud_queue_panel_event(int control, int32_t x, int32_t y) {
    switch (control) {
    case HUD_PANEL_HOME:
    case HUD_PANEL_TASK:
    case HUD_PANEL_MODELS:
    case HUD_PANEL_VOICE:
    case HUD_PANEL_DESKTOP:
    case HUD_PANEL_AUTOMATION:
    case HUD_PANEL_CONNECTIONS:
    case HUD_PANEL_MEMORY:
    case HUD_PANEL_HISTORY:
    case HUD_PANEL_SETTINGS:
    case HUD_PANEL_DIAGNOSTICS:
        hud_queue_event_payload(HUD_EVENT_TAB, x, y, hud_panel_tab_name(control));
        break;
    case HUD_PANEL_SUBMIT:
        if (hud_panel_control_enabled(control)) {
            hud_queue_event_payload(HUD_EVENT_PROMPT_SUBMIT, x, y, hud_panel_prompt);
        }
        break;
    case HUD_PANEL_APPROVE:
        if (hud_panel_control_enabled(control)) hud_queue_event(HUD_EVENT_APPROVE, x, y);
        break;
    case HUD_PANEL_REJECT:
        if (hud_panel_control_enabled(control)) hud_queue_event(HUD_EVENT_REJECT, x, y);
        break;
    case HUD_PANEL_PAUSE:
        hud_queue_event(hud_state == 5 ? HUD_EVENT_RESUME : HUD_EVENT_PAUSE, x, y);
        break;
    case HUD_PANEL_STOP:
        hud_queue_event(HUD_EVENT_STOP, x, y);
        break;
    case HUD_PANEL_CLOSE:
        hud_queue_event(HUD_EVENT_PANEL_CLOSE, x, y);
        break;
    case HUD_PANEL_RECORD_START:
    case HUD_PANEL_RECORD_STOP:
    case HUD_PANEL_RECORD_STATUS:
        hud_queue_quick_action(control, x, y);
        break;
    default:
        break;
    }
}

static Window hud_present_focus = None;
static int hud_present_focus_revert = RevertToParent;
static int hud_present_focus_valid = 0;

static void hud_remember_present_focus(void) {
    if (hud_display == NULL || hud_window == 0 || hud_present_focus_valid) return;
    Window focus = None;
    int revert = RevertToParent;
    XGetInputFocus(hud_display, &focus, &revert);
    if (focus != None && focus != hud_window) {
        hud_present_focus = focus;
        hud_present_focus_revert = revert;
        hud_present_focus_valid = 1;
    }
}

static void hud_restore_present_focus(void) {
    if (hud_display == NULL || !hud_present_focus_valid) return;
    if (hud_present_focus != None && hud_present_focus != hud_window) {
        XSetInputFocus(hud_display, hud_present_focus, hud_present_focus_revert, CurrentTime);
        XSync(hud_display, False);
    }
    hud_present_focus_valid = 0;
}

static void hud_restore_focus(void) {
    if (hud_display != NULL && hud_prompt_editing && hud_saved_focus_valid &&
        hud_saved_focus != None && hud_saved_focus != hud_window) {
        Window current = None;
        int revert = RevertToParent;
        XGetInputFocus(hud_display, &current, &revert);
        /* Never take focus away from an application the user chose after the
         * prompt was opened. Restore only when the HUD still owns focus. */
        if (current == None || current == hud_window) {
            XSetInputFocus(hud_display, hud_saved_focus, hud_saved_focus_revert, CurrentTime);
            XSync(hud_display, False);
        }
    }
    hud_saved_focus_valid = 0;
    hud_prompt_editing = 0;
}

static void hud_focus_prompt(void) {
    if (!hud_prompt_editing && !hud_saved_focus_valid &&
        hud_display != NULL && hud_window != 0) {
        Window focus = None;
        int revert = RevertToParent;
        XGetInputFocus(hud_display, &focus, &revert);
        hud_saved_focus = focus;
        hud_saved_focus_revert = revert;
        /* Do not restore our own window when the prompt was already focused. */
        hud_saved_focus_valid = focus != None && focus != hud_window;
    }
    hud_prompt_editing = 1;
    hud_panel_focus = HUD_PANEL_PROMPT;
    if (hud_display != NULL && hud_window != 0) {
        XSetInputFocus(hud_display, hud_window, RevertToParent, CurrentTime);
        XSync(hud_display, False);
    }
}

static int32_t hud_pop_event(void) {
    if (hud_event_count == 0) return 0;
    hud_current_event = hud_event_queue[hud_event_head];
    hud_event_head = (hud_event_head + 1) % HUD_EVENT_QUEUE_CAP;
    hud_event_count--;
    return hud_current_event.code;
}

static void hud_reset_pointer_state(void) {
    hud_pressed_button = HUD_BUTTON_NONE;
    hud_hover_button = HUD_BUTTON_NONE;
    hud_dragging = 0;
    hud_press_draggable = 0;
    hud_panel_pressed = HUD_PANEL_NONE;
    hud_panel_hover = HUD_PANEL_NONE;
    hud_panel_focus = HUD_PANEL_NONE;
}

typedef void (*BdXftFontDestroy)(Display *, void *);
typedef void (*BdXftDrawDestroy)(void *);
static BdXftFontDestroy bd_xft_font_destroy_fn;
static BdXftDrawDestroy bd_xft_draw_destroy_fn;

static void hud_cleanup(void) {
    hud_ungrab_emergency_stop();
    hud_reset_pointer_state();
    hud_event_head = 0;
    hud_event_count = 0;
    if (hud_display != NULL) {
        /* Process exit reclaims Xft draw/font objects with the display. Do not
         * individually destroy them here: some Xft builds also register cleanup
         * handlers that must still be valid during XCloseDisplay. */
        hud_xft_draw = NULL;
        hud_xft_font = NULL;
        hud_xft_small_font = NULL;
        hud_xft_draw_font = NULL;
        hud_xft_ready = 0;
        if (hud_image != NULL) {
            XDestroyImage(hud_image);
            hud_image = NULL;
        }
        if (hud_window != 0) XDestroyWindow(hud_display, hud_window);
        if (hud_canvas_window != 0) XDestroyWindow(hud_display, hud_canvas_window);
        if (hud_gc != NULL) XFreeGC(hud_display, hud_gc);
        if (hud_canvas_gc != NULL) XFreeGC(hud_display, hud_canvas_gc);
        if (hud_font != NULL) {
            XFreeFont(hud_display, hud_font);
            hud_font = NULL;
        }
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

static Window hud_create_window(const char *name, GC *gc_out, int interactive) {
    int screen = DefaultScreen(hud_display);
    Window root = RootWindow(hud_display, screen);
    XSetWindowAttributes attr;
    memset(&attr, 0, sizeof(attr));
    attr.override_redirect = True;
    attr.background_pixel = BlackPixel(hud_display, screen);
    attr.border_pixel = BlackPixel(hud_display, screen);
    attr.event_mask = ExposureMask |
        (interactive ? (ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                        EnterWindowMask | LeaveWindowMask | KeyPressMask) : 0);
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
    uint32_t alpha = (uint32_t)(hud_opacity * 4294967295.0);
    XChangeProperty(hud_display, window, opacity, XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)&alpha, 1);

    // No keyboard focus is requested. The caller installs the pill's button-
    // only input shape; the Guide canvas retains this empty region.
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

static int hud_round_inset(int row, int radius) {
    int dy = radius - row;
    int inset = 0;
    while (inset < radius) {
        int dx = radius - inset;
        if (dx * dx + dy * dy <= radius * radius) break;
        inset++;
    }
    return inset;
}

/* ShapeInput covers the draggable pill and the panel's title/controls; other
 * panel content is click-through. ShapeBounding rounds only the visible pill;
 * the Guide canvas has an empty input region and remains click-through. */
static int hud_rounded_pixel_inside(int x, int y, int w, int h) {
    int radius = h / 2;
    if (radius < 4) radius = 4;
    if (radius > h / 2) radius = h / 2;
    int edge = y < radius ? y : (h - 1 - y < radius ? h - 1 - y : radius);
    int inset = edge < radius ? hud_round_inset(edge, radius) : 0;
    return x >= inset && x < w - inset;
}

static void hud_update_shapes(void) {
    if (hud_display == NULL || hud_window == 0 || hud_image == NULL) return;
    int w = hud_image_width;
    int h = hud_image_height;
    Region input = XCreateRegion();
    if (input == NULL) return;
    if (hud_is_expanded_panel()) {
        HudRect rects[HUD_PANEL_CONTROL_CAP];
        if (hud_panel_control_rects(rects) == HUD_PANEL_CONTROL_CAP) {
            for (int i = 0; i < HUD_PANEL_CONTROL_CAP; i++) {
                XRectangle rect = {
                    .x = (short)rects[i].x,
                    .y = (short)rects[i].y,
                    .width = (unsigned short)rects[i].width,
                    .height = (unsigned short)rects[i].height,
                };
                XUnionRectWithRegion(&rect, input, input);
            }
        }
        HudRect title = hud_panel_rect(0, 0, 520, 48);
        XRectangle drag = {
            .x = (short)title.x,
            .y = (short)title.y,
            .width = (unsigned short)title.width,
            .height = (unsigned short)title.height,
        };
        XUnionRectWithRegion(&drag, input, input);
    } else {
        /* The whole pill is draggable. Individual controls still activate on
         * release; gaps and padding are drag surface, not dead click-through. */
        XRectangle all = { 0, 0, (unsigned short)w, (unsigned short)h };
        XUnionRectWithRegion(&all, input, input);
    }
    XShapeCombineRegion(hud_display, hud_window, ShapeInput, 0, 0, input, ShapeSet);
    XDestroyRegion(input);

    if (hud_is_collapsed()) {
        Region bounds = XCreateRegion();
        if (bounds != NULL) {
            int radius = h / 2;
            if (radius < 4) radius = 4;
            if (radius > h / 2) radius = h / 2;
            for (int y = 0; y < h; y++) {
                int edge = y < radius ? y : (h - 1 - y < radius ? h - 1 - y : radius);
                int inset = edge < radius ? hud_round_inset(edge, radius) : 0;
                XRectangle row = {
                    .x = (short)inset,
                    .y = (short)y,
                    .width = (unsigned short)(w - inset * 2),
                    .height = 1,
                };
                XUnionRectWithRegion(&row, bounds, bounds);
            }
            XShapeCombineRegion(hud_display, hud_window, ShapeBounding, 0, 0, bounds, ShapeSet);
            XDestroyRegion(bounds);
        }
    } else {
        XShapeCombineMask(hud_display, hud_window, ShapeBounding, 0, 0, None, ShapeSet);
    }
    XSync(hud_display, False);
}

typedef void *(*BdXftFontOpenName)(Display *, int, const char *);
typedef void *(*BdXftDrawCreate)(Display *, unsigned long, void *, unsigned long);
typedef int (*BdXftColorAllocName)(Display *, void *, unsigned long, const char *, void *);
typedef void (*BdXftColorFree)(Display *, void *, unsigned long, void *);
typedef void (*BdXftTextExtentsUtf8)(Display *, void *, const char *, int, void *);
typedef void (*BdXftDrawStringUtf8)(void *, const void *, void *, int, int, const char *, int);

static BdXftFontOpenName bd_xft_font_open_name_fn;
static BdXftDrawCreate bd_xft_draw_create_fn;
static BdXftColorAllocName bd_xft_color_alloc_name_fn;
static BdXftColorFree bd_xft_color_free_fn;
static BdXftTextExtentsUtf8 bd_xft_text_extents_utf8_fn;
static BdXftDrawStringUtf8 bd_xft_draw_string_utf8_fn;

static int hud_xft_load(void) {
    if (hud_xft_ready) return 1;
    if (hud_xft_attempted) return 0;
    hud_xft_attempted = 1;
    hud_xft_library = dlopen("libXft.so.2", RTLD_NOW | RTLD_LOCAL);
    if (hud_xft_library == NULL) return 0;
    bd_xft_font_open_name_fn = (BdXftFontOpenName)dlsym(hud_xft_library, "XftFontOpenName");
    bd_xft_font_destroy_fn = (BdXftFontDestroy)dlsym(hud_xft_library, "XftFontClose");
    bd_xft_draw_create_fn = (BdXftDrawCreate)dlsym(hud_xft_library, "XftDrawCreate");
    bd_xft_draw_destroy_fn = (BdXftDrawDestroy)dlsym(hud_xft_library, "XftDrawDestroy");
    bd_xft_color_alloc_name_fn = (BdXftColorAllocName)dlsym(hud_xft_library, "XftColorAllocName");
    bd_xft_color_free_fn = (BdXftColorFree)dlsym(hud_xft_library, "XftColorFree");
    bd_xft_text_extents_utf8_fn = (BdXftTextExtentsUtf8)dlsym(hud_xft_library, "XftTextExtentsUtf8");
    bd_xft_draw_string_utf8_fn = (BdXftDrawStringUtf8)dlsym(hud_xft_library, "XftDrawStringUtf8");
    if (bd_xft_font_open_name_fn == NULL || bd_xft_font_destroy_fn == NULL ||
        bd_xft_draw_create_fn == NULL || bd_xft_draw_destroy_fn == NULL ||
        bd_xft_color_alloc_name_fn == NULL || bd_xft_color_free_fn == NULL ||
        bd_xft_text_extents_utf8_fn == NULL || bd_xft_draw_string_utf8_fn == NULL) {
        dlclose(hud_xft_library);
        hud_xft_library = NULL;
        return 0;
    }
    hud_xft_font = bd_xft_font_open_name_fn(hud_display, DefaultScreen(hud_display),
                                          "DejaVu Sans:style=Bold:size=10");
    if (hud_xft_font == NULL) return 0;
    hud_xft_draw = bd_xft_draw_create_fn(hud_display, hud_window,
                                      DefaultVisual(hud_display, DefaultScreen(hud_display)),
                                      DefaultColormap(hud_display, DefaultScreen(hud_display)));
    if (hud_xft_draw == NULL) {
        bd_xft_font_destroy_fn(hud_display, hud_xft_font);
        hud_xft_font = NULL;
        return 0;
    }
    hud_xft_small_font = bd_xft_font_open_name_fn(hud_display, DefaultScreen(hud_display),
                                                   "DejaVu Sans:style=Bold:size=8");
    if (hud_xft_small_font == NULL) {
        bd_xft_font_destroy_fn(hud_display, hud_xft_font);
        bd_xft_draw_destroy_fn(hud_xft_draw);
        hud_xft_font = NULL;
        hud_xft_draw = NULL;
        return 0;
    }
    hud_xft_draw_font = hud_xft_font;
    hud_xft_ready = 1;
    return 1;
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
        hud_window = hud_create_window("BloodDrive HUD", &hud_gc, 1);
        if (hud_window == 0) return -1;
    }
    if (hud_canvas_window == 0) {
        hud_canvas_window = hud_create_window("BloodDrive Guide annotations", &hud_canvas_gc, 0);
        if (hud_canvas_window == 0) return -1;
    }
    if (hud_font == NULL) {
        hud_font = XLoadQueryFont(hud_display,
            "-misc-fixed-bold-r-normal--18-120-100-100-c-90-iso8859-1");
        if (hud_font != NULL) {
            XSetFont(hud_display, hud_gc, hud_font->fid);
            XSetFont(hud_display, hud_canvas_gc, hud_font->fid);
        }
    }
    (void)hud_xft_load();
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

typedef struct {
    unsigned short width;
    unsigned short height;
    short x;
    short y;
    short xOff;
    short yOff;
} BdGlyphInfo;

static int hud_text_width_n(const char *text, size_t length) {
    if (hud_xft_ready) {
        char buffer[HUD_PROMPT_CAP];
        if (length >= sizeof(buffer)) length = sizeof(buffer) - 1;
        memcpy(buffer, text, length);
        buffer[length] = '\0';
        BdGlyphInfo info;
        memset(&info, 0, sizeof(info));
        bd_xft_text_extents_utf8_fn(hud_display, hud_xft_draw_font != NULL ? hud_xft_draw_font : hud_xft_font, buffer, (int)length, &info);
        return info.width;
    }
    int fallback = hud_font != NULL && hud_font->max_bounds.width > 0 ? hud_font->max_bounds.width : 6;
    return (int)length * fallback;
}

static size_t hud_clip_text(const char *text, int max_width) {
    if (text == NULL || max_width <= 0) return 0;
    size_t length = strlen(text);
    if (length >= HUD_PROMPT_CAP) length = HUD_PROMPT_CAP - 1;
    size_t best = 0;
    for (size_t i = 1; i <= length; i++) {
        if (hud_text_width_n(text, i) > max_width) break;
        best = i;
    }
    return best;
}

static int hud_font_pixel_width(void) {
    if (hud_xft_ready) return hud_text_width_n("M", 1);
    if (hud_font != NULL && hud_font->max_bounds.width > 0) return hud_font->max_bounds.width;
    return 6;
}

static void hud_draw_text(int x, int y, const char *text, uint32_t argb) {
    if (text == NULL || text[0] == '\0' || hud_image == NULL) return;
    int available = hud_image_width - x;
    if (available <= 0) return;
    if (hud_xft_ready) {
        size_t length = hud_clip_text(text, available);
        if (length == 0) return;
        char clipped[HUD_PROMPT_CAP];
        memcpy(clipped, text, length);
        clipped[length] = '\0';
        char color_name[16];
        snprintf(color_name, sizeof(color_name), "#%06X", argb & 0x00FFFFFFu);
        if (bd_xft_color_alloc_name_fn(hud_display,
                                    DefaultVisual(hud_display, DefaultScreen(hud_display)),
                                    DefaultColormap(hud_display, DefaultScreen(hud_display)),
                                    color_name, hud_xft_color)) {
            bd_xft_draw_string_utf8_fn(hud_xft_draw, hud_xft_color,
                                       hud_xft_draw_font != NULL ? hud_xft_draw_font : hud_xft_font,
                                    x, y, clipped, (int)length);
            bd_xft_color_free_fn(hud_display,
                              DefaultVisual(hud_display, DefaultScreen(hud_display)),
                              DefaultColormap(hud_display, DefaultScreen(hud_display)),
                              hud_xft_color);
        }
        return;
    }
    size_t length = strlen(text);
    size_t maximum = (size_t)available / (size_t)hud_font_pixel_width();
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

static void hud_fill_rounded(int x, int y, int w, int h, int radius,
                             uint32_t argb) {
    if (w <= 0 || h <= 0) return;
    if (radius > w / 2) radius = w / 2;
    if (radius > h / 2) radius = h / 2;
    if (radius < 1) radius = 1;
    XSetForeground(hud_display, hud_gc, hud_rgb(argb));
    XFillRectangle(hud_display, hud_window, hud_gc, x + radius, y,
                   (unsigned int)(w - radius * 2), (unsigned int)h);
    XFillRectangle(hud_display, hud_window, hud_gc, x, y + radius,
                   (unsigned int)w, (unsigned int)(h - radius * 2));
    XFillArc(hud_display, hud_window, hud_gc, x, y, radius * 2, radius * 2, 90 * 64, 90 * 64);
    XFillArc(hud_display, hud_window, hud_gc, x + w - radius * 2, y,
             radius * 2, radius * 2, 0, 90 * 64);
    XFillArc(hud_display, hud_window, hud_gc, x + w - radius * 2, y + h - radius * 2,
             radius * 2, radius * 2, 270 * 64, 90 * 64);
    XFillArc(hud_display, hud_window, hud_gc, x, y + h - radius * 2,
             radius * 2, radius * 2, 180 * 64, 90 * 64);
}

static void hud_draw_text_width(int x, int y, int max_width,
                                const char *text, uint32_t argb);

static void hud_draw_compact_controls(void) {
    HudRect rects[4];
    if (hud_control_rects(hud_state, rects) != 4) return;
    int pad = rects[HUD_BUTTON_EXPAND].y;
    int status_x = rects[HUD_BUTTON_PAUSE].x + rects[HUD_BUTTON_PAUSE].width + 4;
    int status_w = rects[HUD_BUTTON_STOP].x - 4 - status_x;
    if (status_w >= 36) {
        const char *status = hud_confirmation_pending ? "CONFIRM" :
                             (hud_status[0] != '\0' ? hud_status : hud_state_label(hud_state));
        XSetForeground(hud_display, hud_gc, hud_rgb(0xFF191B20u));
        XFillRectangle(hud_display, hud_window, hud_gc, status_x, pad,
                       (unsigned int)status_w, (unsigned int)(hud_image_height - pad * 2));
        int status_y = hud_model[0] != '\0' ? pad + 24 : hud_image_height / 2 + 8;
        hud_draw_text_width(status_x, status_y, status_w, status,
                            hud_confirmation_pending ? 0xFFFFC148u : 0xFFF4F1EAu);
        if (hud_model[0] != '\0') {
            hud_draw_text_width(status_x, hud_image_height - pad - 4, status_w,
                                hud_model, 0xFFC2BFB8u);
        }
    }
    for (int i = 0; i < 4; i++) {
        HudRect rect = rects[i];
        int radius = rect.height / 3;
        if (radius > 9) radius = 9;
        int pressed = hud_pressed_button == i;
        int hover = hud_hover_button == i && !pressed;
        uint32_t rim = i == HUD_BUTTON_STOP ? 0xFFF43F5Eu : 0xFF9F1239u;
        uint32_t fill = i == HUD_BUTTON_STOP ? 0xFF9F1239u : 0xFF451B29u;
        if (i == HUD_BUTTON_MIC && hud_state == 1) fill = 0xFFBE123Cu;
        if (hover) fill = 0xFF7F1D32u;
        if (pressed) fill = 0xFFBE123Cu;
        hud_fill_rounded(rect.x, rect.y, rect.width, rect.height, radius, rim);
        hud_fill_rounded(rect.x + 1, rect.y + 1, rect.width - 2, rect.height - 2,
                         radius > 1 ? radius - 1 : 1, fill);
        const char *label = "BD";
        if (i == HUD_BUTTON_MIC) {
            label = hud_state == 1 ? "ON" : (rect.width >= 34 ? "MIC" : "M");
        } else if (i == HUD_BUTTON_PAUSE) {
            label = hud_state == 5 ? ">" : "II";
        } else if (i == HUD_BUTTON_STOP) {
            label = "STOP";
        }
        int text_x = rect.x + (rect.width - (int)strlen(label) * hud_font_pixel_width()) / 2;
        hud_draw_text(text_x, rect.y + rect.height / 2 + 8, label, 0xFFF4F1EAu);
    }
}

static void hud_fill_rect(int x, int y, int w, int h, uint32_t argb) {
    if (w <= 0 || h <= 0 || hud_display == NULL || hud_window == 0) return;
    XSetForeground(hud_display, hud_gc, hud_rgb(argb));
    XFillRectangle(hud_display, hud_window, hud_gc, x, y,
                   (unsigned int)w, (unsigned int)h);
}

static void hud_draw_text_width(int x, int y, int max_width,
                                const char *text, uint32_t argb) {
    if (text == NULL || max_width <= 0) return;
    size_t length = hud_xft_ready ? hud_clip_text(text, max_width) : strlen(text);
    if (!hud_xft_ready) {
        size_t maximum = (size_t)max_width / (size_t)hud_font_pixel_width();
        if (length > maximum) length = maximum;
    }
    if (length >= HUD_PROMPT_CAP) length = HUD_PROMPT_CAP - 1;
    if (length == 0) return;
    char clipped[HUD_PROMPT_CAP];
    memcpy(clipped, text, length);
    clipped[length] = '\0';
    hud_draw_text(x, y, clipped, argb);
}

static void hud_draw_multiline(int x, int y, int max_width, int max_lines,
                               int line_height, const char *text, uint32_t argb) {
    if (text == NULL) return;
    const char *cursor = text;
    for (int line = 0; line < max_lines && *cursor != '\0'; line++) {
        const char *newline = strchr(cursor, '\n');
        size_t length = newline == NULL ? strlen(cursor) : (size_t)(newline - cursor);
        if (length >= HUD_PROMPT_CAP) length = HUD_PROMPT_CAP - 1;
        char buffer[HUD_PROMPT_CAP];
        memcpy(buffer, cursor, length);
        buffer[length] = '\0';
        hud_draw_text_width(x, y + line * line_height, max_width, buffer, argb);
        if (newline == NULL) break;
        cursor = newline + 1;
    }
}

static const char *hud_panel_tab_hint(int control) {
    switch (control) {
    case HUD_PANEL_HOME: return "TASK PROMPT AND SESSION STATUS";
    case HUD_PANEL_TASK: return "ACTIVE TASK AND CONFIRMATION";
    case HUD_PANEL_MODELS: return "ACTIVE MODEL CONTEXT";
    case HUD_PANEL_VOICE: return "VOICE INPUT AND TRANSCRIPT";
    case HUD_PANEL_DESKTOP: return "DESKTOP AND GUIDE ANNOTATIONS";
    case HUD_PANEL_AUTOMATION: return "AUTOMATION, TASK AND RECORDING CONTROL";
    case HUD_PANEL_CONNECTIONS: return "LOCAL CONNECTIONS";
    case HUD_PANEL_MEMORY: return "RETAINED MEMORY CONTEXT";
    case HUD_PANEL_HISTORY: return "LOCAL TASK HISTORY";
    case HUD_PANEL_SETTINGS: return "HUD PRESENTATION SETTINGS";
    case HUD_PANEL_DIAGNOSTICS: return "NATIVE HUD DIAGNOSTICS";
    default: return "BLOODDRIVE CONTROL PANEL";
    }
}

static void hud_draw_panel_button(HudRect rect, int control, const char *label,
                                  int selected) {
    void *previous_font = hud_xft_draw_font;
    if (control >= HUD_PANEL_HOME && control <= HUD_PANEL_DIAGNOSTICS && hud_xft_small_font != NULL) {
        hud_xft_draw_font = hud_xft_small_font;
    }
    int enabled = hud_panel_control_enabled(control);
    int pressed = hud_panel_pressed == control;
    int hover = hud_panel_hover == control && !pressed;
    uint32_t rim = selected ? 0xFFE11D48u : 0xFF9F1239u;
    uint32_t fill = selected ? 0xFF9F1239u : 0xFF451B29u;
    uint32_t text = 0xFFF4F1EAu;
    if (control == HUD_PANEL_STOP) {
        rim = 0xFFF43F5Eu;
        fill = 0xFF9F1239u;
    }
    if (!enabled) {
        rim = 0xFF4B4B52u;
        fill = 0xFF29282Du;
        text = 0xFF77777Fu;
    } else if (hover) {
        fill = 0xFF7F1D32u;
    }
    if (pressed && enabled) {
        fill = 0xFFBE123Cu;
    }
    int radius = rect.height / 4;
    if (radius > 8) radius = 8;
    hud_fill_rounded(rect.x, rect.y, rect.width, rect.height, radius, rim);
    hud_fill_rounded(rect.x + 1, rect.y + 1, rect.width - 2, rect.height - 2,
                     radius > 1 ? radius - 1 : 1, fill);
    int text_width = (int)strlen(label) * hud_font_pixel_width();
    int text_x = rect.x + (rect.width - text_width) / 2;
    int text_y = rect.y + rect.height / 2 + 8;
    hud_draw_text_width(text_x, text_y, rect.width - 8, label, text);
    hud_xft_draw_font = previous_font;
}

/* Native chrome mirrors the pure recorder's expanded layout. The base RGBA
 * image remains the source for transcript/preview pixels; the chrome redraws
 * interactive controls, tab content and the authoritative prompt on updates. */
static void hud_draw_panel_chrome(void) {
    HudRect rects[HUD_PANEL_CONTROL_CAP];
    if (hud_panel_control_rects(rects) != HUD_PANEL_CONTROL_CAP) return;
    int w = hud_image_width;

    hud_fill_rect(0, 0, w, hud_panel_rect(0, 0, 520, 48).height, 0xFF18151Bu);
    hud_draw_text_width(hud_panel_rect(16, 0, 0, 0).x,
                        hud_panel_rect(0, 22, 0, 0).y,
                        w - hud_panel_rect(32, 0, 0, 0).x,
                        "BLOODDRIVE CONTROL", 0xFFF4F1EAu);
    const char *status = hud_confirmation_pending ? "CONFIRMATION REQUIRED" :
                         (hud_status[0] != '\0' ? hud_status : hud_state_label(hud_state));
    hud_draw_text_width(hud_panel_rect(16, 0, 0, 0).x,
                        hud_panel_rect(0, 40, 0, 0).y,
                        w - hud_panel_rect(32, 0, 0, 0).x,
                        status, hud_confirmation_pending ? 0xFFFFC148u : 0xFFC2BFB8u);

    int selected = hud_panel_tab_index(hud_panel_tab);
    for (int i = 0; i < HUD_PANEL_TAB_COUNT; i++) {
        hud_draw_panel_button(rects[i], i, hud_panel_tab_names[i], selected == i);
    }

    HudRect content = hud_panel_rect(12, 160, 496, 172);
    hud_fill_rect(content.x, content.y, content.width, hud_panel_rect(0, 0, 0, 54).height,
                  0xFF211D24u);
    int content_x = hud_panel_rect(24, 0, 0, 0).x;
    int content_w = hud_panel_rect(0, 0, 472, 0).width;
    int selected_tab = selected >= 0 ? selected : HUD_PANEL_HOME;
    hud_draw_text_width(content_x, hud_panel_rect(0, 180, 0, 0).y, content_w,
                        hud_panel_tab[0] != '\0' ? hud_panel_tab : "Home", 0xFFFFD094u);
    hud_draw_text_width(content_x, hud_panel_rect(0, 200, 0, 0).y, content_w,
                        hud_panel_tab_hint(selected_tab), 0xFFC2BFB8u);
    hud_fill_rect(content.x, hud_panel_rect(0, 214, 0, 0).y, content.width,
                  hud_panel_rect(0, 0, 0, 66).height, 0xFF211D24u);
    hud_draw_text_width(content_x, hud_panel_rect(0, 232, 0, 0).y, content_w,
                        status, 0xFFF4F1EAu);
    if (hud_model[0] != '\0') {
        char line[HUD_TEXT_CAP + 16];
        snprintf(line, sizeof(line), "MODEL %s", hud_model);
        hud_draw_text_width(content_x, hud_panel_rect(0, 252, 0, 0).y, content_w,
                            line, 0xFFC2BFB8u);
    }
    if (hud_task[0] != '\0') {
        char line[HUD_TEXT_CAP + 16];
        snprintf(line, sizeof(line), "TASK %s", hud_task);
        hud_draw_text_width(content_x, hud_panel_rect(0, 272, 0, 0).y, content_w,
                            line, 0xFFC2BFB8u);
    }
    if (hud_confirmation_pending) {
        hud_draw_text_width(content_x, hud_panel_rect(0, 292, 0, 0).y, content_w,
                            hud_prompt, 0xFFFFD094u);
    }

    /* The RGBA base already contains the prompt label. Clear its text band
     * before native chrome draws the crisp X11 label exactly once. */
    HudRect prompt_band = hud_panel_rect(12, 320, 496, 28);
    hud_fill_rect(prompt_band.x, prompt_band.y, prompt_band.width, prompt_band.height, 0xFF181519);
    hud_draw_text_width(hud_panel_rect(12, 0, 0, 0).x,
                        hud_panel_rect(0, 330, 0, 0).y,
                        hud_panel_rect(0, 0, 496, 0).width,
                        "PROMPT  (CTRL+ENTER = SUBMIT)", 0xFFC2BFB8u);
    HudRect entry = rects[HUD_PANEL_PROMPT];
    int entry_rim = hud_prompt_editing || hud_panel_focus == HUD_PANEL_PROMPT ?
                    0xFFE11D48u : 0xFF9F1239u;
    hud_fill_rounded(entry.x, entry.y, entry.width, entry.height, 7, entry_rim);
    hud_fill_rounded(entry.x + 1, entry.y + 1, entry.width - 2, entry.height - 2,
                     6, 0xFF0F1115u);
    if (hud_panel_prompt[0] == '\0') {
        hud_draw_text_width(entry.x + 10, entry.y + 18, entry.width - 20,
                            "Type a multiline task...", 0xFF77777Fu);
    } else {
        hud_draw_multiline(entry.x + 10, entry.y + 18, entry.width - 20, 4, 20,
                           hud_panel_prompt, 0xFFF4F1EAu);
    }

    for (int i = HUD_PANEL_SUBMIT; i <= HUD_PANEL_CLOSE; i++) {
        const char *label = "Submit";
        if (i == HUD_PANEL_APPROVE) label = "Approve";
        if (i == HUD_PANEL_REJECT) label = "Reject";
        if (i == HUD_PANEL_PAUSE) label = hud_state == 5 ? "Resume" : "Pause";
        if (i == HUD_PANEL_STOP) label = "Stop";
        if (i == HUD_PANEL_CLOSE) label = "Close";
        hud_draw_panel_button(rects[i], i, label, 0);
    }
    if (selected >= 0 && !hud_confirmation_pending) {
        for (int i = HUD_PANEL_RECORD_START; i <= HUD_PANEL_RECORD_STATUS; i++) {
            int slot = i - HUD_PANEL_RECORD_START;
            hud_draw_panel_button(rects[i], i, hud_quick_labels[selected][slot], 0);
        }
    }
    HudRect bottom_band = hud_panel_rect(0, 572, w, 68);
    hud_fill_rect(bottom_band.x, bottom_band.y, bottom_band.width, bottom_band.height, 0xFF181519);
    hud_draw_text_width(hud_panel_rect(16, 0, 0, 0).x,
                        hud_panel_rect(0, 584, 0, 0).y, w - hud_panel_rect(32, 0, 0, 0).x,
                        "TAB / ARROWS NAVIGATE   ESC CLOSE", 0xFF9A929Au);
    hud_draw_text_width(hud_panel_rect(16, 0, 0, 0).x,
                        hud_panel_rect(0, 606, 0, 0).y, w - hud_panel_rect(32, 0, 0, 0).x,
                        status, 0xFFC2BFB8u);
}

// Redraw from the retained base RGBA image, then apply native lifecycle and
// metadata chrome. Re-putting the base image also restores transcript pixels
// when a model/task/confirmation update is cleared.
static void hud_redraw(void) {
    if (hud_display == NULL || hud_window == 0 || hud_gc == NULL ||
        hud_image == NULL) return;
    XPutImage(hud_display, hud_window, hud_gc, hud_image, 0, 0, 0, 0,
              (unsigned int)hud_image_width, (unsigned int)hud_image_height);
    if (hud_is_collapsed()) {
        hud_draw_compact_controls();
        XSync(hud_display, False);
        return;
    }
    if (hud_is_expanded_panel()) {
        hud_draw_panel_chrome();
        XSync(hud_display, False);
        return;
    }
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
    if (hud_dimensions_are_collapsed((int)width, (int)height)) {
        /* Rounded exterior pixels are clipped by ShapeBounding and therefore
         * do not make the visible pill translucent. Interior alpha still does. */
        for (uint32_t py = 0; py < height && hud_opaque_frame; py++) {
            for (uint32_t px = 0; px < width; px++) {
                if (!hud_rounded_pixel_inside((int)px, (int)py, (int)width, (int)height)) continue;
                if (rgba[((size_t)py * width + px) * 4u + 3u] != 255) {
                    hud_opaque_frame = 0;
                    break;
                }
            }
        }
    } else {
        for (size_t i = 3; i < frame_bytes; i += 4) {
            if (rgba[i] != 255) {
                hud_opaque_frame = 0;
                break;
            }
        }
    }
    int geometry_changed = hud_image_width != (int)width || hud_image_height != (int)height;
    if (geometry_changed && hud_prompt_editing) hud_restore_focus();
    if (hud_image != NULL) XDestroyImage(hud_image);
    hud_image = image;
    hud_image_width = (int)width;
    hud_image_height = (int)height;
    if (geometry_changed) hud_reset_pointer_state();
    hud_x = x;
    hud_y = y;
    hud_remember_present_focus();
    XMoveResizeWindow(hud_display, hud_window, x, y, width, height);
    hud_update_shapes();
    XMapWindow(hud_display, hud_window);
    XPutImage(hud_display, hud_window, hud_gc, hud_image, 0, 0, 0, 0, width, height);
    hud_redraw();
    hud_restore_present_focus();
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
    if (hud_prompt_editing) hud_restore_focus();
    hud_ungrab_emergency_stop();
    hud_reset_pointer_state();
    if (hud_display != NULL && hud_window != 0) {
        hud_queue_event(HUD_EVENT_HIDE, hud_x, hud_y);
    }
    if (hud_display != NULL) {
        hud_remember_present_focus();
        if (hud_window != 0) XUnmapWindow(hud_display, hud_window);
        if (hud_canvas_window != 0) XUnmapWindow(hud_display, hud_canvas_window);
        XSync(hud_display, False);
        hud_restore_present_focus();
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
    /* Any change cancels a decision that was pressed but not released. */
    if (hud_panel_pressed == HUD_PANEL_APPROVE || hud_panel_pressed == HUD_PANEL_REJECT)
        hud_panel_pressed = HUD_PANEL_NONE;
    if (hud_panel_focus == HUD_PANEL_APPROVE || hud_panel_focus == HUD_PANEL_REJECT)
        hud_panel_focus = HUD_PANEL_NONE;
    hud_copy_text(hud_prompt, sizeof(hud_prompt), prompt);
    hud_confirmation_pending = prompt != NULL && prompt[0] != '\0';
    hud_redraw();
    return 0;
}

int64_t blooddrive_hud_confirmation_pending(void) {
    return hud_confirmation_pending ? 1 : 0;
}

/* Panel setters are presentation-only. They retain authoritative Blood text
 * even in a headless test fixture and never execute a backend action. */
int64_t blooddrive_hud_set_panel_tab(const char *tab) {
    if (tab == NULL) return -1;
    int index = hud_panel_tab_index(tab);
    hud_copy_text(hud_panel_tab, sizeof(hud_panel_tab),
                  index >= 0 ? hud_panel_tab_names[index] : tab);
    hud_redraw();
    return 0;
}

int64_t blooddrive_hud_set_panel_prompt(const char *prompt) {
    if (prompt == NULL) return -1;
    hud_copy_text(hud_panel_prompt, sizeof(hud_panel_prompt), prompt);
    hud_redraw();
    return 0;
}

int64_t blooddrive_hud_set_annotations_shared(int32_t shared) {
    hud_annotations_shared = shared != 0;
    return 0;
}

int64_t blooddrive_hud_annotations_shared(void) {
    return hud_annotations_shared ? 1 : 0;
}

int64_t blooddrive_hud_set_opacity(double value) {
    if (hud_display == NULL || hud_window == 0 || value < 0.2 || value > 1.0) return -1;
    hud_opacity = value;
    uint32_t alpha = (uint32_t)(hud_opacity * 4294967295.0);
    Atom opacity = XInternAtom(hud_display, "_NET_WM_WINDOW_OPACITY", False);
    XChangeProperty(hud_display, hud_window, opacity, XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)&alpha, 1);
    XSync(hud_display, False);
    return 0;
}

static void hud_close_expanded_panel(int32_t x, int32_t y) {
    hud_queue_event(HUD_EVENT_PANEL_CLOSE, x, y);
    hud_restore_focus();
    hud_reset_pointer_state();
    /* Keep the window mapped while Blood switches this same surface from the
     * expanded panel back to the collapsed pill. Unmapping here would let the
     * window manager choose a different focus owner before the next frame. */
}

static void hud_panel_append(const char *text, size_t length) {
    size_t used = strlen(hud_panel_prompt);
    if (used >= HUD_PROMPT_CAP - 1) return;
    if (length > (size_t)(HUD_PROMPT_CAP - 1 - used)) {
        length = (size_t)(HUD_PROMPT_CAP - 1 - used);
    }
    memcpy(hud_panel_prompt + used, text, length);
    hud_panel_prompt[used + length] = '\0';
}

static void hud_panel_backspace(void) {
    size_t length = strlen(hud_panel_prompt);
    if (length == 0) return;
    length--;
    /* Keep a trailing UTF-8 sequence intact when practical. */
    while (length > 0 &&
           (((unsigned char)hud_panel_prompt[length] & 0xc0u) == 0x80u)) length--;
    hud_panel_prompt[length] = '\0';
}

static void hud_panel_move_focus(int direction) {
    HudRect rects[HUD_PANEL_CONTROL_CAP];
    if (hud_panel_control_rects(rects) != HUD_PANEL_CONTROL_CAP) return;
    int current = hud_panel_focus;
    for (int step = 0; step < HUD_PANEL_CONTROL_CAP; step++) {
        int next;
        if (current == HUD_PANEL_NONE) {
            next = direction >= 0 ? 0 : HUD_PANEL_CONTROL_CAP - 1;
        } else {
            next = (current + direction + HUD_PANEL_CONTROL_CAP) % HUD_PANEL_CONTROL_CAP;
        }
        if (hud_panel_control_enabled(next)) {
            hud_panel_focus = next;
            if (next == HUD_PANEL_PROMPT) {
                hud_focus_prompt();
            } else {
                hud_prompt_editing = 0;
            }
            hud_redraw();
            return;
        }
        current = next;
    }
}

static void hud_panel_activate_keyboard(void) {
    int control = hud_panel_focus;
    if (control == HUD_PANEL_NONE) return;
    if (control == HUD_PANEL_PROMPT) {
        hud_focus_prompt();
    } else {
        if (control == HUD_PANEL_CLOSE) {
            hud_close_expanded_panel(hud_x, hud_y);
            return;
        }
        hud_queue_panel_event(control, hud_x, hud_y);
    }
    hud_redraw();
}

static void hud_handle_panel_key_sym(KeySym sym, unsigned int state,
                                     const char *text, size_t text_length) {
    if (sym == XK_Escape) {
        if (hud_prompt_editing) {
            /* First Escape leaves multiline editing and restores the prior
             * focus; a second Escape closes the panel. */
            hud_restore_focus();
            hud_panel_focus = HUD_PANEL_NONE;
            hud_redraw();
        } else {
            hud_close_expanded_panel(hud_x, hud_y);
        }
        return;
    }
    if (sym == XK_Tab || sym == XK_ISO_Left_Tab) {
        int direction = (state & ShiftMask) != 0 ? -1 : 1;
        hud_panel_move_focus(direction);
        return;
    }
    if (sym == XK_Up || sym == XK_Down || sym == XK_Left || sym == XK_Right) {
        int direction = (sym == XK_Up || sym == XK_Left) ? -1 : 1;
        hud_panel_move_focus(direction);
        return;
    }
    if (sym == XK_Return || sym == XK_KP_Enter) {
        if (hud_prompt_editing && (state & ControlMask) == 0) {
            hud_panel_append("\n", 1);
            hud_redraw();
        } else if (hud_prompt_editing) {
            hud_queue_panel_event(HUD_PANEL_SUBMIT, hud_x, hud_y);
            hud_redraw();
        } else {
            hud_panel_activate_keyboard();
        }
        return;
    }
    if (sym == XK_space && !hud_prompt_editing) {
        hud_panel_activate_keyboard();
        return;
    }
    if (sym == XK_BackSpace && hud_prompt_editing) {
        hud_panel_backspace();
        hud_redraw();
        return;
    }
    if (hud_prompt_editing && text != NULL) {
        for (size_t i = 0; i < text_length; i++) {
            unsigned char c = (unsigned char)text[i];
            if (c >= 32 && c != 127) hud_panel_append(text + i, 1);
        }
        hud_redraw();
    }
}

static void hud_handle_panel_key_event(XEvent *event) {
    KeySym sym = XLookupKeysym(&event->xkey, 0);
    char buffer[64];
    KeySym ignored = NoSymbol;
    int count = XLookupString(&event->xkey, buffer, (int)sizeof(buffer), &ignored, NULL);
    hud_handle_panel_key_sym(sym, event->xkey.state, buffer, count > 0 ? (size_t)count : 0);
}

static void hud_handle_panel_pointer_event(XEvent *event) {
    if (event->type == ButtonPress) {
        if (event->xbutton.button != Button1) return;
        hud_panel_pressed = hud_hit_panel_control_local(event->xbutton.x, event->xbutton.y);
        hud_panel_hover = hud_panel_pressed;
        if (hud_panel_pressed != HUD_PANEL_NONE) hud_panel_focus = hud_panel_pressed;
        hud_dragging = 0;
        hud_press_draggable = 1;
        hud_press_root_x = event->xbutton.x_root;
        hud_press_root_y = event->xbutton.y_root;
        hud_press_window_x = hud_x;
        hud_press_window_y = hud_y;
        hud_redraw();
        return;
    }
    if (event->type == MotionNotify) {
        int dx = event->xmotion.x_root - hud_press_root_x;
        int dy = event->xmotion.y_root - hud_press_root_y;
        if (hud_press_draggable && !hud_dragging &&
            (dx > 6 || dx < -6 || dy > 6 || dy < -6)) {
            hud_dragging = 1;
        }
        if (hud_dragging) {
            hud_x = hud_press_window_x + dx;
            hud_y = hud_press_window_y + dy;
            if (hud_display != NULL && hud_window != 0) {
                XMoveWindow(hud_display, hud_window, hud_x, hud_y);
            }
            hud_queue_event(HUD_EVENT_DRAG, hud_x, hud_y);
            return;
        }
        int over = hud_hit_panel_control_local(event->xmotion.x, event->xmotion.y);
        if (over != hud_panel_hover) {
            hud_panel_hover = over;
            hud_redraw();
        }
        return;
    }
    if (event->type == ButtonRelease) {
        if (event->xbutton.button != Button1) return;
        int over = hud_hit_panel_control_local(event->xbutton.x, event->xbutton.y);
        int pressed = hud_panel_pressed;
        int was_dragging = hud_dragging;
        hud_panel_pressed = HUD_PANEL_NONE;
        hud_panel_hover = over;
        hud_dragging = 0;
        hud_press_draggable = 0;
        if (!was_dragging && pressed != HUD_PANEL_NONE && over == pressed) {
            if (pressed == HUD_PANEL_PROMPT) {
                hud_focus_prompt();
            } else {
                if (pressed == HUD_PANEL_CLOSE) {
                    hud_close_expanded_panel(event->xbutton.x_root, event->xbutton.y_root);
                    return;
                }
                hud_queue_panel_event(pressed, event->xbutton.x_root, event->xbutton.y_root);
            }
        }
        hud_redraw();
        return;
    }
    if (event->type == LeaveNotify && hud_panel_hover != HUD_PANEL_NONE) {
        hud_panel_hover = HUD_PANEL_NONE;
        hud_redraw();
    }
}

/* X11 press arms a control; release activates it only over the same control.
 * Dragging starts anywhere on the pill/panel after a small threshold and
 * suppresses that click. No backend call is made here: consumers receive
 * intent events only. */
static void hud_handle_event(XEvent *event) {
    /* Do not accept an injected XSendEvent as a local button decision.
     * This flag alone cannot establish physical input provenance on X11. */
    if (event->xany.send_event &&
        (event->type == ButtonPress || event->type == ButtonRelease || event->type == KeyPress)) {
        if (event->type == ButtonRelease) hud_reset_pointer_state();
        return;
    }
    if (event->type == KeyPress && hud_stop_keycode != 0 &&
        event->xkey.keycode == hud_stop_keycode &&
        (event->xkey.state & (ControlMask | Mod1Mask)) == (ControlMask | Mod1Mask)) {
        hud_queue_event(HUD_EVENT_STOP, event->xkey.x_root, event->xkey.y_root);
        return;
    }
    if (hud_is_expanded_panel()) {
        if (event->type == KeyPress) {
            hud_handle_panel_key_event(event);
        } else {
            hud_handle_panel_pointer_event(event);
        }
        return;
    }
    if (event->type == KeyPress) return;
    if (event->type == ButtonPress) {
        if (event->xbutton.button != Button1) return;
        hud_pressed_button = hud_hit_button_local(event->xbutton.x, event->xbutton.y);
        hud_hover_button = hud_pressed_button;
        hud_dragging = 0;
        hud_press_draggable = 1;
        hud_press_root_x = event->xbutton.x_root;
        hud_press_root_y = event->xbutton.y_root;
        hud_press_window_x = hud_x;
        hud_press_window_y = hud_y;
        hud_redraw();
        return;
    }
    if (event->type == MotionNotify) {
        int over = hud_hit_button_local(event->xmotion.x, event->xmotion.y);
        int dx = event->xmotion.x_root - hud_press_root_x;
        int dy = event->xmotion.y_root - hud_press_root_y;
        if (hud_press_draggable && !hud_dragging &&
            (dx > 6 || dx < -6 || dy > 6 || dy < -6)) {
            hud_dragging = 1;
        }
        if (hud_dragging) {
            hud_x = hud_press_window_x + dx;
            hud_y = hud_press_window_y + dy;
            if (hud_display != NULL && hud_window != 0) {
                XMoveWindow(hud_display, hud_window, hud_x, hud_y);
            }
            /* Drag payloads are the new surface origin, not the pointer;
             * callers persist and restore that origin on the same display. */
            hud_queue_event(HUD_EVENT_DRAG, hud_x, hud_y);
        } else if (over != hud_hover_button) {
            hud_hover_button = over;
            hud_redraw();
        }
        return;
    }
    if (event->type == ButtonRelease) {
        if (event->xbutton.button != Button1) return;
        int over = hud_hit_button_local(event->xbutton.x, event->xbutton.y);
        if (!hud_dragging && hud_pressed_button != HUD_BUTTON_NONE &&
            over == hud_pressed_button) {
            hud_queue_button_event(hud_pressed_button, event->xbutton.x_root, event->xbutton.y_root);
        }
        hud_pressed_button = HUD_BUTTON_NONE;
        hud_hover_button = over;
        hud_dragging = 0;
        hud_press_draggable = 0;
        hud_redraw();
        return;
    }
    if (event->type == LeaveNotify && hud_hover_button != HUD_BUTTON_NONE) {
        hud_hover_button = HUD_BUTTON_NONE;
        hud_redraw();
    }
}

/* Drains all pending X11 events without blocking, then returns one queued
 * intent. Zero means no intent and -1 means the HUD was hidden. Button
 * coordinates are root-pointer pixels; drag/hide coordinates are the surface
 * origin. Coordinates and text describe the event just returned and remain
 * valid until the next successful poll. */
int32_t blooddrive_hud_poll_event(void) {
    if (hud_display != NULL) {
        while (XPending(hud_display) > 0) {
            XEvent event;
            XNextEvent(hud_display, &event);
            hud_handle_event(&event);
            if (hud_event_count && hud_event_queue[hud_event_head].code == HUD_EVENT_STOP)
                break;
        }
    }
    return hud_pop_event();
}

int32_t blooddrive_hud_event_x(void) {
    return hud_current_event.x;
}

int32_t blooddrive_hud_event_y(void) {
    return hud_current_event.y;
}

/* Copies the returned intent's stable ASCII name. Returns bytes written
 * excluding the NUL, or -1 for an invalid destination. */
int64_t blooddrive_hud_event_text(char *dst, int64_t cap) {
    if (dst == NULL || cap <= 0) return -1;
    snprintf(dst, (size_t)cap, "%s", hud_current_event.text);
    return (int64_t)strlen(dst);
}

/* Grab Ctrl+Alt+S on the root window so emergency stop remains available even
 * when the expanded panel or model connection is frozen. NumLock/CapsLock
 * variants are grabbed too, without changing the user's lock state. */
int64_t blooddrive_hud_grab_emergency_stop(void) {
    if (hud_ensure() != 0) return -1;
    hud_stop_keycode = XKeysymToKeycode(hud_display, XK_s);
    if (hud_stop_keycode == 0) return -1;
    Window root = DefaultRootWindow(hud_display);
    unsigned int modifiers = ControlMask | Mod1Mask;
    const unsigned int extra[] = { 0, LockMask, Mod2Mask, LockMask | Mod2Mask };
    for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); i++) {
        XGrabKey(hud_display, hud_stop_keycode, modifiers | extra[i], root,
                 False, GrabModeAsync, GrabModeAsync);
    }
    XSync(hud_display, False);
    return 0;
}

static void hud_ungrab_emergency_stop(void) {
    if (hud_stop_keycode == 0) return;
    if (hud_display != NULL) {
        Window root = DefaultRootWindow(hud_display);
        unsigned int modifiers = ControlMask | Mod1Mask;
        const unsigned int extra[] = { 0, LockMask, Mod2Mask, LockMask | Mod2Mask };
        for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); i++) {
            XUngrabKey(hud_display, hud_stop_keycode, modifiers | extra[i], root);
        }
    }
    hud_stop_keycode = 0;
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
