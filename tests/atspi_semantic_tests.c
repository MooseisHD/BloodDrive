// Deterministic native AT-SPI semantic-tree regressions.
// This file includes the shim so the dynamic libatspi API can be replaced by a
// small in-memory accessible tree; no accessibility bus or compositor is needed.

#include "../blooddrive_wayland.c"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

typedef struct MockAccessible MockAccessible;
struct MockAccessible {
    const char *role;
    const char *name;
    const char *description;
    const char *id;
    int pid;
    int states;
    MockAccessible **children;
    int child_count;
    const char **action_names;
    int action_count;
    int action_calls;
    const char **attribute_names;
    const char **attribute_values;
    int attribute_count;
    int name_reads;
    int description_reads;
};

static MockAccessible *mock_desktop;
static MockAccessible *mock_editable;
static int mock_focus_calls;
static int mock_timer_on_desktop_children;
static char mock_inserted[256];
static int mock_inserted_len;
static int mock_launch_result;
static char mock_launch_id[BD_LAUNCH_ID_CAP];

static int mock_launch_executor(const char *application_id) {
    snprintf(mock_launch_id, sizeof(mock_launch_id), "%s", application_id);
    return mock_launch_result;
}

static char *mock_string(const char *value) {
    return strdup(value ? value : "");
}

static int mock_child_count(void *object, void **error) {
    (void)error;
    if (object == mock_desktop && mock_timer_on_desktop_children) {
        mock_timer_on_desktop_children = 0;
        bd_atspi_timer_fired = 1;
    }
    return ((MockAccessible *)object)->child_count;
}

static void *mock_child_at(void *object, int index, void **error) {
    (void)error;
    MockAccessible *accessible = object;
    if (index < 0 || index >= accessible->child_count) return NULL;
    return accessible->children[index];
}

static char *mock_name(void *object, void **error) {
    (void)error;
    ((MockAccessible *)object)->name_reads++;
    return mock_string(((MockAccessible *)object)->name);
}

static char *mock_description(void *object, void **error) {
    (void)error;
    ((MockAccessible *)object)->description_reads++;
    return mock_string(((MockAccessible *)object)->description);
}

static char *mock_role(void *object, void **error) {
    (void)error;
    return mock_string(((MockAccessible *)object)->role);
}

static char *mock_id(void *object, void **error) {
    (void)error;
    return mock_string(((MockAccessible *)object)->id);
}

static int mock_pid(void *object, void **error) {
    (void)error;
    return ((MockAccessible *)object)->pid;
}

static void *mock_state_set(void *object) { return object; }

static int mock_state_contains(void *object, int state) {
    if (state == BD_ATSPI_STATE_INVALID) return 0;
    return (((MockAccessible *)object)->states & (1 << state)) != 0;
}

static void *mock_component(void *object) { return object; }

static void *mock_extents(void *component, int coord, void **error) {
    (void)component; (void)coord; (void)error;
    int *rect = calloc(4, sizeof(int));
    if (rect) {
        rect[0] = 10; rect[1] = 20; rect[2] = 300; rect[3] = 40;
    }
    return rect;
}

static void *mock_ref(void *object) { return object; }
static void mock_unref(void *object) { (void)object; }
static void mock_free(void *value) { free(value); }

static void *mock_get_action(void *object) { return object; }
static int mock_action_count(void *object, void **error) {
    (void)error;
    return ((MockAccessible *)object)->action_count;
}
static char *mock_action_name(void *object, int index, void **error) {
    (void)error;
    MockAccessible *accessible = object;
    if (index < 0 || index >= accessible->action_count) return NULL;
    return mock_string(accessible->action_names[index]);
}
static int mock_do_action(void *object, int index, void **error) {
    (void)error;
    MockAccessible *accessible = object;
    if (index < 0 || index >= accessible->action_count) return 0;
    accessible->action_calls++;
    return 1;
}

static void *mock_get_attributes(void *object, void **error) {
    (void)error;
    MockAccessible *accessible = object;
    return accessible->attribute_count > 0 ? accessible : NULL;
}

