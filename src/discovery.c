// The instance picker: every PC in the home inventory is asked for its status at once, and the
// ones running Shows are offered first. The inventory is the home's machine state; the world will
// hand it in after birth (ORD-166). Until then it is read from its one place, the home profile's
// checkout under %LOCALAPPDATA% that converge keeps from source, or from the file a test names
// (shows_remote_inventory_use; the Rust read SHOWS_REMOTE_INVENTORY, dropped by ruling 21). This PC
// is found by its host name (the Rust read COMPUTERNAME).
#include "internal.h"

#define SHOWS_REMOTE_INVENTORY_PATH "shell-config-profile-home\\machine\\state.json"

enum : size_t { DISCOVERY_MAX_MACHINES = 64, DISCOVERY_MAX_INVENTORY = 1024 * 1024 };

static struct buf discovery_inventory;
static bool discovery_named;

void shows_remote_inventory_use(str path) {
    buf_drop(&discovery_inventory);
    discovery_inventory = (struct buf){0};
    discovery_named = path.len > 0;
    if (discovery_named) {
        discovery_inventory = SHOWS_REMOTE_BUF;
        buf_put(&discovery_inventory, path);
    }
}

void shows_remote_targets_drop(struct shows_remote_targets *t) {
    for (size_t i = 0; i < t->len; i++) {
        buf_drop(&t->items[i].host);
    }
    if (t->items != nullptr) {
        ALLOC_DROP(alloc_heap(), t->items, t->cap);
    }
    *t = (struct shows_remote_targets){0};
}

static void targets_push(struct shows_remote_targets *t, str host, bool local) {
    if (t->len == t->cap) {
        size_t cap = t->cap != 0 ? t->cap * 2 : 8;
        struct shows_remote_target *items = ALLOC(alloc_heap(), struct shows_remote_target, cap);
        for (size_t i = 0; i < t->len; i++) {
            items[i] = t->items[i];
        }
        if (t->items != nullptr) {
            ALLOC_DROP(alloc_heap(), t->items, t->cap);
        }
        t->items = items;
        t->cap = cap;
    }
    struct shows_remote_target *target = &t->items[t->len++];
    *target = (struct shows_remote_target){.host = SHOWS_REMOTE_BUF, .local = local};
    buf_put(&target->host, host);
}

static bool discovery_eq_ignore_ascii_case(str a, str b) {
    if (a.len != b.len) {
        return false;
    }
    for (size_t i = 0; i < a.len; i++) {
        char x = a.ptr[i], y = b.ptr[i];
        if (x >= 'A' && x <= 'Z') {
            x = (char)(x - 'A' + 'a');
        }
        if (y >= 'A' && y <= 'Z') {
            y = (char)(y - 'A' + 'a');
        }
        if (x != y) {
            return false;
        }
    }
    return true;
}

enum status shows_remote_targets_from(yyjson_val *inventory, str computer, struct shows_remote_targets *out,
                                      struct error *err) {
    *out = (struct shows_remote_targets){0};
    yyjson_val *machines = shows_remote_get(inventory, "machines");
    if (machines == nullptr || !yyjson_is_obj(machines)) {
        error_set(err, "Home inventory has no machines");
        return status_failed;
    }
    if (yyjson_obj_size(machines) > DISCOVERY_MAX_MACHINES) {
        error_set(err, "Home inventory exceeds 64 machines");
        return status_failed;
    }
    yyjson_obj_iter it = yyjson_obj_iter_with(machines);
    yyjson_val *key;
    while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
        str host = {yyjson_get_str(key), yyjson_get_len(key)};
        if (!shows_remote_valid_host(host)) {
            error_set(err, "Invalid computer name in home inventory: %.*s", (int)host.len, host.ptr);
            shows_remote_targets_drop(out);
            return status_failed;
        }
        str name;
        bool local = shows_remote_str(shows_remote_get(yyjson_obj_iter_get_val(key), "computer"), &name) &&
                     discovery_eq_ignore_ascii_case(name, computer);
        targets_push(out, host, local);
    }
    return status_ok;
}

STATUS static enum status discovery_inventory_read(struct shows_remote_targets *out, struct error *err) {
    struct buf local = SHOWS_REMOTE_BUF;
    struct buf home = SHOWS_REMOTE_BUF;
    if (!discovery_named && platform_env(platform_env_localappdata, &local) && local.len > 0) {
        platform_path_join(&home, buf_str(&local), STR(SHOWS_REMOTE_INVENTORY_PATH));
    }
    buf_drop(&local);
    str path = discovery_named ? buf_str(&discovery_inventory) : buf_str(&home);
    struct buf data = SHOWS_REMOTE_BUF;
    struct error e;
    if (path.len == 0) {
        error_set(err, "Cannot read home computer inventory: LOCALAPPDATA isn't set");
        buf_drop(&home);
        return status_failed;
    }
    if (platform_file_read(path, &data, &e) != status_ok) {
        error_set(err, "Cannot read home computer inventory %.*s: %.*s", (int)path.len, path.ptr,
                  (int)error_text(&e).len, error_text(&e).ptr);
        buf_drop(&data);
        buf_drop(&home);
        return status_failed;
    }
    buf_drop(&home);
    if (data.len > DISCOVERY_MAX_INVENTORY) {
        error_set(err, "Home inventory exceeds 1 MiB");
        buf_drop(&data);
        return status_failed;
    }
    struct shows_remote_json j;
    enum status st = shows_remote_json_parse(buf_str(&data), &j, &e);
    buf_drop(&data);
    if (st != status_ok) {
        error_set(err, "Invalid home computer inventory: %.*s", (int)error_text(&e).len, error_text(&e).ptr);
        return status_failed;
    }
    struct buf computer = SHOWS_REMOTE_BUF;
    platform_hostname(&computer);
    st = shows_remote_targets_from(shows_remote_json_root(&j), buf_str(&computer), out, err);
    buf_drop(&computer);
    shows_remote_json_drop(&j);
    return st;
}