static void *mock_hash_keys(void *object) {
    MockAccessible *accessible = object;
    BdAtSpiListNode *head = NULL, *tail = NULL;
    for (int i = 0; i < accessible->attribute_count; i++) {
        BdAtSpiListNode *item = calloc(1, sizeof(*item));
        CHECK(item != NULL);
        item->data = (void *)accessible->attribute_names[i];
        if (tail) tail->next = item; else head = item;
        tail = item;
    }
    return head;
}

static void *mock_hash_lookup(void *object, const char *name) {
    MockAccessible *accessible = object;
    for (int i = 0; i < accessible->attribute_count; i++) {
        if (strcmp(accessible->attribute_names[i], name) == 0)
            return (void *)accessible->attribute_values[i];
    }
    return NULL;
}

static void mock_hash_destroy(void *object) { (void)object; }
static void mock_list_free(void *list) {
    BdAtSpiListNode *item = list;
    while (item) {
        BdAtSpiListNode *next = item->next;
        free(item);
        item = next;
    }
}

static void *mock_get_editable(void *object) {
    MockAccessible *accessible = object;
    return accessible == mock_editable ? accessible : NULL;
}
static void *mock_get_text(void *object) { return object; }
static int mock_insert_text(void *object, int position, const char *text, int len, void **error) {
    (void)object; (void)position; (void)error;
    if (!text || len < 0 || (size_t)len >= sizeof(mock_inserted)) return 0;
    memcpy(mock_inserted, text, (size_t)len);
    mock_inserted[len] = 0;
    mock_inserted_len = len;
    return 1;
}
static int mock_delete_text(void *object, int start, int len, void **error) {
    (void)object; (void)start; (void)len; (void)error;
    return 1;
}
static int mock_character_count(void *object, void **error) {
    (void)object; (void)error;
    return (int)strlen(mock_inserted);
}
static int mock_set_selection(void *object, int start, int end, void **error) {
    (void)object; (void)start; (void)end; (void)error;
    return 1;
}
static int mock_selection_count(void *object, void **error) {
    (void)object; (void)error;
    return 0;
}
static int mock_selection(void *object, int index, int *start, int *end, void **error) {
    (void)object; (void)index; (void)start; (void)end; (void)error;
    return 0;
}
static int mock_grab_focus(void *component, void **error) {
    (void)component; (void)error;
    mock_focus_calls++;
    return 1;
}

static void *mock_get_desktop(int screen) {
    (void)screen;
    return mock_desktop;
}

static void mock_api_install(void) {
    memset(&bd_atspi, 0, sizeof(bd_atspi));
    bd_atspi_load_state = 1;
    bd_atspi.get_desktop = mock_get_desktop;
    bd_atspi.child_count = mock_child_count;
    bd_atspi.child_at = mock_child_at;
    bd_atspi.name = mock_name;
    bd_atspi.description = mock_description;
    bd_atspi.role_name = mock_role;
    bd_atspi.state_set = mock_state_set;
    bd_atspi.state_contains = mock_state_contains;
    bd_atspi.get_component = mock_component;
    bd_atspi.component_extents = mock_extents;
    bd_atspi.accessible_id = mock_id;
    bd_atspi.process_id = mock_pid;
    bd_atspi.get_attributes = mock_get_attributes;
    bd_atspi.hash_table_get_keys = mock_hash_keys;
    bd_atspi.hash_table_lookup = mock_hash_lookup;
    bd_atspi.hash_table_destroy = mock_hash_destroy;
    bd_atspi.list_free = mock_list_free;
    bd_atspi.get_action = mock_get_action;
    bd_atspi.action_get_n_actions = mock_action_count;
    bd_atspi.action_get_action_name = mock_action_name;
    bd_atspi.action_get_localized_name = mock_action_name;
    bd_atspi.action_do_action = mock_do_action;
    bd_atspi.get_editable_text = mock_get_editable;
    bd_atspi.get_text = mock_get_text;
    bd_atspi.editable_insert_text = mock_insert_text;
    bd_atspi.editable_delete_text = mock_delete_text;
    bd_atspi.text_get_character_count = mock_character_count;
    bd_atspi.text_set_selection = mock_set_selection;
    bd_atspi.text_get_n_selections = mock_selection_count;
    bd_atspi.text_get_selection = mock_selection;
    bd_atspi.object_ref = mock_ref;
    bd_atspi.component_grab_focus = mock_grab_focus;
    bd_atspi.object_unref = mock_unref;
    bd_atspi.free_mem = mock_free;
    bd_atspi_timer_fired = 0;
}

static MockAccessible *node(const char *role, const char *name, const char *id,
                            int pid, int states) {
    MockAccessible *result = calloc(1, sizeof(*result));
    CHECK(result != NULL);
    result->role = role;
    result->name = name;
    result->description = "fixture description";
    result->id = id;
    result->pid = pid;
    result->states = states;
    return result;
}

static void children(MockAccessible *parent, MockAccessible **items, int count) {
    parent->children = items;
    parent->child_count = count;
}

static void actions(MockAccessible *item, const char **names, int count) {
    item->action_names = names;
    item->action_count = count;
}

static void fixture_build(void) {
    mock_api_install();
    mock_desktop = node("desktop", "Desktop", "node-desktop", 0, 0);
    MockAccessible *app = node("application", "editor", "node-app", 42, 0);
    MockAccessible *window = node("window", "Editor", "node-window", 42,
                                  (1 << BD_ATSPI_STATE_ACTIVE) |
                                  (1 << BD_ATSPI_STATE_SHOWING) |
                                  (1 << BD_ATSPI_STATE_VISIBLE));
    MockAccessible *other_window = node("window", "Other", "node-other", 42,
                                        (1 << BD_ATSPI_STATE_SHOWING) |
                                        (1 << BD_ATSPI_STATE_VISIBLE));
    MockAccessible *menu = node("menu item", "Open", "node-menu", 42,
                                (1 << BD_ATSPI_STATE_SHOWING) |
                                (1 << BD_ATSPI_STATE_VISIBLE));
    MockAccessible *save = node("push button", "Save", "node-save-0", 42,
                                (1 << BD_ATSPI_STATE_SHOWING) |
                                (1 << BD_ATSPI_STATE_VISIBLE));
    MockAccessible *save_again = node("button", "Save", "node-save-1", 42,
                                      (1 << BD_ATSPI_STATE_SHOWING) |
                                      (1 << BD_ATSPI_STATE_VISIBLE));
    mock_editable = node("text box", "Prompt", "node-text", 42,
                         (1 << BD_ATSPI_STATE_FOCUSED) |
                         (1 << BD_ATSPI_STATE_SHOWING) |
                         (1 << BD_ATSPI_STATE_VISIBLE));
    MockAccessible *password = node("password text", "fixture-secret", "node-password", 42,
                                    (1 << BD_ATSPI_STATE_SHOWING) |
                                    (1 << BD_ATSPI_STATE_VISIBLE));
    password->description = "fixture-secret-description";
    MockAccessible *secret_child = node("label", "child-secret", "node-secret-child", 42, 0);
    MockAccessible **password_children = calloc(1, sizeof(*password_children));
    CHECK(password_children != NULL);
    password_children[0] = secret_child;
    children(password, password_children, 1);
    const char **menu_actions = calloc(2, sizeof(*menu_actions));
    const char **save_actions = calloc(1, sizeof(*save_actions));
    CHECK(menu_actions != NULL && save_actions != NULL);
    menu_actions[0] = "activate"; menu_actions[1] = "click";
    save_actions[0] = "press";
    actions(menu, menu_actions, 2);
    actions(save, save_actions, 1);
    actions(save_again, save_actions, 1);
    MockAccessible **window_children = calloc(5, sizeof(*window_children));
    CHECK(window_children != NULL);
    window_children[0] = menu; window_children[1] = save;
    window_children[2] = save_again; window_children[3] = mock_editable;
    window_children[4] = password;
    children(window, window_children, 5);
    MockAccessible **app_children = calloc(2, sizeof(*app_children));
    CHECK(app_children != NULL);
    app_children[0] = window;
    app_children[1] = other_window;
    children(app, app_children, 2);
    MockAccessible **desktop_children = calloc(1, sizeof(*desktop_children));
    CHECK(desktop_children != NULL);
    desktop_children[0] = app;
    children(mock_desktop, desktop_children, 1);
    mock_focus_calls = 0;
    mock_timer_on_desktop_children = 0;
    mock_inserted_len = 0;
    mock_inserted[0] = 0;
}