static bool discovery_contains(str s, const char *needle) {
    str n = str_from(needle);
    for (size_t i = 0; i + n.len <= s.len; i++) {
        if (str_starts_with(str_slice(s, i, n.len), n)) {
            return true;
        }
    }
    return false;
}

str shows_remote_unavailable(str error) {
    if (discovery_contains(error, "Shows is not available")) {
        return STR("Open Shows on this PC");
    }
    if (discovery_contains(error, "Shows refused this remote") || discovery_contains(error, "OpenBao")) {
        return error;
    }
    if (discovery_contains(error, "compatible Shows")) {
        return STR("The player and remote must support the same control protocol");
    }
    if (discovery_contains(error, "refused")) {
        return STR("Shows isn't open on that PC, or it needs the current release");
    }
    if (discovery_contains(error, "timed out") || discovery_contains(error, "timeout") ||
        discovery_contains(error, "resolve") || discovery_contains(error, "No route") ||
        discovery_contains(error, "unreachable")) {
        return STR("PC is off or unreachable");
    }
    return error;
}

// ---- asking every PC at once

struct probe {
    struct shows_remote_target target; // borrowed from the inventory's targets
    struct buf result;                 // the status (JSON), or the error
    struct platform_thread *thread;
    bool ok;
};

static void probe_run(void *arg) {
    struct probe *p = arg;
    struct shows_remote_session *s;
    struct error err;
    struct shows_control_command status = shows_remote_command(SHOWS_CONTROL_STATUS, 0, STR(""));
    p->ok = shows_remote_session_connect(buf_str(&p->target.host), p->target.local, &s, &err) == status_ok;
    if (p->ok) {
        p->ok = shows_remote_session_call(s, &status, &p->result, &err) == status_ok;
        shows_remote_session_close(s);
    }
    if (!p->ok) {
        buf_clear(&p->result);
        buf_put(&p->result, error_text(&err));
    }
    shows_control_command_drop(&status);
}

// Unavailable after available, then by host.
static bool probe_before(const struct probe *a, const struct probe *b) {
    if (a->ok != b->ok) {
        return a->ok;
    }
    str x = buf_str(&a->target.host), y = buf_str(&b->target.host);
    size_t n = x.len < y.len ? x.len : y.len;
    for (size_t i = 0; i < n; i++) {
        if (x.ptr[i] != y.ptr[i]) {
            return (unsigned char)x.ptr[i] < (unsigned char)y.ptr[i];
        }
    }
    return x.len < y.len;
}

static void probes_sort(struct probe *p, size_t len) {
    for (size_t i = 1; i < len; i++) {
        struct probe item = p[i];
        size_t k = i;
        while (k > 0 && probe_before(&item, &p[k - 1])) {
            p[k] = p[k - 1];
            k--;
        }
        p[k] = item;
    }
}

static void probes_drop(struct probe *p, size_t len) {
    for (size_t i = 0; i < len; i++) {
        buf_drop(&p[i].result);
    }
    if (p != nullptr) {
        ALLOC_DROP(alloc_heap(), p, len);
    }
}

// Every target asked for its status, each on a thread of its own, all joined.
static struct probe *probes_run(const struct shows_remote_targets *t) {
    if (t->len == 0) {
        return nullptr;
    }
    struct probe *p = ALLOC(alloc_heap(), struct probe, t->len);
    for (size_t i = 0; i < t->len; i++) {
        p[i] = (struct probe){.target = t->items[i], .result = SHOWS_REMOTE_BUF};
        struct error err;
        if (platform_thread_start(probe_run, &p[i], 0, "shows-probe", &p[i].thread, &err) != status_ok) {
            p[i].thread = nullptr;
            buf_put(&p[i].result, error_text(&err));
        }
    }
    for (size_t i = 0; i < t->len; i++) {
        if (p[i].thread != nullptr) {
            platform_thread_join(p[i].thread);
            p[i].thread = nullptr;
        }
    }
    probes_sort(p, t->len);
    return p;
}