static size_t record_count(const char *text) {
    size_t count = 0;
    const char *p = strchr(text, '\x1e');
    if (!p) return 0;
    p++;
    while (*p) {
        if (p[0] == 'N' && p[1] == '\x1f') count++;
        const char *end = strchr(p, '\x1e');
        if (!end) break;
        p = end + 1;
    }
    return count;
}

static int header_has(const char *text, const char *needle) {
    const char *end = strchr(text, '\x1e');
    if (!end) return 0;
    char header[1024];
    size_t len = (size_t)(end - text);
    if (len >= sizeof(header)) return 0;
    memcpy(header, text, len);
    header[len] = 0;
    return strstr(header, needle) != NULL;
}

static int find_record(const char *text, const char *id, char *out, size_t cap) {
    const char *p = strchr(text, '\x1e');
    if (!p) return 0;
    p++;
    while (*p) {
        const char *end = strchr(p, '\x1e');
        if (!end) break;
        size_t len = (size_t)(end - p);
        if (len < cap && p[0] == 'N' && p[1] == '\x1f') {
            char *needle = malloc(len + 32);
            CHECK(needle != NULL);
            snprintf(needle, len + 32, "\x1f%s\x1f", id);
            char *record = malloc(len + 1);
            CHECK(record != NULL);
            memcpy(record, p, len);
            record[len] = 0;
            int found = strstr(record, needle) != NULL;
            if (found) {
                memcpy(out, p, len);
                out[len] = 0;
                free(record);
                free(needle);
                return 1;
            }
            free(record);
            free(needle);
        }
        p = end + 1;
    }
    return 0;
}

static int field_equals(const char *record, int wanted, const char *expected) {
    const char *p = record;
    int index = 0;
    size_t expected_len = strlen(expected);
    while (*p) {
        const char *end = strchr(p, '\x1f');
        const char *record_end = strchr(p, '\x1e');
        if (!end || (record_end && record_end < end)) end = record_end;
        if (!end) end = p + strlen(p);
        size_t len = (size_t)(end - p);
        if (index == wanted) return len == expected_len && memcmp(p, expected, len) == 0;
        if (!*end) break;
        p = end + 1;
        index++;
    }
    return 0;
}

static void run_observation(char *out, size_t cap, uint64_t nodes,
                            uint64_t depth, uint64_t bytes, uint64_t deadline) {
    memset(out, 0, cap);
    long n = blooddrive_atspi_observation_budget(out, cap, nodes, depth, bytes, deadline);
    CHECK(n > 0);
    CHECK((size_t)n < cap);
}

static void test_complete_tree_metadata_and_stable_ids(void) {
    char first[1024 * 1024], second[1024 * 1024], record[4096];
    run_observation(first, sizeof(first), 100, 10, 1024 * 1024, 1000000000);
    CHECK(record_count(first) == 9);
    CHECK(header_has(first, "truncated=0"));
    CHECK(header_has(first, "deadline_ns=1000000000"));
    CHECK(header_has(first, "timed_out=0"));
    CHECK(strstr(first, "elapsed_ns=") != NULL);
    CHECK(find_record(first, "node-menu", record, sizeof(record)));
    CHECK(field_equals(record, 4, "menu item"));
    CHECK(field_equals(record, 19, "node-window"));
    CHECK(field_equals(record, 21, "libatspi:accessible_id"));
    CHECK(strstr(record, "0\x1c" "activate\x1c" "activate\x1d" "1\x1c" "click\x1c" "click") != NULL);
    CHECK(find_record(first, "node-save-1", record, sizeof(record)));
    CHECK(field_equals(record, 18, "1"));
    CHECK(field_equals(record, 19, "node-window"));
    CHECK(find_record(first, "node-password", record, sizeof(record)));
    CHECK(field_equals(record, 5, "") && field_equals(record, 6, ""));
    CHECK(field_equals(record, 22, "1") && field_equals(record, 23, "1"));
    MockAccessible *window = mock_desktop->children[0]->children[0];
    CHECK(window->children[4]->name_reads == 0 && window->children[4]->description_reads == 0);
    CHECK(!find_record(first, "node-secret-child", record, sizeof(record)));
    CHECK(find_record(first, "node-text", record, sizeof(record)));
    CHECK(mock_editable->name_reads == 0 && mock_editable->description_reads == 0);
    CHECK(field_equals(record, 5, "") && field_equals(record, 6, ""));
    CHECK(field_equals(record, 23, "1"));
    CHECK(strstr(first, "fixture-secret") == NULL);
    run_observation(second, sizeof(second), 100, 10, 1024 * 1024, 1000000000);
    CHECK(find_record(second, "node-menu", record, sizeof(record)));
    CHECK(field_equals(record, 2, "node-menu"));
}

static void test_budgets_keep_earlier_complete_records(void) {
    char full[1024 * 1024], partial[1024 * 1024], record[4096];
    run_observation(full, sizeof(full), 100, 10, 1024 * 1024, 1000000000);

    run_observation(partial, sizeof(partial), 2, 10, 1024 * 1024, 1000000000);
    CHECK(record_count(partial) == 2);
    CHECK(header_has(partial, "truncated=1") && header_has(partial, "reason=node"));

    run_observation(partial, sizeof(partial), 100, 1, 1024 * 1024, 1000000000);
    CHECK(record_count(partial) == 2);
    CHECK(header_has(partial, "truncated=1") && header_has(partial, "reason=depth"));

    size_t root_text_bytes = strlen("desktop") + strlen("Desktop");
    run_observation(partial, sizeof(partial), 100, 10, root_text_bytes, 1000000000);
    CHECK(record_count(partial) == 1);
    CHECK(header_has(partial, "truncated=1") && header_has(partial, "reason=utf8"));
    CHECK(find_record(partial, "node-desktop", record, sizeof(record)));
    CHECK(field_equals(record, 4, "desktop") && field_equals(record, 5, "Desktop"));
    run_observation(partial, sizeof(partial), 100, 10, root_text_bytes - 3, 1000000000);
    CHECK(record_count(partial) == 1 && header_has(partial, "reason=utf8"));
    CHECK(find_record(partial, "node-desktop", record, sizeof(record)));
    CHECK(field_equals(record, 4, "desktop") && field_equals(record, 5, "Desk"));

    run_observation(partial, sizeof(partial), 0, 10, 1024 * 1024, 1000000000);
    CHECK(record_count(partial) == 0 && header_has(partial, "reason=node"));
    run_observation(partial, sizeof(partial), 100, 10, 1024 * 1024, 0);
    CHECK(record_count(partial) == 0);
    CHECK(header_has(partial, "truncated=1") && header_has(partial, "timed_out=1"));
    CHECK(header_has(partial, "reason=deadline") && header_has(partial, "deadline_ns=0"));

    // The root record is committed before the fixture fires the walk alarm.
    // Deadline exhaustion must retain that valid prefix rather than fail whole.
    mock_timer_on_desktop_children = 1;
    run_observation(partial, sizeof(partial), 100, 10, 1024 * 1024, 1000000000);
    CHECK(record_count(partial) == 1);
    CHECK(header_has(partial, "truncated=1") && header_has(partial, "timed_out=1"));
    CHECK(header_has(partial, "reason=deadline"));
}