static void probe_description(const struct probe *p, struct buf *out) {
    if (!p->ok) {
        str why = shows_remote_unavailable(buf_str(&p->result));
        buf_format(out, "Unavailable: %.*s", (int)why.len, why.ptr);
        return;
    }
    struct shows_remote_json j;
    struct error err;
    yyjson_val *status = nullptr;
    if (shows_remote_json_parse(buf_str(&p->result), &j, &err) == status_ok) {
        status = shows_remote_json_root(&j);
    } else {
        j = (struct shows_remote_json){0};
    }
    str show = shows_remote_text(shows_remote_get(shows_remote_current(status), "show_name"));
    str state = shows_remote_is_true(shows_remote_get(shows_remote_get(status, "playback"), "paused"))
                    ? STR("paused")
                    : shows_remote_text(shows_remote_get(status, "phase"));
    str where = p->target.local ? STR("this PC") : STR("available");
    buf_format(out, "%.*s · %.*s · %.*s", (int)where.len, where.ptr, (int)show.len, show.ptr, (int)state.len,
               state.ptr);
    shows_remote_json_drop(&j);
}

// What came of one search: the choice picked (an index into probes, refresh or quit).
enum discovery_pick : uint8_t { discovery_quit, discovery_refresh, discovery_chosen };

STATUS static enum status discovery_once(struct shows_remote_target *out, enum discovery_pick *pick,
                                         struct error *err) {
    struct shows_remote_writer stdout_writer = shows_remote_stdout();
    // The first line the remote shows: the world is told this copy is up once it is on the
    // terminal (ready.c).
    struct error e;
    if (shows_remote_ready_say(&stdout_writer, STR("Looking for running Shows instances…"), shows_remote_ready_drawn,
                               nullptr, &e) != status_ok) {
        error_set(err, "Could not write to the terminal: %.*s", (int)error_text(&e).len, error_text(&e).ptr);
        return status_failed;
    }
    struct shows_remote_targets targets;
    if (discovery_inventory_read(&targets, err) != status_ok) {
        return status_failed;
    }
    struct probe *probes = probes_run(&targets);
    struct shows_remote_choices choices = {0};
    struct buf id = SHOWS_REMOTE_BUF, description = SHOWS_REMOTE_BUF;
    bool any = false;
    for (size_t i = 0; i < targets.len; i++) {
        const struct probe *p = &probes[i];
        buf_clear(&id);
        buf_format(&id, "%zu", i);
        buf_clear(&description);
        probe_description(p, &description);
        if (p->ok) {
            any = true;
            SHOWS_REMOTE_INFO("instance-available", SHOWS_REMOTE_F("target", buf_str(&p->target.host)));
        } else {
            SHOWS_REMOTE_WARN("instance-unavailable", SHOWS_REMOTE_F("target", buf_str(&p->target.host)),
                              SHOWS_REMOTE_F("error", buf_str(&p->result)));
        }
        shows_remote_choices_push(&choices, buf_str(&id), buf_str(&p->target.host), buf_str(&description));
    }
    shows_remote_choices_push(&choices, STR("refresh"), STR("Refresh instances"),
                              STR("Check again after opening Shows or bringing a PC online"));
    shows_remote_choices_push(&choices, STR("quit"), STR("Quit"), STR("Leave all players running"));
    str title = any ? STR("Shows remote — choose an instance")
                    : STR("No running Shows instances — open Shows, then refresh");
    enum status st = status_ok;
    for (;;) {
        bool picked;
        buf_clear(&id);
        if (shows_remote_picker_select(title, &choices, &id, &picked, err) != status_ok) {
            st = status_failed;
            break;
        }
        if (!picked || str_eq(buf_str(&id), STR("quit"))) {
            *pick = discovery_quit;
            break;
        }
        if (str_eq(buf_str(&id), STR("refresh"))) {
            *pick = discovery_refresh;
            break;
        }
        size_t index = 0;
        for (size_t i = 0; i < id.len; i++) {
            index = index * 10 + (size_t)(id.ptr[i] - '0');
        }
        if (index < targets.len && probes[index].ok) {
            SHOWS_REMOTE_INFO("instance-chosen", SHOWS_REMOTE_F("target", buf_str(&probes[index].target.host)));
            *out = (struct shows_remote_target){.host = SHOWS_REMOTE_BUF, .local = probes[index].target.local};
            buf_put(&out->host, buf_str(&probes[index].target.host));
            *pick = discovery_chosen;
            break;
        }
        // Keep unavailable PCs visible, without trying to control them.
    }
    buf_drop(&id);
    buf_drop(&description);
    shows_remote_choices_drop(&choices);
    probes_drop(probes, targets.len);
    shows_remote_targets_drop(&targets);
    return st;
}

enum status shows_remote_choose(struct shows_remote_target *out, bool *chosen, struct error *err) {
    *chosen = false;
    // Fail before looking for instances when the pickers have no world to open in.
    struct lang_world *app = lang_world_current();
    struct lang_mine mine;
    if (shows_remote_picker_world(app, &mine, err) != status_ok) {
        return status_failed;
    }
    shows_remote_picker_world_done(app, &mine);
    for (;;) {
        enum discovery_pick pick = discovery_quit;
        if (discovery_once(out, &pick, err) != status_ok) {
            return status_failed;
        }
        if (pick != discovery_refresh) {
            *chosen = pick == discovery_chosen;
            return status_ok;
        }
    }
}