static void test_utf8_clipping(void) {
    char text[] = "A\xc3\xa9" "B";
    CHECK(bd_atspi_clip_utf8(text, 2) == 1);
    CHECK(strcmp(text, "A") == 0);
    char wide[] = "A\xc3\xa9" "B";
    CHECK(bd_atspi_clip_utf8(wide, 3) == 1);
    CHECK(strlen(wide) == 3 && memcmp(wide, "A\xc3\xa9", 3) == 0);
    char emoji[] = "x\xf0\x9f\x98\x80" "y";
    CHECK(bd_atspi_clip_utf8(emoji, 2) == 1);
    CHECK(strcmp(emoji, "x") == 0);
}

static void test_attribute_protection(void) {
    MockAccessible *entry = node("entry", "private-value", "node-attribute", 42, 0);
    const char *names[] = { "text-input-type" };
    const char *values[] = { "password" };
    entry->attribute_names = names;
    entry->attribute_values = values;
    entry->attribute_count = 1;
    BdAtSpiWalk walk;
    memset(&walk, 0, sizeof(walk));
    bd_atspi_timer_fired = 0;
    int protected_node = 0, editable = 0, web = 0;
    CHECK(bd_atspi_protection(&walk, entry, "entry", &protected_node, &editable, &web) == 0);
    CHECK(protected_node && editable);

    names[0] = "protected";
    values[0] = "true";
    protected_node = 0;
    CHECK(bd_atspi_protection(&walk, entry, "entry", &protected_node, &editable, &web) == 0);
    CHECK(protected_node);
}

static void test_generic_action_recheck_and_unicode_editing(void) {
    MockAccessible *window = mock_desktop->children[0]->children[0];
    MockAccessible *menu = window->children[0];
    CHECK(blooddrive_atspi_action("node-menu", 1) == 0);
    CHECK(menu->action_calls == 1);
    CHECK(blooddrive_atspi_action("missing-node", 0) == -2);
    CHECK(blooddrive_atspi_action("node-password", 0) == -2);
    const char *duplicate_id = menu->id;
    menu->id = "node-save-0";
    CHECK(blooddrive_atspi_action("node-save-0", 0) == -3);
    menu->id = duplicate_id;

    MockAccessible *save = window->children[1];
    MockAccessible *save_again = window->children[2];
    CHECK(blooddrive_atspi_press_button("editor", 42, "Save", "Editor", "node-save-0", 0) == 0);
    CHECK(save->action_calls == 1);
    CHECK(blooddrive_atspi_press_button("editor", 42, "Save", "Editor", "node-save-1", 1) == 0);
    CHECK(save_again->action_calls == 1);
    CHECK(blooddrive_atspi_press_button("editor", 42, "Save", "Editor", "node-save-0", 1) == -2);

    const char unicode[] = "h\xc3\xa9llo \xf0\x9f\x98\x80";
    CHECK(blooddrive_atspi_insert_text(unicode) == 0);
    CHECK(mock_inserted_len == (int)strlen(unicode));
    CHECK(strcmp(mock_inserted, unicode) == 0);
    CHECK(blooddrive_atspi_focus_editable() == 0);
    CHECK(mock_focus_calls == 1);
}

static void write_desktop_entry(const char *root, const char *id, const char *body) {
    char path[BD_LAUNCH_PATH_CAP];
    snprintf(path, sizeof(path), "%s/applications/%s.desktop", root, id);
    FILE *file = fopen(path, "w");
    CHECK(file != NULL);
    CHECK(fputs(body, file) >= 0);
    CHECK(fclose(file) == 0);
}

static void test_launch_focus_and_paste(void) {
    MockAccessible *app = mock_desktop->children[0];
    MockAccessible *window = app->children[0];
    MockAccessible *other_window = app->children[1];
    int before_focus = mock_focus_calls;
    CHECK(blooddrive_atspi_focus_window("node-window") == 0);
    CHECK(mock_focus_calls == before_focus + 1);
    CHECK(blooddrive_atspi_focus_window("Editor") == -2);
    CHECK(blooddrive_atspi_focus_window("missing-window") == -2);
    const char *other_id = other_window->id;
    other_window->id = "node-window";
    CHECK(blooddrive_atspi_focus_window("node-window") == -3);
    other_window->id = other_id;

    const char unicode[] = "clipboard \xc3\xa9 \xf0\x9f\x98\x80";
    before_focus = mock_focus_calls;
    CHECK(blooddrive_atspi_paste_text("node-text", unicode) == 0);
    CHECK(mock_focus_calls == before_focus + 1);
    CHECK(mock_inserted_len == (int)strlen(unicode));
    CHECK(strcmp(mock_inserted, unicode) == 0);
    CHECK(blooddrive_atspi_paste_text("missing-editable", unicode) == -2);
    MockAccessible *password = window->children[4];
    const char *password_id = password->id;
    password->id = "node-text";
    CHECK(blooddrive_atspi_paste_text("node-text", unicode) == -3);
    password->id = password_id;

    char root[] = "/tmp/opencode/atspi-launch-XXXXXX";
    CHECK(mkdtemp(root) != NULL);
    char applications[BD_LAUNCH_PATH_CAP];
    snprintf(applications, sizeof(applications), "%s/applications", root);
    CHECK(mkdir(applications, 0700) == 0);
    CHECK(setenv("XDG_DATA_HOME", root, 1) == 0);
    CHECK(setenv("XDG_DATA_DIRS", "/nonexistent", 1) == 0);
    CHECK(setenv("XDG_CURRENT_DESKTOP", "GNOME", 1) == 0);
    write_desktop_entry(root, "editor", "[Desktop Entry]\nType=Application\nName=Editor\n");
    write_desktop_entry(root, "other", "[Desktop Entry]\nType=Application\nName=Editor\n");
    write_desktop_entry(root, "unique", "[Desktop Entry]\nType=Application\nName=Unique App\n");
    write_desktop_entry(root, "hidden", "[Desktop Entry]\nType=Application\nName=Hidden\nHidden=true\n");
    bd_atspi_launch_executor = mock_launch_executor;
    mock_launch_result = 0;
    mock_launch_id[0] = 0;
    CHECK(blooddrive_atspi_launch_app("editor") == 0);
    CHECK(strcmp(mock_launch_id, "editor") == 0);
    CHECK(blooddrive_atspi_launch_app("editor.desktop") == 0);
    CHECK(strcmp(mock_launch_id, "editor") == 0);
    CHECK(blooddrive_atspi_launch_app("Unique App") == 0);
    CHECK(strcmp(mock_launch_id, "unique") == 0);
    CHECK(blooddrive_atspi_launch_app("Editor") == -5);
    CHECK(blooddrive_atspi_launch_app("missing") == -3);
    CHECK(blooddrive_atspi_launch_app("hidden") == -3);
    CHECK(blooddrive_atspi_launch_app("../editor") == -2);
    CHECK(blooddrive_atspi_launch_app(".desktop") == -2);
    CHECK(blooddrive_atspi_launch_app("-h") == -2);
    CHECK(blooddrive_atspi_launch_app("editor\n") == -2);
    mock_launch_result = -1;
    CHECK(blooddrive_atspi_launch_app("editor") == -1);
    mock_launch_result = -4;
    CHECK(blooddrive_atspi_launch_app("editor") == -4);
    bd_atspi_launch_executor = NULL;
}

int main(void) {
    fixture_build();
    test_complete_tree_metadata_and_stable_ids();
    test_budgets_keep_earlier_complete_records();
    test_utf8_clipping();
    test_attribute_protection();
    test_generic_action_recheck_and_unicode_editing();
    test_launch_focus_and_paste();
    puts("atspi_semantic_tests: complete tree, budgets, actions, launch/focus/paste, and Unicode editing passed");
    return 0;
}
